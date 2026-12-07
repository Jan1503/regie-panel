// Diagnostics for flashes and hangs:
//  - the DSI host's error bits (int_st0 / int_st1, cleared by reading), logged when they come
//  - pictures lost because the panel's DMA ring ran dry (see display.c)
//  - LVGL stalls: a 10 ms LVGL timer beats; when the beat stops for more than 40 ms, every 2 ms the tasks
//    running on both cores are counted, and when it comes back the stall is logged with them.
#include <string.h>
#include "diag.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "soc/mipi_dsi_host_struct.h"
#include "esp_lvgl_port.h"

static const char *TAG = "diag";
static volatile int64_t s_beat;
static int64_t s_stall_t0;
#define NAMES 8
typedef struct { const char *name; int n; } hit_t;
static hit_t s_hits[2][NAMES];
static uint32_t s_err0, s_err1;
static int64_t s_err_log;

static void count(int core)
{
    TaskHandle_t t = xTaskGetCurrentTaskHandleForCore(core);
    const char *nm = t ? pcTaskGetName(t) : "?";
    for (int i = 0; i < NAMES; i++) {
        if (s_hits[core][i].name == nm || !s_hits[core][i].name) {
            s_hits[core][i].name = nm;
            s_hits[core][i].n++;
            return;
        }
    }
}

static void tops(int core, char *out, size_t cap)
{
    out[0] = 0;
    for (int k = 0; k < 3; k++) {
        int best = -1;
        for (int i = 0; i < NAMES; i++)
            if (s_hits[core][i].name && s_hits[core][i].n > 0 && (best < 0 || s_hits[core][i].n > s_hits[core][best].n)) best = i;
        if (best < 0) break;
        size_t l = strlen(out);
        snprintf(out + l, cap - l, "%s%s %d", l ? ", " : "", s_hits[core][best].name, s_hits[core][best].n * 2);
        s_hits[core][best].n = -s_hits[core][best].n;
    }
}

static void tick(void *arg)
{
    int64_t now = esp_timer_get_time();
    uint32_t e0 = MIPI_DSI_HOST.int_st0.val, e1 = MIPI_DSI_HOST.int_st1.val;
    s_err0 |= e0;
    s_err1 |= e1;
    if ((s_err0 || s_err1) && now - s_err_log > 200000) {
        ESP_LOGW(TAG, "DSI errors: st0 0x%08lx st1 0x%08lx", (unsigned long)s_err0, (unsigned long)s_err1);
        s_err0 = s_err1 = 0;
        s_err_log = now;
    }
    extern volatile uint32_t g_frame_late_max, g_ring_dry;   // display.c
    static uint32_t dry;
    if (g_ring_dry != dry) {
        dry = g_ring_dry;
        ESP_LOGW(TAG, "panel DMA ran dry (%lu times), interrupts were off for up to %lu us", (unsigned long)dry,
                 (unsigned long)g_frame_late_max);
        g_frame_late_max = 0;
    }
    int64_t beat = s_beat;
    if (!beat) return;
    if (now - beat > 40000) {
        if (!s_stall_t0) {
            s_stall_t0 = beat;
            memset(s_hits, 0, sizeof(s_hits));
        }
        count(1);   // core 0 is counted by sampler() on core 1: this runs in the esp_timer task on core 0
    } else if (s_stall_t0) {
        int ms = (int)((beat - s_stall_t0) / 1000);
        char c0[96], c1[96];
        tops(0, c0, sizeof(c0));
        tops(1, c1, sizeof(c1));
        if (ms >= 100) ESP_LOGW(TAG, "LVGL stalled %d ms; core 1: %s | core 0: %s", ms, c1, c0);
        s_stall_t0 = 0;
    }
}

static void sampler(void *arg)
{
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(2));
        if (s_stall_t0) count(0);
    }
}

static void beat_cb(lv_timer_t *t) { s_beat = esp_timer_get_time(); }

void diag_init(void)
{
    lvgl_port_lock(0);
    lv_timer_create(beat_cb, 10, NULL);
    lvgl_port_unlock();
    const esp_timer_create_args_t a = { .callback = tick, .name = "diag" };
    xTaskCreatePinnedToCore(sampler, "diag", 2048, NULL, 20, NULL, 1);
    esp_timer_handle_t h;
    if (esp_timer_create(&a, &h) == ESP_OK) esp_timer_start_periodic(h, 2000);
}
