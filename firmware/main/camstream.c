// See camstream.h. A part of the stream is taken by its Content-Length, or else by the JPEG start and end
// markers (FF D8 ... FF D9; inside a JPEG's data FF is always followed by 00, so FF D9 only ends it).
// Decoding and scaling happen here, on core 0, into three buffers: the one the UI shows, the newest finished
// one, and the one being written. The LVGL task only copies the finished picture to the panel.
#include <string.h>
#include <stdlib.h>
#include <strings.h>
#include "camstream.h"
#include "jpg.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static const char *TAG = "camstream";
#define RX_START (512 * 1024)
#define RX_MAX (4 * 1024 * 1024)

static SemaphoreHandle_t s_mx;
static char s_url[320];
static volatile uint32_t s_gen;      // changes with every start/stop: the task drops what it does
static jpg_img_t s_dec, s_pic[3];
static int s_front = -1, s_ready = -1;   // shown by the UI / newest finished (s_mx)
static int s_out_w, s_out_h;
static uint32_t s_serial, s_bad;
static uint8_t *s_jpg;                   // newest JPEG from the reader, waiting for the decoder (s_mx)
static size_t s_jpg_len, s_jpg_cap;
static uint32_t s_jpg_gen;
static TaskHandle_t s_dtask;
static int64_t s_last_us, s_start_us;
static TaskHandle_t s_task;

static void *ps_realloc(void *p, size_t n) { return heap_caps_realloc(p, n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

// Reader side: hand the JPEG over (an older one not yet decoded is dropped) and go on reading.
static void publish(const uint8_t *d, size_t n, uint32_t gen)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (n > s_jpg_cap) {
        uint8_t *nb = ps_realloc(s_jpg, n + n / 4);
        if (nb) {
            s_jpg = nb;
            s_jpg_cap = n + n / 4;
        }
    }
    if (n <= s_jpg_cap) {
        memcpy(s_jpg, d, n);
        s_jpg_len = n;
        s_jpg_gen = gen;
    }
    xSemaphoreGive(s_mx);
    if (s_dtask) xTaskNotifyGive(s_dtask);
}

// Decoder side: the newest JPEG into a free one of the three pictures.
static void decode(const uint8_t *d, size_t n, uint32_t gen)
{
    if (jpg_decode(d, n, &s_dec) != ESP_OK) {
        s_bad++;
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    int w = 0;
    while (w == s_front || w == s_ready) w++;
    xSemaphoreGive(s_mx);
    if (s_dec.w <= s_out_w && s_dec.h <= s_out_h) {
        // fits already (the server scales): take the decoded picture as it is, the PPA has enough to do
        jpg_img_t t = s_pic[w];
        s_pic[w] = s_dec;
        s_dec = t;
    } else if (jpg_scale(&s_dec, &s_pic[w], s_out_w, s_out_h, false) != ESP_OK) {
        return;
    }
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (gen == s_gen) {
        s_ready = w;
        s_serial++;
        s_last_us = esp_timer_get_time();
    }
    xSemaphoreGive(s_mx);
}

static const uint8_t *find2(const uint8_t *p, const uint8_t *end, uint8_t a, uint8_t b)
{
    for (; p + 1 < end; p++) {
        p = memchr(p, a, end - p - 1);
        if (!p) return NULL;
        if (p[1] == b) return p;
    }
    return NULL;
}

// Reads one connection until it fails or the stream is changed.
static void run(const char *url, uint32_t gen)
{
    esp_http_client_config_t cfg = {
        .url = url,
        .timeout_ms = 6000,
        .buffer_size = 16384,
        .skip_cert_common_name_check = true,   // verpixeld's own certificate, like api.c
        .user_agent = "verpixeld-audio-p4",
    };
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return;
    uint8_t *rx = NULL;
    size_t cap = RX_START, n = 0;
    if (esp_http_client_open(c, 0) != ESP_OK) goto out;
    esp_http_client_fetch_headers(c);
    int st = esp_http_client_get_status_code(c);
    if (st != 200) {
        ESP_LOGW(TAG, "%s: HTTP %d", url, st);
        goto out;
    }
    rx = ps_realloc(NULL, cap);
    if (!rx) goto out;
    uint32_t bytes = 0, frames = 0;
    int64_t t_log = esp_timer_get_time();
    while (gen == s_gen) {
        if (n == cap) {
            if (cap >= RX_MAX) n = 0;   // no end in sight: start over
            else {
                uint8_t *nb = ps_realloc(rx, cap * 2);
                if (!nb) n = 0;
                else { rx = nb; cap *= 2; }
            }
        }
        // small reads: esp_http_client_read waits until it has all it was asked for
        int r = esp_http_client_read(c, (char *)rx + n, cap - n < 8192 ? cap - n : 8192);
        if (r <= 0) break;
        n += r;
        bytes += r;
        for (;;) {
            // a part: headers ("Content-Length: <n>"), an empty line, n bytes of JPEG
            const uint8_t *he = n > 4 ? memmem(rx, n < 1024 ? n : 1024, "\r\n\r\n", 4) : NULL;
            long len = -1;
            if (he) {
                for (const uint8_t *q = rx; q + 15 < he; q++)
                    if (!strncasecmp((const char *)q, "content-length:", 15)) {
                        len = strtol((const char *)q + 15, NULL, 10);
                        break;
                    }
            }
            if (len > 0 && len < RX_MAX) {
                size_t start = he + 4 - rx;
                if (start + len > cap) {   // a picture bigger than the buffer: make room
                    size_t nc = start + len + 4096;
                    uint8_t *nb = ps_realloc(rx, nc);
                    if (!nb) { n = 0; break; }
                    rx = nb;
                    cap = nc;
                }
                if (n < start + len) break;
                if (gen == s_gen) publish(rx + start, len, gen);
                frames++;
                n -= start + len;
                memmove(rx, rx + start + len, n);
                continue;
            }
            // no length given: find the JPEG by its markers
            const uint8_t *soi = find2(rx, rx + n, 0xFF, 0xD8);
            if (!soi) {
                if (!he && n < 1024) break;   // the headers may still be coming
                if (n && rx[n - 1] == 0xFF) { rx[0] = 0xFF; n = 1; } else n = 0;
                break;
            }
            if (soi != rx) {
                n -= soi - rx;
                memmove(rx, soi, n);
            }
            const uint8_t *eoi = find2(rx + 2, rx + n, 0xFF, 0xD9);
            if (!eoi) break;
            size_t jl = eoi + 2 - rx;
            if (gen == s_gen) publish(rx, jl, gen);
            frames++;
            n -= jl;
            memmove(rx, rx + jl, n);
        }
        int64_t now = esp_timer_get_time();
        if (now - t_log > 10000000) {
            ESP_LOGI(TAG, "%lu KB/s, %lu pictures in %d s (%lu not decoded)",
                     (unsigned long)(bytes / 1024 / ((now - t_log) / 1000000)), (unsigned long)frames,
                     (int)((now - t_log) / 1000000), (unsigned long)s_bad);
            s_bad = 0;
            t_log = now;
            bytes = frames = 0;
        }
    }
out:
    free(rx);
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
}

static void decode_task(void *arg)
{
    uint8_t *buf = NULL;
    size_t cap = 0;
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        xSemaphoreTake(s_mx, portMAX_DELAY);
        if (!s_url[0]) {   // stopped: give the ~7 MB of pictures back
            for (int i = 0; i < 3; i++) jpg_free(&s_pic[i]);
            jpg_free(&s_dec);
            free(s_jpg);
            s_jpg = NULL;
            s_jpg_cap = s_jpg_len = 0;
            xSemaphoreGive(s_mx);
            free(buf);
            buf = NULL;
            cap = 0;
            continue;
        }
        size_t n = s_jpg_len;
        uint32_t gen = s_jpg_gen;
        if (n > cap) {
            uint8_t *nb = ps_realloc(buf, n + n / 4);
            if (nb) {
                buf = nb;
                cap = n + n / 4;
            }
        }
        if (n > cap) n = 0;
        if (n) memcpy(buf, s_jpg, n);
        s_jpg_len = 0;
        xSemaphoreGive(s_mx);
        if (n && gen == s_gen) decode(buf, n, gen);
    }
}

static void task(void *arg)
{
    char url[sizeof(s_url)];
    for (;;) {
        uint32_t gen = s_gen;
        xSemaphoreTake(s_mx, portMAX_DELAY);
        strlcpy(url, s_url, sizeof(url));
        xSemaphoreGive(s_mx);
        if (!url[0]) {
            ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
            continue;
        }
        run(url, gen);
        if (gen == s_gen) ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));   // broke off: try again soon
    }
}

static void set(const char *url, int w, int h)
{
    if (!s_mx) s_mx = xSemaphoreCreateMutex();
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_url, url ? url : "", sizeof(s_url));
    s_gen++;
    s_front = s_ready = -1;
    s_jpg_len = 0;
    if (url) {
        s_out_w = w;
        s_out_h = h;
    }
    s_start_us = esp_timer_get_time();
    s_last_us = 0;
    xSemaphoreGive(s_mx);
    if (!s_task && url) {
        if (xTaskCreatePinnedToCoreWithCaps(decode_task, "camdecode", 6144, NULL, 3, &s_dtask, 1, MALLOC_CAP_SPIRAM) != pdPASS)
            s_dtask = NULL;
        if (!s_dtask
            || xTaskCreatePinnedToCoreWithCaps(task, "camstream", 8192, NULL, 3, &s_task, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
            ESP_LOGE(TAG, "no memory for the stream tasks");
            s_task = NULL;
        }
    }
    if (s_task) xTaskNotifyGive(s_task);
    if (s_dtask && !url) xTaskNotifyGive(s_dtask);
}

void camstream_start(const char *url, int w, int h) { set(url, w, h); }
void camstream_stop(void) { set(NULL, 0, 0); }

const jpg_img_t *camstream_take(uint32_t *serial)
{
    if (!s_mx) return NULL;
    const jpg_img_t *p = NULL;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_ready >= 0 && s_serial != *serial) {
        s_front = s_ready;
        s_ready = -1;
        p = &s_pic[s_front];
        *serial = s_serial;
    }
    xSemaphoreGive(s_mx);
    return p;
}

int camstream_stalled_ms(void)
{
    int64_t now = esp_timer_get_time(), last = s_last_us ? s_last_us : s_start_us;
    if (s_last_us && now - s_last_us < 3000000) return 0;
    return (int)((now - last) / 1000);
}
