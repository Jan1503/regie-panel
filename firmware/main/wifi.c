// Wi-Fi through the ESP32-C5 coprocessor: esp_wifi_remote + esp_hosted over 4-bit SDIO.
// The usual esp_wifi API works as on a chip with its own radio. Power save stays off (plan: dropouts).
#include <string.h>
#include "wifi.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_hosted.h"
#include "esp_hosted_ota.h"
#include "esp_timer.h"
#include "nvs.h"
#include "net.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static const char *TAG = "wifi";
static wifi_state_cb_t s_state_cb;
static wifi_scan_cb_t s_scan_cb;
static wifi_state_t s_state = WIFI_ST_OFF;
static char s_ssid[33], s_pass[65], s_ip[16], s_cpver[24] = "?";
static bool s_save_on_ip;
static int s_retries;
static volatile int s_ap_rssi, s_ap_chan;   // kept by monitor_task
static uint8_t s_ap_bssid[6];
// Roaming: with a weak signal the monitor scans for the network now and then; an access point of it that is
// clearly stronger gets the panel (the config names its BSSID for that one connect, the next lost connection
// takes any again).
static volatile bool s_roam_scan, s_roaming, s_bssid_set;
static int64_t s_roam_next;
#define ROAM_BELOW  -67    // dBm: look for a better access point below this
#define ROAM_GAIN   8      // dB: switch only to one this much stronger
#define ROAM_EVERY  60     // s between two looks

static void set_state(wifi_state_t st)
{
    s_state = st;
    if (s_state_cb) s_state_cb(st);
}

static void load_creds(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READONLY, &h) != ESP_OK) return;
    size_t n = sizeof(s_ssid);
    if (nvs_get_str(h, "ssid", s_ssid, &n) != ESP_OK) s_ssid[0] = 0;
    n = sizeof(s_pass);
    if (nvs_get_str(h, "pass", s_pass, &n) != ESP_OK) s_pass[0] = 0;
    nvs_close(h);
}

static void save_creds(void)
{
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_str(h, "ssid", s_ssid);
    nvs_set_str(h, "pass", s_pass);
    nvs_commit(h);
    nvs_close(h);
    ESP_LOGI(TAG, "saved network \"%s\"", s_ssid);
}

static void start_connect_to(const uint8_t *bssid)
{
    wifi_config_t cfg = { 0 };
    strlcpy((char *)cfg.sta.ssid, s_ssid, sizeof(cfg.sta.ssid));
    strlcpy((char *)cfg.sta.password, s_pass, sizeof(cfg.sta.password));
    cfg.sta.threshold.authmode = s_pass[0] ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    cfg.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    cfg.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    cfg.sta.pmf_cfg.capable = true;
    cfg.sta.rm_enabled = 1;    // 802.11k/v: the access points may point the panel to a better one
    cfg.sta.btm_enabled = 1;
    if (bssid) {
        cfg.sta.bssid_set = true;
        memcpy(cfg.sta.bssid, bssid, 6);
    }
    s_bssid_set = bssid != NULL;
    esp_wifi_set_config(WIFI_IF_STA, &cfg);
}

static void start_connect(void)
{
    start_connect_to(NULL);
    s_retries = 0;
    set_state(WIFI_ST_CONNECTING);
    esp_wifi_connect();
}

// The roaming scan's answer: the strongest access point of our network, if it beats the current one clearly.
static void roam_pick(const wifi_ap_record_t *rec, int n)
{
    const wifi_ap_record_t *best = NULL;
    for (int i = 0; i < n; i++)
        if (!strcmp((const char *)rec[i].ssid, s_ssid) && (!best || rec[i].rssi > best->rssi)) best = &rec[i];
    int now = s_ap_rssi;
    if (!best || !memcmp(best->bssid, s_ap_bssid, 6) || best->rssi < now + ROAM_GAIN) {
        ESP_LOGI(TAG, "roam: staying (%d dBm, best other %d dBm)", now, best ? best->rssi : 0);
        return;
    }
    ESP_LOGW(TAG, "roam: %d dBm -> %02x:%02x:%02x:%02x:%02x:%02x at %d dBm ch %d", now, best->bssid[0], best->bssid[1],
             best->bssid[2], best->bssid[3], best->bssid[4], best->bssid[5], best->rssi, best->primary);
    start_connect_to(best->bssid);
    s_roaming = true;
    esp_wifi_disconnect();   // the disconnect event connects again, to that one
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t n = WIFI_MAX_APS;
        static wifi_ap_record_t rec[WIFI_MAX_APS];
        static wifi_ap_t aps[WIFI_MAX_APS];
        if (esp_wifi_scan_get_ap_records(&n, rec) != ESP_OK) n = 0;
        if (s_roam_scan) {
            s_roam_scan = false;
            if (s_state == WIFI_ST_CONNECTED) roam_pick(rec, n);
            return;
        }
        int k = 0;
        for (int i = 0; i < n; i++) {
            if (!rec[i].ssid[0]) continue;  // hidden
            bool dup = false;                // same SSID on several APs/bands: keep the strongest (list is sorted)
            for (int j = 0; j < k && !dup; j++) dup = !strcmp(aps[j].ssid, (const char *)rec[i].ssid);
            if (dup) continue;
            strlcpy(aps[k].ssid, (const char *)rec[i].ssid, sizeof(aps[k].ssid));
            aps[k].rssi = rec[i].rssi;
            aps[k].channel = rec[i].primary;
            aps[k].secure = rec[i].authmode != WIFI_AUTH_OPEN;
            ESP_LOGI(TAG, "  %-32s %4d dBm  ch %3d", aps[k].ssid, aps[k].rssi, aps[k].channel);
            k++;
        }
        ESP_LOGI(TAG, "scan: %d networks", k);
        if (s_scan_cb) s_scan_cb(aps, k);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *ev = data;
        s_ip[0] = 0;
        if (!s_ssid[0]) { set_state(WIFI_ST_IDLE); return; }
        ESP_LOGW(TAG, "disconnected from \"%s\", reason %d", s_ssid, ev->reason);
        if (s_save_on_ip && ++s_retries >= 3) {   // new credentials that do not work: stop, do not save
            s_save_on_ip = false;
            set_state(WIFI_ST_FAILED);
            return;
        }
        if (s_roaming) {
            s_roaming = false;   // the config names the stronger access point for this connect
        } else if (s_bssid_set) {
            start_connect_to(NULL);   // that one went: any access point of the network again
        }
        set_state(WIFI_ST_CONNECTING);
        esp_wifi_connect();   // saved network: keep trying
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        esp_wifi_set_ps(WIFI_PS_NONE);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        const ip_event_got_ip_t *ev = data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&ev->ip_info.ip));
        if (s_save_on_ip) { save_creds(); s_save_on_ip = false; }
        s_retries = 0;
        set_state(WIFI_ST_CONNECTED);
        ESP_LOGI(TAG, "connected to \"%s\", IP %s, channel %d, %d dBm", s_ssid, s_ip, wifi_channel(), wifi_rssi());
    }
}

// esp_hosted logs every RPC request and response at INFO level. Also called by devcon after it restores levels.
void wifi_log_quiet(void)
{
    esp_log_level_set("rpc_core", ESP_LOG_WARN);
    esp_log_level_set("rpc_req", ESP_LOG_WARN);
    esp_log_level_set("rpc_rsp", ESP_LOG_WARN);
}

static void monitor_task(void *arg);

esp_err_t wifi_init(wifi_state_cb_t on_state)
{
    s_state_cb = on_state;
    esp_netif_create_default_wifi_sta();
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    wifi_log_quiet();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&cfg), TAG, "esp_wifi_init (C5 link)");

    esp_hosted_coprocessor_fwver_t v = { 0 };
    if (esp_hosted_get_coprocessor_fwversion(&v) == ESP_OK) {
        snprintf(s_cpver, sizeof(s_cpver), "%u.%u.%u", (unsigned)v.major1, (unsigned)v.minor1, (unsigned)v.patch1);
        ESP_LOGI(TAG, "C5 coprocessor firmware %s", s_cpver);
    }

    esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL);
    esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL);
    ESP_RETURN_ON_ERROR(esp_wifi_set_storage(WIFI_STORAGE_RAM), TAG, "storage");
    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");
    esp_wifi_set_ps(WIFI_PS_NONE);

    xTaskCreatePinnedToCoreWithCaps(monitor_task, "wifimon", 4096, NULL, 3, NULL, 0, MALLOC_CAP_SPIRAM);
    load_creds();
    if (s_ssid[0]) {
        ESP_LOGI(TAG, "connecting to saved network \"%s\"", s_ssid);
        start_connect();
    } else {
        set_state(WIFI_ST_IDLE);
    }
    return ESP_OK;
}

esp_err_t wifi_scan(wifi_scan_cb_t on_done)
{
    s_scan_cb = on_done;
    s_roam_scan = false;
    return esp_wifi_scan_start(NULL, false);
}

esp_err_t wifi_connect(const char *ssid, const char *password)
{
    strlcpy(s_ssid, ssid, sizeof(s_ssid));
    strlcpy(s_pass, password ? password : "", sizeof(s_pass));
    s_save_on_ip = true;
    esp_wifi_disconnect();
    start_connect();
    return ESP_OK;
}

esp_err_t wifi_forget(void)
{
    s_ssid[0] = s_pass[0] = s_ip[0] = 0;
    s_save_on_ip = false;
    nvs_handle_t h;
    if (nvs_open("wifi", NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    esp_wifi_disconnect();
    set_state(WIFI_ST_IDLE);
    return ESP_OK;
}

wifi_state_t wifi_state(void) { return s_state; }
const char *wifi_ssid(void) { return s_ssid; }
const char *wifi_ip(void) { return s_ip; }
const char *wifi_cp_version(void) { return s_cpver; }

// Signal and channel come from the C5 by RPC. Asking from the UI blocked it for seconds whenever the C5 did not
// answer, so this task asks every 10 s and the UI reads the copy. It is also the C5's watchdog: about a
// minute without any answer while connected (and no cable to fall back on) means the coprocessor hangs; the
// panel then starts over, which resets the C5 too (ESP_HOSTED_SLAVE_RESET_ON_EVERY_HOST_BOOTUP).
static void monitor_task(void *arg)
{
    int fails = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(10000));
        if (s_state != WIFI_ST_CONNECTED) {
            s_ap_rssi = s_ap_chan = 0;
            fails = 0;
            continue;
        }
        wifi_ap_record_t ap;
        esp_err_t err = esp_wifi_sta_get_ap_info(&ap);
        if (err == ESP_OK) {
            s_ap_rssi = ap.rssi;
            s_ap_chan = ap.primary;
            memcpy(s_ap_bssid, ap.bssid, 6);
            fails = 0;
            int64_t now = esp_timer_get_time();
            if (ap.rssi < ROAM_BELOW && now >= s_roam_next) {
                s_roam_next = now + ROAM_EVERY * 1000000LL;
                wifi_scan_config_t sc = { .ssid = (uint8_t *)s_ssid, .show_hidden = false };
                s_roam_scan = true;
                if (esp_wifi_scan_start(&sc, false) != ESP_OK) s_roam_scan = false;
            }
            continue;
        }
        if (s_state != WIFI_ST_CONNECTED) continue;   // it went meanwhile: no hang
        fails++;
        ESP_LOGW(TAG, "the C5 does not answer (%d)", fails);
        if (fails >= 6 && !net_ip()[0] && esp_timer_get_time() > 120000000LL) {
            ESP_LOGE(TAG, "the C5 hangs: restarting the panel to reset it");
            vTaskDelay(pdMS_TO_TICKS(300));
            esp_restart();
        }
    }
}

int wifi_rssi(void) { return s_ap_rssi; }
int wifi_channel(void) { return s_ap_chan; }

// The C5's firmware, built from the same esp_hosted release as the host side (2.12.13), carried inside this
// app. Waveshare ships 2.12.9, whose RPC path could stall the whole data path. Written over SDIO, so it does
// not need the network; the C5 keeps its old firmware if anything fails before activate.
extern const uint8_t c5_fw_start[] asm("_binary_c5_hosted_2_12_13_bin_start");
extern const uint8_t c5_fw_end[] asm("_binary_c5_hosted_2_12_13_bin_end");

esp_err_t wifi_update_c5(void)
{
    size_t total = c5_fw_end - c5_fw_start;
    ESP_LOGW(TAG, "C5 update: %u bytes (now %s)", (unsigned)total, s_cpver);
    esp_err_t err = esp_hosted_slave_ota_begin();
    if (err != ESP_OK) { ESP_LOGE(TAG, "C5 update: begin %s", esp_err_to_name(err)); return err; }
    static uint8_t chunk[1400];
    for (size_t off = 0; off < total; off += sizeof(chunk)) {
        size_t n = total - off < sizeof(chunk) ? total - off : sizeof(chunk);
        memcpy(chunk, c5_fw_start + off, n);
        err = esp_hosted_slave_ota_write(chunk, n);
        if (err != ESP_OK) { ESP_LOGE(TAG, "C5 update: write at %u: %s", (unsigned)off, esp_err_to_name(err)); return err; }
        if (off % (140 * 1400) == 0) ESP_LOGW(TAG, "C5 update: %u %%", (unsigned)(off * 100 / total));
    }
    err = esp_hosted_slave_ota_end();
    if (err != ESP_OK) { ESP_LOGE(TAG, "C5 update: end %s", esp_err_to_name(err)); return err; }
    err = esp_hosted_slave_ota_activate();
    ESP_LOGW(TAG, "C5 update: activate %s; restarting", esp_err_to_name(err));
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
    return ESP_OK;
}
