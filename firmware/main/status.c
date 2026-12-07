// Port 5000: GET /status in the shape of the other audio boards (verpixeld finds and polls it), and
// POST /update for OTA (curl -H "Expect:" --data-binary @regie.bin http://<ip>:5000/update).
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "status.h"
#include "proto.h"
#include "host.h"
#include "audio.h"
#include "settings.h"
#include "net.h"
#include "wifi.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_server.h"
#include "esp_ota_ops.h"
#include "esp_system.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "status";
static volatile int s_ui_clients = 1;   // the panel itself is the UI
static volatile int64_t s_wall_us;      // when WALL last showed the live picture

void status_note_wall(void) { s_wall_us = esp_timer_get_time(); }

const char *status_ip(void)
{
    const char *e = net_ip();
    return e[0] ? e : wifi_ip()[0] ? wifi_ip() : "0.0.0.0";
}

// JSON string body without the quotes: escapes " \ and control characters.
static void json_str(char *dst, size_t cap, const char *src)
{
    size_t o = 0;
    for (; *src && o + 7 < cap; src++) {
        unsigned char c = *src;
        if (c == '"' || c == '\\') { dst[o++] = '\\'; dst[o++] = c; }
        else if (c < 0x20) o += snprintf(dst + o, cap - o, "\\u%04x", c);
        else dst[o++] = c;
    }
    dst[o] = 0;
}

static esp_err_t status_get(httpd_req_t *req)
{
    audio_stats_t a;
    audio_stats(&a);
    char title[220], name[70];
    host_lock();
    json_str(title, sizeof(title), g_host.title);
    uint32_t pics = g_host.pictures;
    bool cover = g_host.has_cover;
    host_unlock();
    json_str(name, sizeof(name), settings_name());
    int64_t seen = s_wall_us;
    int wall = seen && esp_timer_get_time() - seen < 2000000;
    char *buf = malloc(1400);
    if (!buf) return httpd_resp_send_500(req);
    int n = snprintf(buf, 1400,
        "{\"kind\":\"verpixeld-audio\",\"board\":\"p4\",\"ip\":\"%s\",\"host\":\"%s\",\"ver\":\"%s\","
        "\"udp\":%d,\"web\":%d,\"pic\":%d,\"jpg\":1,\"jpgBytes\":%u,\"w\":%d,\"h\":%d,"
        "\"vol\":%d,\"mute\":%d,\"live\":%d,\"fill\":%d,\"lat\":%d,\"underrun\":%lu,\"overrun\":%lu,"
        "\"packets\":%lu,\"jumps\":%lu,\"maxGap\":%d,\"senders\":%lu,\"up\":%lld,\"title\":\"%s\","
        "\"out\":\"es8311\",\"peer\":\"%s\",\"pics\":%lu,\"cover\":%d,\"ui\":%d,\"wall\":%d,"
        "\"wifi\":\"%s\",\"rssi\":%d,\"lan\":\"%s\",\"heap\":%u}",
        status_ip(), name, STATUS_VERSION, PROTO_PORT, PROTO_WEB_PORT, PROTO_PIC_PORT,
        (unsigned)host_jpeg_bytes(), 1280, 800,
        audio_volume(), audio_muted(), a.live, a.queued_frames, a.target_ms, (unsigned long)a.underruns,
        (unsigned long)a.overruns, (unsigned long)a.packets, (unsigned long)a.jumps, a.max_gap_ms,
        (unsigned long)proto_senders(), (long long)(esp_timer_get_time() / 1000000), title, proto_peer(),
        (unsigned long)pics, cover, s_ui_clients, wall, wifi_ip(), wifi_rssi(), net_ip(),
        (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10));
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    esp_err_t err = httpd_resp_send(req, buf, n);
    free(buf);
    return err;
}

static void reboot_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(800));
    esp_restart();
}

static esp_err_t update_post(httpd_req_t *req)
{
    const esp_partition_t *part = esp_ota_get_next_update_partition(NULL);
    if (!part || req->content_len <= 0 || req->content_len > part->size) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "no OTA slot or bad size");
        return ESP_FAIL;
    }
    esp_ota_handle_t ota;
    if (esp_ota_begin(part, req->content_len, &ota) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "ota begin");
        return ESP_FAIL;
    }
    char *buf = malloc(8192);
    int left = req->content_len;
    esp_err_t err = buf ? ESP_OK : ESP_ERR_NO_MEM;
    while (left > 0 && err == ESP_OK) {
        int n = httpd_req_recv(req, buf, left < 8192 ? left : 8192);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { err = ESP_FAIL; break; }
        err = esp_ota_write(ota, buf, n);
        left -= n;
    }
    free(buf);
    if (err == ESP_OK) err = esp_ota_end(ota);
    else esp_ota_abort(ota);
    if (err == ESP_OK) err = esp_ota_set_boot_partition(part);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA failed: %s", esp_err_to_name(err));
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, esp_err_to_name(err));
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "OTA %d bytes into %s, restarting", req->content_len, part->label);
    httpd_resp_sendstr(req, "OK, restarting\n");
    xTaskCreate(reboot_task, "reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t root_get(httpd_req_t *req)
{
    char buf[600];
    snprintf(buf, sizeof(buf),
             "<!doctype html><meta charset=utf-8><title>%s</title><body style='font:16px sans-serif'>"
             "<h2>Regie &mdash; %s</h2><p>%s, IP %s</p>"
             "<p><a href='/status'>/status</a></p>"
             "<p>Update: <code>curl -H \"Expect:\" --data-binary @regie.bin http://%s:5000/update</code></p>",
             settings_name(), settings_name(), STATUS_VERSION, status_ip(), status_ip());
    httpd_resp_set_type(req, "text/html");
    return httpd_resp_sendstr(req, buf);
}

esp_err_t status_init(void)
{
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = PROTO_WEB_PORT;
    cfg.ctrl_port = 32769;
    cfg.stack_size = 6144;
    cfg.core_id = 0;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 3;   // verpixeld polls /status; the rest of the sockets are for the UI's requests
    cfg.recv_wait_timeout = 10;
    httpd_handle_t h = NULL;
    esp_err_t err = httpd_start(&h, &cfg);
    if (err != ESP_OK) return err;
    const httpd_uri_t uris[] = {
        { .uri = "/status", .method = HTTP_GET, .handler = status_get },
        { .uri = "/update", .method = HTTP_POST, .handler = update_post },
        { .uri = "/", .method = HTTP_GET, .handler = root_get },
    };
    for (int i = 0; i < 3; i++) httpd_register_uri_handler(h, &uris[i]);
    // A new image that boots this far counts as good (no rollback to the old one).
    esp_ota_mark_app_valid_cancel_rollback();
    ESP_LOGI(TAG, "web on port %d: /status, /update", PROTO_WEB_PORT);
    return ESP_OK;
}
