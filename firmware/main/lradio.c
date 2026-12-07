// The panel's own radio (see lradio.h): HTTP(S) stream -> ICY metadata stripped -> esp_audio_codec's simple
// decoder (MP3, AAC, OGG, FLAC, TS) -> 48 kHz stereo (linear resampling) -> audio_local_write. Playlists
// (.m3u, .pls) are followed to their first address. Reconnects a few times when the stream breaks.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include "lradio.h"
#include "audio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_audio_simple_dec.h"
#include "esp_audio_simple_dec_default.h"
#include "esp_audio_dec_default.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

static const char *TAG = "lradio";

#define IN_CHUNK   4096
#define PCM_MAX    (32 * 1024)

static SemaphoreHandle_t s_mx, s_go;
static volatile int s_state = LR_OFF;
static volatile bool s_abort;
static volatile uint32_t s_gen, s_req;
static char s_station[64], s_url[300], s_logo[300], s_title[120], s_err[64];

// per connection (event handler)
static int s_metaint;
static char s_ctype[48], s_location[300];

// The task's word on request req: dropped when the user has asked for something else meanwhile (another
// station, stop), so a late "playing" or "failed" never overwrites what the user did last.
static void set_state(uint32_t req, int st, const char *err)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    bool current = s_req == req;
    if (current) {
        s_state = st;
        strlcpy(s_err, err ? err : "", sizeof(s_err));
        s_gen++;
        if (st == LR_OFF || st == LR_ERROR) audio_local_claim(false);   // verpixeld's sound may play again
    }
    xSemaphoreGive(s_mx);
}

int lradio_state(void) { return s_state; }
bool lradio_active(void) { return s_state == LR_CONNECTING || s_state == LR_PLAYING; }
uint32_t lradio_gen(void) { return s_gen; }
const char *lradio_url(void) { return s_url; }

void lradio_info(char *station, size_t scap, char *logo, size_t lcap, char *title, size_t tcap, char *err, size_t ecap)
{
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(station, s_station, scap);
    strlcpy(logo, s_logo, lcap);
    strlcpy(title, s_title, tcap);
    strlcpy(err, s_err, ecap);
    xSemaphoreGive(s_mx);
}

void lradio_play(const char *name, const char *url, const char *logo)
{
    if (!s_mx || !url || !url[0]) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    strlcpy(s_station, name ? name : "", sizeof(s_station));
    strlcpy(s_url, url, sizeof(s_url));
    strlcpy(s_logo, logo ? logo : "", sizeof(s_logo));
    s_title[0] = 0;
    s_err[0] = 0;
    s_state = LR_CONNECTING;
    s_req++;
    s_gen++;
    audio_local_claim(true);
    xSemaphoreGive(s_mx);
    s_abort = true;
    audio_local_flush();
    xSemaphoreGive(s_go);
}

void lradio_stop(void)
{
    if (!s_mx) return;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    s_req++;
    s_state = LR_OFF;
    s_title[0] = 0;
    s_err[0] = 0;
    s_gen++;
    audio_local_claim(false);
    xSemaphoreGive(s_mx);
    s_abort = true;
    audio_local_flush();
    xSemaphoreGive(s_go);   // ends a wait before the next try
}

static esp_err_t on_http(esp_http_client_event_t *e)
{
    if (e->event_id == HTTP_EVENT_ON_HEADER) {
        if (!strcasecmp(e->header_key, "icy-metaint")) s_metaint = atoi(e->header_value);
        else if (!strcasecmp(e->header_key, "content-type")) strlcpy(s_ctype, e->header_value, sizeof(s_ctype));
        else if (!strcasecmp(e->header_key, "location")) strlcpy(s_location, e->header_value, sizeof(s_location));
    }
    return ESP_OK;
}

static esp_audio_simple_dec_type_t type_of(const char *ctype, const char *url)
{
    char c[48];
    size_t i = 0;
    for (; ctype[i] && i < sizeof(c) - 1; i++) c[i] = tolower((unsigned char)ctype[i]);
    c[i] = 0;
    if (strstr(c, "aac") || strstr(c, "mp4")) return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
    if (strstr(c, "mpeg") || strstr(c, "mp3")) return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
    if (strstr(c, "ogg")) return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    if (strstr(c, "flac")) return ESP_AUDIO_SIMPLE_DEC_TYPE_FLAC;
    if (strstr(c, "mp2t")) return ESP_AUDIO_SIMPLE_DEC_TYPE_TS;
    if (strcasestr(url, ".aac")) return ESP_AUDIO_SIMPLE_DEC_TYPE_AAC;
    if (strcasestr(url, ".ogg") || strcasestr(url, ".opus")) return ESP_AUDIO_SIMPLE_DEC_TYPE_OGG;
    return ESP_AUDIO_SIMPLE_DEC_TYPE_MP3;
}

static bool is_playlist(const char *ctype, const char *url)
{
    return strcasestr(ctype, "mpegurl") || strcasestr(ctype, "scpls") || strcasestr(ctype, "x-pls") ||
           strcasestr(url, ".m3u") || strcasestr(url, ".pls");
}

// "StreamTitle='Artist - Title';StreamUrl='';"
static void meta(const char *m)
{
    const char *p = strstr(m, "StreamTitle='");
    if (!p) return;
    p += 13;
    const char *e = strstr(p, "';");
    if (!e) e = p + strlen(p);
    char t[120];
    size_t n = (size_t)(e - p) < sizeof(t) - 1 ? (size_t)(e - p) : sizeof(t) - 1;
    memcpy(t, p, n);
    t[n] = 0;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (strcmp(t, s_title)) {
        strlcpy(s_title, t, sizeof(s_title));
        s_gen++;
        ESP_LOGI(TAG, "title: %s", t);
    }
    xSemaphoreGive(s_mx);
}

// ---- resampler: any rate, 1 or 2 channels -> 48 kHz stereo -------------------------------------

typedef struct {
    uint32_t rate;
    int ch;
    double pos;        // position in the input, frames (fraction carried over)
    int16_t last[2];   // the frame before the current block
    bool have_last;
} rs_t;

static int16_t *s_out;   // 48 kHz stereo scratch

static bool push(rs_t *r, const int16_t *in, int frames, volatile bool *abort)
{
    if (frames <= 0) return true;
    double step = (double)r->rate / AUDIO_RATE;
    if (r->rate == AUDIO_RATE && r->ch == 2) return audio_local_write(in, frames, abort) >= 0 || *abort;
    int o = 0;
    const int cap = PCM_MAX / 4;
    // input frame k (k = -1 is r->last)
    for (;;) {
        int k = (int)r->pos;
        if (k + 1 >= frames) break;
        double f = r->pos - k;
        int16_t a0, a1, b0, b1;
        if (k < 0) {
            a0 = r->last[0];
            a1 = r->last[1];
        } else {
            a0 = in[k * r->ch];
            a1 = in[k * r->ch + (r->ch - 1)];
        }
        b0 = in[(k + 1) * r->ch];
        b1 = in[(k + 1) * r->ch + (r->ch - 1)];
        s_out[2 * o] = (int16_t)(a0 + (b0 - a0) * f);
        s_out[2 * o + 1] = (int16_t)(a1 + (b1 - a1) * f);
        o++;
        r->pos += step;
        if (o == cap) {
            if (audio_local_write(s_out, o, abort) < 0) return false;
            o = 0;
        }
    }
    if (o && audio_local_write(s_out, o, abort) < 0) return false;
    r->last[0] = in[(frames - 1) * r->ch];
    r->last[1] = in[(frames - 1) * r->ch + (r->ch - 1)];
    r->pos -= frames;   // the last input frame becomes k = -1
    return true;
}

// ---- one connection -----------------------------------------------------------------------------

typedef enum { RUN_STOPPED, RUN_BROKEN, RUN_FAILED, RUN_TAKEN } run_t;

static run_t stream(const char *url0, uint32_t req, char *err, size_t ecap)
{
    char url[300];
    strlcpy(url, url0, sizeof(url));
    esp_http_client_handle_t c = NULL;
    uint8_t *in = heap_caps_malloc(IN_CHUNK + 16, MALLOC_CAP_SPIRAM);
    uint8_t *pcm = heap_caps_malloc(PCM_MAX, MALLOC_CAP_SPIRAM);
    esp_audio_simple_dec_handle_t dec = NULL;
    run_t result = RUN_BROKEN;
    if (!in || !pcm) {
        strlcpy(err, "out of memory", ecap);
        result = RUN_FAILED;
        goto out;
    }
    for (int hop = 0; hop < 5; hop++) {
        s_metaint = 0;
        s_ctype[0] = s_location[0] = 0;
        esp_http_client_config_t cfg = {
            .url = url, .timeout_ms = 10000, .buffer_size = 4096, .user_agent = "verpixeld-audio-p4",
            .event_handler = on_http, .disable_auto_redirect = true, .skip_cert_common_name_check = true,
        };
        c = esp_http_client_init(&cfg);
        if (!c) {
            strlcpy(err, "no HTTP client", ecap);
            result = RUN_FAILED;
            goto out;
        }
        esp_http_client_set_header(c, "Icy-MetaData", "1");
        if (esp_http_client_open(c, 0) != ESP_OK) {
            strlcpy(err, "cannot connect", ecap);
            goto out;
        }
        esp_http_client_fetch_headers(c);
        int st = esp_http_client_get_status_code(c);
        if (st >= 300 && st < 400 && s_location[0]) {
            strlcpy(url, s_location, sizeof(url));
            esp_http_client_cleanup(c);
            c = NULL;
            continue;
        }
        if (st != 200) {
            snprintf(err, ecap, "HTTP %d", st);
            result = st == 404 || st == 403 ? RUN_FAILED : RUN_BROKEN;
            goto out;
        }
        if (is_playlist(s_ctype, url)) {
            // read the list, take its first address
            int n = esp_http_client_read(c, (char *)in, IN_CHUNK);
            in[n > 0 ? n : 0] = 0;
            char *line = strtok((char *)in, "\r\n");
            url[0] = 0;
            for (; line; line = strtok(NULL, "\r\n")) {
                char *h = strstr(line, "http");
                if (h && (!strncmp(h, "http://", 7) || !strncmp(h, "https://", 8))) {
                    strlcpy(url, h, sizeof(url));
                    break;
                }
            }
            esp_http_client_cleanup(c);
            c = NULL;
            if (!url[0]) {
                strlcpy(err, "empty playlist", ecap);
                result = RUN_FAILED;
                goto out;
            }
            continue;
        }
        break;
    }
    if (!c) {
        strlcpy(err, "too many redirects", ecap);
        result = RUN_FAILED;
        goto out;
    }
    esp_audio_simple_dec_cfg_t dc = { .dec_type = type_of(s_ctype, url) };
    if (esp_audio_simple_dec_open(&dc, &dec) != ESP_AUDIO_ERR_OK) {
        snprintf(err, ecap, "no decoder for %s", s_ctype[0] ? s_ctype : "this stream");
        result = RUN_FAILED;
        goto out;
    }
    ESP_LOGI(TAG, "%s: %s, metaint %d", url, s_ctype, s_metaint);

    rs_t rs = { 0 };
    int to_meta = s_metaint;     // audio bytes until the next metadata block
    int meta_left = -1;          // bytes of metadata still to read (-1: next byte is its length)
    char mbuf[4096];
    int mlen = 0;
    bool started = false;
    for (;;) {
        if (s_req != req) { result = RUN_STOPPED; break; }
        int n = esp_http_client_read(c, (char *)in, IN_CHUNK);
        if (n <= 0) {
            strlcpy(err, "stream ended", ecap);
            result = RUN_BROKEN;
            break;
        }
        // split audio and ICY metadata
        int a = 0;
        uint8_t *audio = in;
        for (int i = 0; i < n; i++) {
            if (!s_metaint || to_meta > 0) {
                audio[a++] = in[i];
                if (s_metaint) to_meta--;
                continue;
            }
            if (meta_left < 0) {
                meta_left = in[i] * 16;
                mlen = 0;
                if (!meta_left) { to_meta = s_metaint; meta_left = -1; }
                continue;
            }
            if (mlen < (int)sizeof(mbuf) - 1) mbuf[mlen++] = in[i];
            if (--meta_left == 0) {
                mbuf[mlen] = 0;
                meta(mbuf);
                to_meta = s_metaint;
                meta_left = -1;
            }
        }
        esp_audio_simple_dec_raw_t raw = { .buffer = audio, .len = a };
        while (raw.len) {
            esp_audio_simple_dec_out_t out = { .buffer = pcm, .len = PCM_MAX };
            esp_audio_err_t r = esp_audio_simple_dec_process(dec, &raw, &out);
            if (r == ESP_AUDIO_ERR_BUFF_NOT_ENOUGH) {   // cannot happen with 32 KB, but do not spin
                raw.len = 0;
                break;
            }
            if (r != ESP_AUDIO_ERR_OK && r != ESP_AUDIO_ERR_DATA_LACK && r != ESP_AUDIO_ERR_CONTINUE) {
                ESP_LOGW(TAG, "decode error %d", r);
                raw.len = 0;   // drop the chunk, try the next one
                break;
            }
            raw.buffer += raw.consumed;
            raw.len -= raw.consumed;
            if (out.decoded_size) {
                esp_audio_simple_dec_info_t info;
                esp_audio_simple_dec_get_info(dec, &info);
                if (info.bits_per_sample != 16 || !info.channel || !info.sample_rate) continue;
                if (info.sample_rate != rs.rate || info.channel != rs.ch) {
                    rs = (rs_t){ .rate = info.sample_rate, .ch = info.channel > 2 ? 2 : info.channel };
                    ESP_LOGI(TAG, "%lu Hz, %d ch, %lu kbit/s", (unsigned long)info.sample_rate, info.channel,
                             (unsigned long)(info.bitrate / 1000));
                }
                if (!started) {
                    started = true;
                    set_state(req, LR_PLAYING, NULL);
                }
                int frames = out.decoded_size / (2 * info.channel);
                if (info.channel > 2) frames = 0;   // not for this speaker
                if (!push(&rs, (const int16_t *)pcm, frames, &s_abort)) {
                    result = s_abort ? RUN_STOPPED : RUN_TAKEN;
                    goto out;
                }
            }
            if (r == ESP_AUDIO_ERR_DATA_LACK) break;
            if (!raw.consumed && !out.decoded_size) break;
        }
    }
out:
    if (dec) esp_audio_simple_dec_close(dec);
    if (c) esp_http_client_cleanup(c);
    free(in);
    free(pcm);
    return result;
}

static void task(void *arg)
{
    for (;;) {
        xSemaphoreTake(s_go, portMAX_DELAY);
        int tries = 0;
        for (;;) {
            char url[300];
            xSemaphoreTake(s_mx, portMAX_DELAY);
            uint32_t req = s_req;
            strlcpy(url, s_url, sizeof(url));
            bool want = s_state == LR_CONNECTING || s_state == LR_PLAYING;   // not a stale wake after an error
            xSemaphoreGive(s_mx);
            if (!want) break;
            s_abort = false;
            char err[64] = "";
            run_t r = stream(url, req, err, sizeof(err));
            // Another station or stop (or an abort meant for the stream before this one): the next round looks
            // at what is wanted now, without counting it as a failure.
            if (s_req != req || r == RUN_STOPPED) {
                tries = 0;
                continue;
            }
            if (r == RUN_TAKEN) {
                ESP_LOGI(TAG, "verpixeld's sound came: panel radio off");
                set_state(req, LR_OFF, NULL);
                break;
            }
            if (r == RUN_FAILED || ++tries > 4) {
                ESP_LOGW(TAG, "%s: %s", url, err);
                set_state(req, LR_ERROR, err);
                break;
            }
            ESP_LOGW(TAG, "%s: %s, again (%d)", url, err, tries);
            set_state(req, LR_CONNECTING, NULL);
            // wait, but a new station or stop ends the wait (it gives s_go)
            xSemaphoreTake(s_go, pdMS_TO_TICKS(1000 * tries));
        }
    }
}

esp_err_t lradio_init(void)
{
    s_mx = xSemaphoreCreateMutex();
    s_go = xSemaphoreCreateBinary();
    s_out = heap_caps_malloc(PCM_MAX, MALLOC_CAP_SPIRAM);
    esp_audio_dec_register_default();
    esp_audio_simple_dec_register_default();
    xTaskCreatePinnedToCoreWithCaps(task, "lradio", 12288, NULL, 7, NULL, 1, MALLOC_CAP_SPIRAM);
    return ESP_OK;
}
