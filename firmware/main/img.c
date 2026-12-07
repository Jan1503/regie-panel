// Picture cache for lv_image objects (see img.h). Everything but the fetch and decode runs under the LVGL lock.
// img_set only notes what a picture should show; a timer hands the workers the pictures that are on screen now,
// a few at a time. Queuing everything at once filled the queue (64) on long grids: what did not fit was dropped
// and stayed empty until the page was opened again, and a list of 60 stations fetched 60 logos nobody saw.
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include "img.h"
#include "jpg.h"
#include "api.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "mbedtls/base64.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

#define ENTRIES   160
#define BINDS     400
#define BUDGET    (8u << 20)
#define WORKERS   2
#define IN_FLIGHT 4      // jobs queued or running at a time
#define RETRY_US  30000000

static const char *TAG = "img";

enum { E_EMPTY, E_WANT, E_LOADING, E_READY, E_FAILED };   // E_WANT: wanted, waits until it is on screen

typedef struct {
    char *key;           // src|w|h|flags
    uint32_t hash;
    uint8_t state;
    bool fetching;       // a job for it is queued or running
    bool again;          // E_READY, but fetch it again (IMG_FRESH)
    char *src;           // what to fetch, and how
    int w, h, flags;
    int refs;
    uint32_t used;
    int64_t failed_at;
    jpg_img_t pic;
    lv_image_dsc_t dsc;
} entry_t;

typedef struct { lv_obj_t *obj; int e; } bind_t;

typedef struct {
    int e;
    uint32_t hash;
    char *src;
    int w, h, flags;
} job_t;

static entry_t s_e[ENTRIES];
static bind_t s_b[BINDS];
static uint32_t s_clock;
static QueueHandle_t s_jobs;
static size_t s_bytes;
static int s_in_flight;   // LVGL lock

static char *ps_strdup(const char *s)
{
    size_t n = strlen(s) + 1;
    char *d = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (d) memcpy(d, s, n);
    return d;
}

static uint32_t fnv(const char *s)
{
    uint32_t h = 2166136261u;
    while (*s) h = (h ^ (uint8_t)*s++) * 16777619u;
    return h;
}

size_t img_cache_bytes(void) { return s_bytes; }

static void entry_clear(entry_t *e)
{
    s_bytes -= e->pic.cap;
    jpg_free(&e->pic);
    free(e->key);
    free(e->src);
    memset(e, 0, sizeof(*e));
}

// Room for one more: an empty slot, else the least used one nobody shows.
static int entry_alloc(void)
{
    int best = -1;
    for (int i = 0; i < ENTRIES; i++) {
        if (s_e[i].state == E_EMPTY) return i;
        if (s_e[i].refs || s_e[i].state == E_LOADING) continue;
        if (best < 0 || s_e[i].used < s_e[best].used) best = i;
    }
    if (best >= 0) entry_clear(&s_e[best]);
    return best;
}

static void trim(void)
{
    while (s_bytes > BUDGET) {
        int best = -1;
        for (int i = 0; i < ENTRIES; i++) {
            if (s_e[i].state != E_READY || s_e[i].refs) continue;
            if (best < 0 || s_e[i].used < s_e[best].used) best = i;
        }
        if (best < 0) return;
        entry_clear(&s_e[best]);
    }
}

static int bind_find(lv_obj_t *obj)
{
    for (int i = 0; i < BINDS; i++) if (s_b[i].obj == obj) return i;
    return -1;
}

static void unbind(int b)
{
    if (b < 0) return;
    int e = s_b[b].e;
    if (e >= 0 && s_e[e].refs > 0) s_e[e].refs--;
    s_b[b].obj = NULL;
    s_b[b].e = -1;
}

static void deleted_cb(lv_event_t *ev)
{
    unbind(bind_find(lv_event_get_target_obj(ev)));
}

static void show(lv_obj_t *obj, entry_t *e)
{
    // The same descriptor may carry a new picture (IMG_FRESH): LVGL must not keep the old one.
    lv_image_set_src(obj, &e->dsc);
    lv_obj_invalidate(obj);
    // A picture frame (ui_pic) the picture fills: its background and placeholder are hidden under it but
    // still cost a fill (and a half-transparent blend) on every redraw, which made scrolling grids slow.
    lv_obj_t *f = lv_obj_get_parent(obj);
    const char *nm = f ? lv_obj_get_name(f) : NULL;
    if (nm && !strcmp(nm, "frame") && e->dsc.header.w >= lv_obj_get_width(f) && e->dsc.header.h >= lv_obj_get_height(f)) {
        lv_obj_set_style_bg_opa(f, LV_OPA_TRANSP, 0);
        for (uint32_t i = 0; i < lv_obj_get_child_count(f); i++) {
            lv_obj_t *c = lv_obj_get_child(f, i);
            if (c != obj) lv_obj_add_flag(c, LV_OBJ_FLAG_HIDDEN);
        }
    }
}

// verpixeld before /api/image (404): JPEG addresses and JPEG data URIs are fetched and scaled here instead.
// PNG, WebP and "@current" need verpixeld's converter. Asked again every 5 minutes (after an update).
static volatile int64_t s_no_api_until;

static bool can_direct(const char *src)
{
    return !strncmp(src, "http://", 7) || !strncmp(src, "https://", 8) || !strncmp(src, "data:image/jpeg;base64,", 23) ||
           !strncmp(src, "data:image/jpg;base64,", 22);
}

// Fetches src as it is (or decodes a data URI). Returns the HTTP status (200 with data).
static int fetch_direct(api_conn_t *k, const char *src, char **data, size_t *len)
{
    if (!strncmp(src, "data:", 5)) {
        const char *b = strchr(src, ',');
        if (!b) return -1;
        b++;
        size_t n = strlen(b), out = 0;
        unsigned char *buf = heap_caps_malloc(n * 3 / 4 + 4, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!buf) return -1;
        if (mbedtls_base64_decode(buf, n * 3 / 4 + 4, &out, (const unsigned char *)b, n) != 0) {
            free(buf);
            return -1;
        }
        *data = (char *)buf;
        *len = out;
        return 200;
    }
    return api_conn_fetch(k, "GET", src, NULL, data, len, 4 << 20);
}

static void worker(void *arg)
{
    api_conn_t *k = api_conn_new();
    jpg_img_t raw = { 0 };
    job_t j;
    for (;;) {
        if (!xQueueReceive(s_jobs, &j, portMAX_DELAY)) continue;
        char url[700];
        char *data = NULL;
        size_t len = 0;
        int st = -1;
        bool post = false;
        bool direct = (j.flags & IMG_DIRECT) || (esp_timer_get_time() < s_no_api_until && can_direct(j.src));
        if (direct) {
            strlcpy(url, j.src, sizeof(url));
        } else if (!strncmp(j.src, "data:", 5) || strlen(j.src) > 160) {   // escaped, a longer one would not fit
            post = true;
            api_url("/api/image", url, sizeof(url));
        } else {
            char esc[500], path[640];
            snprintf(path, sizeof(path), "/api/image?src=%s&w=%d&h=%d&fit=%s", api_esc(j.src, esc, sizeof(esc)), j.w,
                     j.h, (j.flags & IMG_COVER) ? "cover" : "contain");
            if (!api_url(path, url, sizeof(url))) url[0] = 0;
        }
        if (direct && !(j.flags & IMG_DIRECT)) {
            st = fetch_direct(k, j.src, &data, &len);
        } else if (url[0]) {
            if (post) {
                cJSON *o = cJSON_CreateObject();
                cJSON_AddStringToObject(o, "src", j.src);
                cJSON_AddNumberToObject(o, "w", j.w);
                cJSON_AddNumberToObject(o, "h", j.h);
                cJSON_AddStringToObject(o, "fit", (j.flags & IMG_COVER) ? "cover" : "contain");
                char *body = cJSON_PrintUnformatted(o);
                cJSON_Delete(o);
                st = api_conn_fetch(k, "POST", url, body, &data, &len, 4 << 20);
                free(body);
            } else {
                st = api_conn_fetch(k, "GET", url, NULL, &data, &len, 4 << 20);
            }
        }
        if (!direct && j.src[0] != '@' && (st == 404 || st == 405)) {   // this verpixeld has no /api/image yet
            if (esp_timer_get_time() >= s_no_api_until) ESP_LOGW(TAG, "verpixeld has no /api/image: JPEGs come directly");
            s_no_api_until = esp_timer_get_time() + 300000000LL;
            if (can_direct(j.src)) {
                free(data);
                data = NULL;
                len = 0;
                direct = true;
                st = fetch_direct(k, j.src, &data, &len);
            }
        }
        jpg_img_t pic = { 0 };
        bool ok = false;
        if (st == 200 && data && len > 4) {
            if (direct) {
                ok = jpg_decode((uint8_t *)data, len, &raw) == ESP_OK &&
                     jpg_scale(&raw, &pic, j.w, j.h, j.flags & IMG_COVER) == ESP_OK;
            } else {
                ok = jpg_decode((uint8_t *)data, len, &pic) == ESP_OK;
            }
        }
        if (!ok && st == 200 && data && len > 4)
            ESP_LOGW(TAG, "not decodable (%u bytes, %02x %02x %02x %02x, %s): %.100s", (unsigned)len, (uint8_t)data[0],
                     (uint8_t)data[1], (uint8_t)data[2], (uint8_t)data[3], direct ? "direct" : "api", j.src);
        free(data);
        // Cameras' big frames: let the scratch buffer go when it got large.
        if (raw.cap > (1u << 20)) jpg_free(&raw);

        lvgl_port_lock(0);
        s_in_flight--;
        entry_t *e = &s_e[j.e];
        if (e->hash == j.hash) e->fetching = false;
        if (e->hash == j.hash && (e->state == E_LOADING || e->state == E_READY)) {
            if (ok) {
                s_bytes -= e->pic.cap;
                jpg_free(&e->pic);
                e->pic = pic;
                s_bytes += pic.cap;
                memset(&e->dsc, 0, sizeof(e->dsc));
                e->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
                e->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
                e->dsc.header.w = pic.w;
                e->dsc.header.h = pic.h;
                e->dsc.header.stride = pic.stride * 2;
                e->dsc.data = (const uint8_t *)pic.px;
                e->dsc.data_size = (uint32_t)pic.stride * 2 * pic.h;
                e->state = E_READY;
                for (int b = 0; b < BINDS; b++)
                    if (s_b[b].obj && s_b[b].e == j.e) show(s_b[b].obj, e);
                trim();
            } else if (e->state == E_LOADING) {
                e->state = E_FAILED;
                e->failed_at = esp_timer_get_time();
            }
        } else {
            jpg_free(&pic);
        }
        lvgl_port_unlock();
        free(j.src);
    }
}

// Its frame stands for the picture: an image without a picture yet has no size and counts as not visible.
static bool on_screen(lv_obj_t *img)
{
    lv_obj_t *p = lv_obj_get_parent(img);
    return lv_obj_is_visible(p ? p : img);
}

static void pump_cb(lv_timer_t *t)
{
    if (s_in_flight >= IN_FLIGHT) return;
    int64_t now = esp_timer_get_time();
    for (int b = 0; b < BINDS && s_in_flight < IN_FLIGHT; b++) {
        if (!s_b[b].obj || s_b[b].e < 0) continue;
        entry_t *en = &s_e[s_b[b].e];
        if (en->fetching || !en->src) continue;
        bool due = en->state == E_WANT || (en->state == E_READY && en->again) ||
                   (en->state == E_FAILED && now - en->failed_at > RETRY_US);
        if (!due || !on_screen(s_b[b].obj)) continue;
        job_t j = { .e = s_b[b].e, .hash = en->hash, .src = ps_strdup(en->src), .w = en->w, .h = en->h,
                    .flags = en->flags };
        if (!j.src || xQueueSendToBack(s_jobs, &j, 0) != pdTRUE) {
            free(j.src);
            return;
        }
        s_in_flight++;
        en->fetching = true;
        en->again = false;
        if (en->state != E_READY) en->state = E_LOADING;
    }
}

void img_init(void)
{
    jpg_init();
    s_jobs = xQueueCreate(IN_FLIGHT + 2, sizeof(job_t));
    lvgl_port_lock(0);
    lv_timer_create(pump_cb, 50, NULL);
    lvgl_port_unlock();
    for (int i = 0; i < BINDS; i++) s_b[i].e = -1;
    for (int i = 0; i < WORKERS; i++) xTaskCreatePinnedToCoreWithCaps(worker, i ? "img1" : "img0", 8192, NULL, 4, NULL, 0, MALLOC_CAP_SPIRAM);
}

void img_set(lv_obj_t *obj, const char *src, int w, int h, int flags)
{
    if (!obj || !s_jobs) return;
    int b = bind_find(obj);
    if (!src || !src[0]) {
        if (b >= 0) unbind(b);
        lv_image_set_src(obj, NULL);
        return;
    }
    char key[520];
    snprintf(key, sizeof(key), "%.480s|%d|%d|%d", src, w, h, flags & (IMG_COVER | IMG_DIRECT));
    uint32_t hash = fnv(key);
    int e = -1;
    for (int i = 0; i < ENTRIES; i++)
        if (s_e[i].state != E_EMPTY && s_e[i].hash == hash && !strcmp(s_e[i].key, key)) { e = i; break; }
    bool same = b >= 0 && s_b[b].e == e && e >= 0;
    if (!same) {
        if (b >= 0) unbind(b);
        else {
            for (b = 0; b < BINDS && s_b[b].obj; b++) { }
            if (b == BINDS) return;   // too many pictures on screen: leave this one empty
            lv_obj_add_event_cb(obj, deleted_cb, LV_EVENT_DELETE, NULL);
        }
        if (e < 0) {
            e = entry_alloc();
            if (e < 0) return;
            s_e[e].key = ps_strdup(key);
            s_e[e].hash = hash;
            s_e[e].state = E_EMPTY;
        }
        s_b[b].obj = obj;
        s_b[b].e = e;
        s_e[e].refs++;
    }
    entry_t *en = &s_e[e];
    en->used = ++s_clock;
    bool fetch = false;
    if (en->state == E_EMPTY) fetch = true;
    else if (en->state == E_FAILED && esp_timer_get_time() - en->failed_at > RETRY_US) fetch = true;
    else if (en->state == E_READY && (flags & IMG_FRESH)) fetch = true;
    if (en->fetching) fetch = false;
    if (en->state == E_READY) {
        if (!same) show(obj, en);
    } else if (!same) {
        lv_image_set_src(obj, NULL);
    }
    if (fetch) {   // pump_cb fetches it once it is on screen
        if (!en->src || strcmp(en->src, src)) {
            free(en->src);
            en->src = ps_strdup(src);
        }
        en->w = w;
        en->h = h;
        en->flags = flags;
        if (en->state == E_READY) en->again = true;
        else en->state = E_WANT;
    }
}

bool img_busy(lv_obj_t *obj)
{
    int b = bind_find(obj);
    return b >= 0 && s_b[b].e >= 0 && s_e[s_b[b].e].fetching;
}

bool img_ready(lv_obj_t *obj)
{
    int b = bind_find(obj);
    return b >= 0 && s_b[b].e >= 0 && s_e[s_b[b].e].state == E_READY;
}
