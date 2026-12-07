#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define WIFI_MAX_APS 24

typedef struct {
    char ssid[33];
    int8_t rssi;
    uint8_t channel;   // > 14 means 5 GHz
    bool secure;
} wifi_ap_t;

typedef enum { WIFI_ST_OFF, WIFI_ST_IDLE, WIFI_ST_CONNECTING, WIFI_ST_CONNECTED, WIFI_ST_FAILED } wifi_state_t;

// Called from the Wi-Fi event task (not the LVGL task): take the LVGL lock before touching widgets.
typedef void (*wifi_scan_cb_t)(const wifi_ap_t *aps, int count);
typedef void (*wifi_state_cb_t)(wifi_state_t state);

esp_err_t wifi_init(wifi_state_cb_t on_state);   // starts the C5 link; connects if credentials are saved
esp_err_t wifi_scan(wifi_scan_cb_t on_done);
esp_err_t wifi_connect(const char *ssid, const char *password);  // saves to NVS on success
esp_err_t wifi_forget(void);
wifi_state_t wifi_state(void);
const char *wifi_ssid(void);     // connected / configured SSID, "" if none
const char *wifi_ip(void);       // "" while none
int wifi_rssi(void);
int wifi_channel(void);
const char *wifi_cp_version(void);  // ESP32-C5 coprocessor firmware, "?" if unknown
void wifi_log_quiet(void);     // esp_hosted RPC logs to WARN
esp_err_t wifi_update_c5(void);   // writes the C5 firmware carried in this app, then restarts
