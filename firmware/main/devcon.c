// Developer console on UART0 (the USB-C port), for testing without looking at the panel.
//   snap [n] [b]  screenshot via lv_snapshot (screen + top layer), every n-th pixel (default 4 -> 200x320),
//              RGB565 little endian, base64 between "SNAP <w> <h>" and "SNAP END". Logs are muted meanwhile.
//              b = 0/1 reads a raw DPI frame buffer instead (the CPU view of those showed false garbage bands).
//   tap x y    a virtual finger: press at x,y for 120 ms (second LVGL pointer input)
//   drag x1 y1 x2 y2   press, move in steps, release
//   resend i   send line i (hex) of the last screenshot again, prefixed "R " (the PC tool repairs damaged lines)
//   redraw     invalidate the whole screen
//   heap       memory and task count
// Tool on the PC: firmware/tools/devcon.py
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "devcon.h"
#include "board.h"
#include "display.h"
#include "wifi.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "spectrum.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "esp_lvgl_port.h"


static const char *TAG = "devcon";
static volatile int s_vx, s_vy;
static volatile bool s_vdown;
volatile bool g_noflush;
volatile int g_inv_trace;

// "strip pic|text|deco": profiling: hide the pictures or the labels, or drop radius and border everywhere
static int strip(lv_obj_t *o, char what)
{
    int n = 0;
    for (uint32_t i = 0; i < lv_obj_get_child_count(o); i++) {
        lv_obj_t *c = lv_obj_get_child(o, i);
        const char *nm = lv_obj_get_name(c);
        if (what == 'p' && nm && !strcmp(nm, "pic")) { lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN); n++; }
        else if (what == 't' && lv_obj_check_type(c, &lv_label_class)) { lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN); n++; }
        else if (what == 'd') {
            lv_obj_set_style_radius(c, 0, 0);
            lv_obj_set_style_border_width(c, 0, 0);
            n++;
        }
        n += strip(c, what);
    }
    return n;
}

static void vptr_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    data->point.x = s_vx;
    data->point.y = s_vy;
    data->state = s_vdown ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

// One numbered line per 96 bytes ("<index hex> <base64>"), so the PC tool can place every line on its own
// and a damaged line costs 48 pixels instead of shifting the rest of the picture.
static void b64_line(unsigned idx, const uint8_t *in, int n)
{
    static const char t[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    char out[144];
    int o = snprintf(out, sizeof(out), "%05x ", idx);
    for (int i = 0; i < n; i += 3) {
        uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = t[v >> 18 & 63];
        out[o++] = t[v >> 12 & 63];
        out[o++] = i + 1 < n ? t[v >> 6 & 63] : '=';
        out[o++] = i + 2 < n ? t[v & 63] : '=';
    }
    out[o++] = '\n';
    fwrite(out, 1, o, stdout);
}

static uint16_t *s_img;      // last screenshot, kept for 'resend'
static size_t s_img_bytes;

static void snap(int step, int which)
{
    if (step < 1) step = 1;
    // LVGL snapshot: the landscape UI as the user sees it; frame buffer: the panel's portrait memory
    const int fw = which >= 0 ? BOARD_LCD_H_RES : BOARD_UI_W, fh = which >= 0 ? BOARD_LCD_V_RES : BOARD_UI_H;
    const int w = fw / step, h = fh / step;
    free(s_img);
    s_img = NULL;
    uint16_t *img = heap_caps_malloc((size_t)w * h * 2, MALLOC_CAP_SPIRAM);
    if (!img) { printf("SNAP ERR nomem\n"); return; }
    bool ok = false;
    lvgl_port_lock(0);
    if (which >= 0) {
        // Raw frame buffer as the CPU sees it (portrait). Shows whether the PPA rotation lands right.
        const uint16_t *fb = display_fb(which);
        if (fb) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) img[y * w + x] = fb[(size_t)y * step * BOARD_LCD_H_RES + x * step];
            ok = true;
        }
    } else {
        // LVGL renders the active screen and the top layer (dialogs, keyboard) into fresh buffers.
        lv_draw_buf_t *scr = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_ARGB8888);
        lv_draw_buf_t *top = lv_snapshot_take(lv_layer_top(), LV_COLOR_FORMAT_ARGB8888);
        if (scr) {
            for (int y = 0; y < h; y++)
                for (int x = 0; x < w; x++) {
                    const uint8_t *s = scr->data + (size_t)y * step * scr->header.stride + (size_t)x * step * 4;
                    int b = s[0], g = s[1], r = s[2];
                    if (top) {
                        const uint8_t *t = top->data + (size_t)y * step * top->header.stride + (size_t)x * step * 4;
                        int a = t[3];
                        b = (t[0] * a + b * (255 - a)) / 255;
                        g = (t[1] * a + g * (255 - a)) / 255;
                        r = (t[2] * a + r * (255 - a)) / 255;
                    }
                    img[y * w + x] = (uint16_t)((r >> 3) << 11 | (g >> 2) << 5 | (b >> 3));
                }
            ok = true;
        }
        if (scr) lv_draw_buf_destroy(scr);
        if (top) lv_draw_buf_destroy(top);
    }
    lvgl_port_unlock();
    if (!ok) { free(img); printf("SNAP ERR snapshot\n"); return; }

    esp_log_level_set("*", ESP_LOG_NONE);
    fflush(stdout);
    printf("\nSNAP %d %d\n", w, h);
    const uint8_t *p = (const uint8_t *)img;
    size_t total = (size_t)w * h * 2;
    for (size_t i = 0; i < total; i += 96) b64_line(i / 96, p + i, total - i < 96 ? total - i : 96);
    printf("SNAP END\n");
    fflush(stdout);
    esp_log_level_set("*", ESP_LOG_INFO);
    wifi_log_quiet();
    s_img = img;
    s_img_bytes = total;
}

static void resend(unsigned idx)
{
    size_t i = (size_t)idx * 96;
    if (!s_img || i >= s_img_bytes) { printf("RESEND ERR\n"); return; }
    printf("R ");
    b64_line(idx, (const uint8_t *)s_img + i, s_img_bytes - i < 96 ? s_img_bytes - i : 96);
}

static void press(int x, int y, bool down)
{
    s_vx = x;
    s_vy = y;
    s_vdown = down;
}

static void handle(char *line)
{
    int a, b, c, d;
    if (!strncmp(line, "snap", 4)) {
        int k = sscanf(line + 4, "%d %d", &a, &b);
        snap(k >= 1 ? a : 4, k >= 2 ? b : -1);
    } else if (sscanf(line, "resend %x", &a) == 1) {
        resend((unsigned)a);
    } else if (sscanf(line, "tap %d %d", &a, &b) == 2) {
        press(a, b, true);
        vTaskDelay(pdMS_TO_TICKS(250));   // LVGL may be busy for a while (rendering a page): a finger is longer too
        press(a, b, false);
        printf("OK tap %d %d\n", a, b);
    } else if (sscanf(line, "drag %d %d %d %d", &a, &b, &c, &d) == 4) {
        for (int i = 0; i <= 20; i++) {
            press(a + (c - a) * i / 20, b + (d - b) * i / 20, true);
            vTaskDelay(pdMS_TO_TICKS(25));
        }
        press(c, d, false);
        printf("OK drag\n");
    } else if (!strncmp(line, "bench", 5)) {
        // memory write speed (32-bit stores, unrolled): a stripe-sized PSRAM buffer filled again and again (stays
        // in the L2 cache?) against a 1 MB one (cannot)
        size_t sizes[3] = { 60 * 1024, 120 * 1024, 1024 * 1024 };
        for (int k = 0; k < 3; k++) {
            uint32_t *b = heap_caps_aligned_alloc(128, sizes[k], MALLOC_CAP_SPIRAM);
            if (!b) continue;
            size_t n = sizes[k] / 4;
            int reps = k == 2 ? 4 : 32;
            int64_t t0 = esp_timer_get_time();
            for (int r = 0; r < reps; r++) {
                uint32_t v = 0x12345678u * (r + 1);
                for (size_t i = 0; i < n; i += 8) {
                    b[i] = v; b[i + 1] = v; b[i + 2] = v; b[i + 3] = v;
                    b[i + 4] = v; b[i + 5] = v; b[i + 6] = v; b[i + 7] = v;
                }
            }
            int64_t us = (esp_timer_get_time() - t0) / reps;
            printf("BENCH psram %u KB: %d us per fill, %d MB/s\n", (unsigned)(sizes[k] / 1024), (int)us,
                   (int)(sizes[k] / (us ? us : 1)));
            heap_caps_free(b);
        }
    } else if (sscanf(line, "invtrace %d", &a) == 1) {
        extern volatile int g_inv_trace;
        g_inv_trace = a;
        printf("OK invtrace\n");
    } else if (sscanf(line, "specsim %d", &a) == 1) {
        // profiling: a moving spectrum without sound (noise into the analyser at the real rate) for a seconds
        static float noise[360];
        uint32_t seed = 1;
        for (int t = 0; t < a * 1000 / 8; t++) {
            float amp = 0.2f + 0.8f * (float)((t / 25) % 4) / 3.0f;
            for (int i = 0; i < 360; i++) {
                seed = seed * 1664525u + 1013904223u;
                noise[i] = amp * ((int32_t)seed / 2147483648.0f);
            }
            spectrum_feed(noise, 360);
            vTaskDelay(pdMS_TO_TICKS(8));
        }
        printf("OK specsim\n");
    } else if (!strncmp(line, "blank", 5)) {
        // profiling: an opaque full-screen object on the top layer (again: away); redraw then costs one plain fill
        static lv_obj_t *blank;
        lvgl_port_lock(0);
        if (blank) {
            lv_obj_delete(blank);
            blank = NULL;
        } else {
            blank = lv_obj_create(lv_screen_active());   // the top child: LVGL's cover check then draws only it
            lv_obj_remove_style_all(blank);
            lv_obj_set_size(blank, BOARD_UI_W, BOARD_UI_H);
            lv_obj_set_style_bg_color(blank, lv_color_hex(0x203040), 0);
            lv_obj_set_style_bg_opa(blank, LV_OPA_COVER, 0);
        }
        lvgl_port_unlock();
        printf("OK blank\n");
    } else if (!strncmp(line, "strip ", 6)) {
        lvgl_port_lock(0);
        int n = strip(lv_screen_active(), line[6]);
        lvgl_port_unlock();
        printf("OK strip %d\n", n);
    } else if (!strncmp(line, "redraw", 6)) {
        lvgl_port_lock(0);
        lv_obj_invalidate(lv_screen_active());
        lvgl_port_unlock();
        printf("OK redraw\n");
    } else if (sscanf(line, "hit %d %d", &a, &b) == 2) {
        // which object a touch at x,y reaches (top layer first), with its parents
        lvgl_port_lock(0);
        lv_point_t pt = { a, b };
        lv_obj_t *o = lv_indev_search_obj(lv_layer_top(), &pt);
        const char *where = "top";
        if (!o) { o = lv_indev_search_obj(lv_screen_active(), &pt); where = "screen"; }
        printf("HIT %s:", where);
        for (int k = 0; o && k < 8; k++, o = lv_obj_get_parent(o)) {
            lv_area_t ar;
            lv_obj_get_coords(o, &ar);
            const char *cls = lv_obj_check_type(o, &lv_button_class) ? "btn" : lv_obj_check_type(o, &lv_label_class) ? "label"
                            : lv_obj_check_type(o, &lv_image_class) ? "img" : "obj";
            const char *nm = lv_obj_get_name(o);
            printf(" <%s%s%s %d,%d-%d,%d>", cls, nm ? ":" : "", nm ? nm : "", (int)ar.x1, (int)ar.y1, (int)ar.x2, (int)ar.y2);
        }
        printf("\n");
        lv_indev_t *iv = lv_indev_get_next(NULL);
        for (int k = 0; iv && k < 4; k++, iv = lv_indev_get_next(iv))
            printf("INDEV %d type %d state %d active %p\n", k, lv_indev_get_type(iv), lv_indev_get_state(iv),
                   (void *)lv_indev_get_active_obj());
        lvgl_port_unlock();
    } else if (!strncmp(line, "c5ota", 5)) {
        printf("C5OTA start\n");
        printf("C5OTA result %d\n", (int)wifi_update_c5());
    } else if (!strncmp(line, "where", 5)) {
        extern volatile const char *g_where;
        extern volatile uint32_t g_ticks, g_flushes, g_flush_in;
        printf("WHERE %s ticks %lu flushes %lu/%lu\n", g_where, (unsigned long)g_ticks, (unsigned long)g_flushes,
               (unsigned long)g_flush_in);
    } else if (!strncmp(line, "noflush", 7)) {
        extern volatile bool g_noflush;
        g_noflush = !g_noflush;
        printf("OK noflush %d\n", g_noflush);
    } else if (!strncmp(line, "perf", 4)) {
        // what drawing cost since the last "perf": refreshes, time per refresh, pixels sent to the panel
        extern volatile uint32_t g_refr_n, g_refr_us, g_flush_px;
        uint32_t n = g_refr_n, us = g_refr_us, px = g_flush_px;
        g_refr_n = g_refr_us = g_flush_px = 0;
        printf("PERF refreshes %lu, %lu ms each, %lu ms in all, %lu kpx\n", (unsigned long)n,
               (unsigned long)(n ? us / n / 1000 : 0), (unsigned long)(us / 1000), (unsigned long)(px / 1000));
    } else if (!strncmp(line, "heap", 4)) {
        printf("HEAP internal %u free (min %u), PSRAM %u free, tasks %u\n",
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM), (unsigned)uxTaskGetNumberOfTasks());
    } else if (line[0]) {
        printf("ERR unknown: %s\n", line);
    }
}

static void devcon_task(void *arg)
{
    char line[64];
    int n = 0;
    for (;;) {
        uint8_t ch;
        if (uart_read_bytes(UART_NUM_0, &ch, 1, portMAX_DELAY) != 1) continue;
        if (ch == '\r' || ch == '\n') {
            line[n] = 0;
            handle(line);
            n = 0;
        } else if (n < (int)sizeof(line) - 1) {
            line[n++] = (char)ch;
        }
    }
}

void devcon_init(lv_display_t *disp)
{
    if (uart_driver_install(UART_NUM_0, 1024, 0, 0, NULL, 0) != ESP_OK) {
        ESP_LOGW(TAG, "UART0 driver not installed, dev console off");
        return;
    }
    lvgl_port_lock(0);
    lv_indev_t *v = lv_indev_create();
    lv_indev_set_type(v, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(v, vptr_read);
    lv_indev_set_display(v, disp);
    lvgl_port_unlock();
    if (xTaskCreatePinnedToCoreWithCaps(devcon_task, "devcon", 16384, NULL, 2, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS)
        ESP_LOGE(TAG, "no memory for the dev console task");   // lv_snapshot renders in this task
    ESP_LOGI(TAG, "dev console on UART0: snap [n] | tap x y | drag x1 y1 x2 y2 | heap");
}
