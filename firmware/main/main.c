// Regie: the 10.1" touch panel for verpixeld (PixTone sound, wall picture, its API) with its own
// radio. LVGL 9 UI in landscape, Wi-Fi via the C5, Ethernet.
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_chip_info.h"
#include "esp_psram.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "nvs_flash.h"
#include "board.h"
#include "display.h"
#include "touch.h"
#include "audio.h"
#include "net.h"
#include "wifi.h"
#include "ui.h"
#include "devcon.h"
#include "diag.h"
#include "settings.h"
#include "host.h"
#include "proto.h"
#include "status.h"
#include "api.h"
#include "img.h"
#include "lradio.h"
#include "store.h"
#include "esp_netif_sntp.h"
#include <time.h>
#include <stdlib.h>

size_t lvmem_psram_free(void);

static const char *TAG = "p4";

static void log_chip(void)
{
    esp_chip_info_t ci;
    esp_chip_info(&ci);
    uint32_t flash = 0;
    esp_flash_get_size(NULL, &flash);
    ESP_LOGI(TAG, "ESP32-P4 rev v%d.%d, %d cores, flash %lu MB, PSRAM %u MB",
             ci.revision / 100, ci.revision % 100, ci.cores, (unsigned long)(flash >> 20),
             (unsigned)(esp_psram_get_size() >> 20));
}

// VVOL from verpixeld: applied in RAM only, the panel keeps its saved level for the next start.
static void on_host_volume(int vol, bool mute) { audio_set_volume(vol, mute); }

void app_main(void)
{
    log_chip();
    board_i2c();

    esp_err_t nv = nvs_flash_init();
    if (nv == ESP_ERR_NVS_NO_FREE_PAGES || nv == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        nvs_flash_erase();
        nvs_flash_init();
    }
    settings_load();
    store_init();
    host_init();
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    if (display_init() == ESP_OK) {
        if (touch_init(display_lv()) != ESP_OK) ESP_LOGW(TAG, "touch missing");
        if (audio_init() != ESP_OK) ESP_LOGW(TAG, "audio missing");
        audio_set_volume(g_set.volume, g_set.muted);
        api_init();
        img_init();
        lradio_init();
        ui_init();
        devcon_init(display_lv());
        diag_init();
        display_backlight(g_set.screen > 5 ? g_set.screen : 5);
    } else {
        ESP_LOGE(TAG, "display failed (is the panel's 5 V cable plugged in?)");
        audio_init();
        api_init();
        lradio_init();
    }
    if (g_set.chime) {
        audio_play(523.25f, 150);
        audio_play(659.25f, 150);
        audio_play(783.99f, 300);
    }

    if (net_init() != ESP_OK) ESP_LOGW(TAG, "Ethernet init failed");
    if (wifi_init(ui_wifi_state_changed) != ESP_OK) ESP_LOGW(TAG, "Wi-Fi (C5) init failed");
    // Date and time for the screensaver (verpixeld sends only the time of day): NTP, German time zone.
    setenv("TZ", "CET-1CEST,M3.5.0,M10.5.0/3", 1);
    tzset();
    esp_sntp_config_t sntp = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
    sntp.start = true;
    sntp.wait_for_sync = false;
    if (esp_netif_sntp_init(&sntp) != ESP_OK) ESP_LOGW(TAG, "SNTP not started");
    host_on_volume(on_host_volume);
    proto_init();
    status_init();

    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(30000));
        ESP_LOGI(TAG, "heap: internal %u KB free (min %u), PSRAM %u KB free (%u KB pictures)",
                 (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) >> 10),
                 (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) >> 10),
                 (unsigned)(lvmem_psram_free() >> 10), (unsigned)(img_cache_bytes() >> 10));
    }
}
