#pragma once
// verpixeld's web API (and any other http(s) address) from the panel: two worker tasks with kept-alive
// connections, HTTPS without certificate checks (verpixeld's certificate is self-signed), the X-Allow-HTTP
// header, redirects followed. JSON through cJSON with its memory in PSRAM.
#include <stdbool.h>
#include <stddef.h>
#include "cJSON.h"

// status: HTTP status, or -1 when no answer came. body: NUL-terminated (may be NULL), freed after the call.
// Runs in a worker task with the LVGL lock held.
typedef void (*api_cb_t)(int status, char *body, size_t len, void *ctx);

void api_init(void);
// The address of the wall this panel controls ("https://192.168.1.10:5006", with several walls also
// "https://192.168.1.10:5006/wall/hallway"), "" while unknown. LVGL lock held; other tasks use api_url.
const char *api_base(void);
bool api_ready(void);

// path: "/api/..." on verpixeld, or a full http(s) URL. cb may be NULL.
void api_get(const char *path, api_cb_t cb, void *ctx);
void api_post(const char *path, const char *json, api_cb_t cb, void *ctx);
void api_delete(const char *path, api_cb_t cb, void *ctx);
void api_put(const char *path, const char *json, api_cb_t cb, void *ctx);
// A slow POST (an AI picture takes up to a minute) on its own connection and task, never sent twice; cb as above.
// false when it could not start (cb not called).
bool api_post_long(const char *path, const char *json, int timeout_ms, api_cb_t cb, void *ctx);

// Blocking fetch for other tasks (no LVGL lock). *out: PSRAM, NUL-terminated, free() it. Returns the status
// or -1. max: largest body taken.
typedef struct api_conn api_conn_t;
api_conn_t *api_conn_new(void);
int api_conn_fetch(api_conn_t *k, const char *method, const char *url, const char *body, char **out, size_t *len,
                   size_t max);
// The full URL of a path on verpixeld (path unchanged when it is a URL already). false while unknown.
bool api_url(const char *path, char *url, size_t cap);

// URL-encodes s into dst (query value). Returns dst.
char *api_esc(const char *s, char *dst, size_t cap);

// cJSON helpers that never return NULL for strings.
cJSON *api_json(const char *body);              // NULL on bad JSON
const char *jstr(const cJSON *o, const char *key);   // "" when missing
double jnum(const cJSON *o, const char *key, double def);
bool jbool(const cJSON *o, const char *key, bool def);
cJSON *jget(const cJSON *o, const char *key);   // case-sensitive, NULL when missing
// "success": false and a "message"? Returns the message, else NULL.
const char *jfail(const cJSON *o);
