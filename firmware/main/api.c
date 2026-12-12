// HTTP client for verpixeld's API (see api.h).
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <ctype.h>
#include "api.h"
#include "host.h"
#include "settings.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_lvgl_port.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

#define WORKERS   2
#define MAX_BODY  (1536 * 1024)

static const char *TAG = "api";

struct api_conn {
    esp_http_client_handle_t c;
    char origin[100];
    int timeout_ms;    // 0: 8 s
    bool once;         // no second try on a new connection (the request must not run twice)
};

typedef struct {
    char method[8];
    char *url;
    char *body;
    api_cb_t cb;
    void *ctx;
} job_t;

static QueueHandle_t s_jobs;
static char s_base[200];

static void *ps_malloc(size_t n) { return heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT); }

static char *ps_strdup(const char *s)
{
    if (!s) return NULL;
    size_t n = strlen(s) + 1;
    char *d = ps_malloc(n);
    if (d) memcpy(d, s, n);
    return d;
}

// Where the path starts in "https://host:5006/wall/hallway" (its end when there is none).
static char *path_of(char *url)
{
    char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    return p + strcspn(p, "/");
}

// An address set by hand replaces computer and port only. Which wall it is (the path, /wall/<id>) always comes from
// verpixeld, or the panel could not change its wall. Any task: writes out alone.
static void base_to(char *out, size_t cap)
{
    char sent[sizeof(g_host.api)];
    host_lock();
    strlcpy(sent, g_host.api, sizeof(sent));
    host_unlock();
    if (g_set.vp_url[0]) {
        strlcpy(out, g_set.vp_url, cap);
        if (sent[0]) {
            *path_of(out) = 0;
            strlcat(out, path_of(sent), cap);
        }
    } else {
        strlcpy(out, sent, cap);
    }
    size_t n = strlen(out);
    while (n && out[n - 1] == '/') out[--n] = 0;
}

const char *api_base(void)
{
    base_to(s_base, sizeof(s_base));
    return s_base;
}

bool api_ready(void) { return api_base()[0] != 0; }

bool api_url(const char *path, char *url, size_t cap)
{
    if (!strncmp(path, "http://", 7) || !strncmp(path, "https://", 8)) {
        strlcpy(url, path, cap);
        return true;
    }
    char base[200];
    base_to(base, sizeof(base));
    if (!base[0]) return false;
    snprintf(url, cap, "%s%s", base, path);
    return true;
}

char *api_esc(const char *s, char *dst, size_t cap)
{
    static const char hex[] = "0123456789ABCDEF";
    size_t o = 0;
    for (; s && *s && o + 4 < cap; s++) {
        unsigned char c = *s;
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') dst[o++] = c;
        else {
            dst[o++] = '%';
            dst[o++] = hex[c >> 4];
            dst[o++] = hex[c & 15];
        }
    }
    dst[o] = 0;
    return dst;
}

static void origin_of(const char *url, char *o, size_t cap)
{
    const char *p = strstr(url, "://");
    p = p ? p + 3 : url;
    const char *e = p;
    while (*e && *e != '/' && *e != '?') e++;
    size_t n = (size_t)(e - url);
    if (n >= cap) n = cap - 1;
    memcpy(o, url, n);
    o[n] = 0;
}

api_conn_t *api_conn_new(void)
{
    api_conn_t *k = calloc(1, sizeof(*k));
    return k;
}

static void conn_drop(api_conn_t *k)
{
    if (k->c) esp_http_client_cleanup(k->c);
    k->c = NULL;
    k->origin[0] = 0;
}

static esp_http_client_method_t method_of(const char *m)
{
    if (!strcmp(m, "POST")) return HTTP_METHOD_POST;
    if (!strcmp(m, "DELETE")) return HTTP_METHOD_DELETE;
    if (!strcmp(m, "PUT")) return HTTP_METHOD_PUT;
    return HTTP_METHOD_GET;
}

// One request on the kept connection; false when the connection failed before an answer (retry on a new one).
static bool attempt(api_conn_t *k, const char *method, const char *body, int *status, char **out, size_t *len,
                    size_t max)
{
    esp_http_client_handle_t c = k->c;
    esp_http_client_set_method(c, method_of(method));
    esp_http_client_set_header(c, "X-Allow-HTTP", "1");
    int blen = body ? (int)strlen(body) : 0;
    if (body) esp_http_client_set_header(c, "Content-Type", "application/json");
    else esp_http_client_delete_header(c, "Content-Type");
    if (esp_http_client_open(c, blen) != ESP_OK) return false;
    if (blen && esp_http_client_write(c, body, blen) != blen) return false;
    int64_t cl = esp_http_client_fetch_headers(c);
    if (cl < 0) return false;
    *status = esp_http_client_get_status_code(c);
    if (*status >= 301 && *status <= 308 && *status != 304) return true;   // caller follows
    size_t cap = cl > 0 && cl < (int64_t)max ? (size_t)cl + 1 : 16384;
    char *buf = ps_malloc(cap);
    size_t got = 0;
    while (buf) {
        if (got + 1 >= cap) {
            if (cap >= max) break;
            size_t ncap = cap * 2 > max ? max : cap * 2;
            char *nb = heap_caps_realloc(buf, ncap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (!nb) break;
            buf = nb;
            cap = ncap;
        }
        int n = esp_http_client_read(c, buf + got, (int)(cap - 1 - got));
        if (n < 0) {   // broken in the middle: what came is useless for JSON; report it as no answer
            free(buf);
            buf = NULL;
            *status = -1;
            esp_http_client_close(c);
            return true;
        }
        if (n == 0) break;
        got += n;
    }
    if (buf) buf[got] = 0;
    if (!esp_http_client_is_complete_data_received(c)) esp_http_client_close(c);
    *out = buf;
    *len = got;
    return true;
}

int api_conn_fetch(api_conn_t *k, const char *method, const char *url, const char *body, char **out, size_t *len,
                   size_t max)
{
    *out = NULL;
    *len = 0;
    char org[100];
    origin_of(url, org, sizeof(org));
    if (k->c && strcmp(org, k->origin)) conn_drop(k);
    if (!k->c) {
        esp_http_client_config_t cfg = {
            .url = url,
            .timeout_ms = k->timeout_ms > 0 ? k->timeout_ms : 8000,
            .buffer_size = 4096,
            .buffer_size_tx = 2048,
            .keep_alive_enable = true,
            .skip_cert_common_name_check = true,
            .disable_auto_redirect = true,
            .user_agent = "verpixeld-audio-p4",
        };
        k->c = esp_http_client_init(&cfg);
        if (!k->c) return -1;
        strlcpy(k->origin, org, sizeof(k->origin));
    } else {
        esp_http_client_set_url(k->c, url);
    }
    int status = -1;
    char m[8];
    strlcpy(m, method, sizeof(m));
    for (int hop = 0; hop < 5; hop++) {
        bool ok = attempt(k, m, strcmp(m, "GET") ? body : NULL, &status, out, len, max);
        if (!ok && k->once) {
            esp_http_client_close(k->c);
            return -1;
        }
        if (!ok) {   // a kept connection the server closed meanwhile: once more on a new one
            esp_http_client_close(k->c);
            ok = attempt(k, m, strcmp(m, "GET") ? body : NULL, &status, out, len, max);
            if (!ok) {
                esp_http_client_close(k->c);
                return -1;
            }
        }
        if (status >= 301 && status <= 308 && status != 304) {
            esp_http_client_flush_response(k->c, NULL);
            if (esp_http_client_set_redirection(k->c) != ESP_OK) return status;
            if (status == 303 || ((status == 301 || status == 302) && strcmp(m, "POST") == 0)) strcpy(m, "GET");
            k->origin[0] = 0;   // the next request starts afresh
            continue;
        }
        return status;
    }
    return status;
}

static void worker(void *arg)
{
    api_conn_t *k = api_conn_new();
    job_t *j;
    for (;;) {
        if (!xQueueReceive(s_jobs, &j, portMAX_DELAY)) continue;
        char *out = NULL;
        size_t len = 0;
        int st = api_conn_fetch(k, j->method, j->url, j->body, &out, &len, MAX_BODY);
        if (st < 0 || st >= 400) ESP_LOGW(TAG, "%s %s: %d", j->method, j->url, st);
        if (j->cb) {
            int64_t t0 = esp_timer_get_time();
            lvgl_port_lock(0);
            int64_t t1 = esp_timer_get_time();
            j->cb(st, out, len, j->ctx);
            lvgl_port_unlock();
            int64_t t2 = esp_timer_get_time();
            if (t2 - t1 > 20000)
                ESP_LOGW(TAG, "slow callback: %d ms (lock wait %d ms, %u bytes) for %s %.100s", (int)((t2 - t1) / 1000),
                         (int)((t1 - t0) / 1000), (unsigned)len, j->method, j->url);
        }
        free(out);
        free(j->url);
        free(j->body);
        free(j);
    }
}

static void submit(const char *method, const char *path, const char *body, api_cb_t cb, void *ctx)
{
    char url[600];
    if (!s_jobs || !api_url(path, url, sizeof(url))) {
        if (cb) cb(-1, NULL, 0, ctx);   // caller holds the LVGL lock (UI event)
        return;
    }
    job_t *j = ps_malloc(sizeof(job_t));
    if (!j) return;
    strlcpy(j->method, method, sizeof(j->method));
    j->url = ps_strdup(url);
    j->body = ps_strdup(body);
    j->cb = cb;
    j->ctx = ctx;
    if (xQueueSend(s_jobs, &j, 0) != pdTRUE) {
        free(j->url);
        free(j->body);
        free(j);
        if (cb) cb(-1, NULL, 0, ctx);
    }
}

void api_get(const char *path, api_cb_t cb, void *ctx) { submit("GET", path, NULL, cb, ctx); }
void api_post(const char *path, const char *json, api_cb_t cb, void *ctx) { submit("POST", path, json ? json : "", cb, ctx); }
void api_delete(const char *path, api_cb_t cb, void *ctx) { submit("DELETE", path, NULL, cb, ctx); }
void api_put(const char *path, const char *json, api_cb_t cb, void *ctx) { submit("PUT", path, json ? json : "", cb, ctx); }

// ---- long requests ------------------------------------------------------------------------------

typedef struct {
    job_t j;
    int timeout_ms;
} long_job_t;

static void long_task(void *arg)
{
    long_job_t *l = arg;
    api_conn_t *k = api_conn_new();
    char *out = NULL;
    size_t len = 0;
    int st = -1;
    if (k) {
        k->timeout_ms = l->timeout_ms;
        k->once = true;
        st = api_conn_fetch(k, l->j.method, l->j.url, l->j.body, &out, &len, MAX_BODY);
        conn_drop(k);
        free(k);
    }
    if (st < 0 || st >= 400) ESP_LOGW(TAG, "%s %s: %d (long)", l->j.method, l->j.url, st);
    if (l->j.cb) {
        lvgl_port_lock(0);
        l->j.cb(st, out, len, l->j.ctx);
        lvgl_port_unlock();
    }
    free(out);
    free(l->j.url);
    free(l->j.body);
    free(l);
    vTaskDelete(NULL);
}

bool api_post_long(const char *path, const char *json, int timeout_ms, api_cb_t cb, void *ctx)
{
    char url[600];
    if (!api_url(path, url, sizeof(url))) return false;
    long_job_t *l = ps_malloc(sizeof(*l));
    if (!l) return false;
    memset(l, 0, sizeof(*l));
    strlcpy(l->j.method, "POST", sizeof(l->j.method));
    l->j.url = ps_strdup(url);
    l->j.body = ps_strdup(json ? json : "");
    l->j.cb = cb;
    l->j.ctx = ctx;
    l->timeout_ms = timeout_ms;
    if (xTaskCreatePinnedToCoreWithCaps(long_task, "apilong", 8192, l, 4, NULL, 0, MALLOC_CAP_SPIRAM) != pdPASS) {
        free(l->j.url);
        free(l->j.body);
        free(l);
        return false;
    }
    return true;
}

void api_init(void)
{
    cJSON_Hooks hooks = { .malloc_fn = ps_malloc, .free_fn = free };
    cJSON_InitHooks(&hooks);
    s_jobs = xQueueCreate(32, sizeof(job_t *));
    for (int i = 0; i < WORKERS; i++) {
        char name[8];
        snprintf(name, sizeof(name), "api%d", i);
        xTaskCreatePinnedToCoreWithCaps(worker, name, 8192, NULL, 5, NULL, 0, MALLOC_CAP_SPIRAM);
    }
}

// ---- JSON ---------------------------------------------------------------------------------------

cJSON *api_json(const char *body) { return body ? cJSON_Parse(body) : NULL; }

cJSON *jget(const cJSON *o, const char *key) { return o ? cJSON_GetObjectItemCaseSensitive(o, key) : NULL; }

const char *jstr(const cJSON *o, const char *key)
{
    const cJSON *v = jget(o, key);
    return cJSON_IsString(v) && v->valuestring ? v->valuestring : "";
}

double jnum(const cJSON *o, const char *key, double def)
{
    const cJSON *v = jget(o, key);
    return cJSON_IsNumber(v) ? v->valuedouble : def;
}

bool jbool(const cJSON *o, const char *key, bool def)
{
    const cJSON *v = jget(o, key);
    return cJSON_IsBool(v) ? cJSON_IsTrue(v) : def;
}

const char *jfail(const cJSON *o)
{
    const cJSON *s = jget(o, "success");
    if (!cJSON_IsFalse(s)) return NULL;
    const char *m = jstr(o, "message");
    if (!m[0]) m = jstr(o, "error");   // verpixeld's ApiResponse and several endpoints say it there
    return m[0] ? m : "failed";
}
