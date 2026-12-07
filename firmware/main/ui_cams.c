// CAMS: the cameras from go2rtc (Frigate's restreamer). Tiles show a still that renews one camera after the
// other (the "_sub" stream where there is one); a tap opens the camera over the whole screen as an MJPEG
// stream (camstream), decoded by the hardware and written straight into the frame buffer. "HD" switches to
// the main stream.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "settings.h"
#include "camstream.h"
#include "wallpic.h"
#include "esp_log.h"
#include "esp_timer.h"

#define MAX_CAMS 24
#define TILE_W   364
#define PIC_H    205

typedef struct { char name[64]; char still[72]; } cam_t;

static lv_obj_t *s_head, *s_grid, *s_tiles[MAX_CAMS];
static lv_obj_t *s_live, *s_live_img, *s_live_name, *s_live_hd, *s_live_wait;
static lv_obj_t *s_live_bar, *s_live_hint;
static lv_timer_t *s_live_timer;
static wallpic_t s_lpic;
static uint32_t s_jser;
static cam_t s_cams[MAX_CAMS];
static int s_n, s_next, s_open = -1;
static bool s_hd, s_loaded;
static char s_base[120];
static uint32_t s_tick;

static void cam_base(char *out, size_t cap)
{
    if (g_set.cam_url[0]) {
        strlcpy(out, g_set.cam_url, cap);
    } else {
        const char *b = api_base();   // "https://192.168.1.10:5006" -> "http://192.168.1.10:1984"
        const char *h = strstr(b, "://");
        if (!b[0] || !h) { out[0] = 0; return; }
        h += 3;
        size_t n = strcspn(h, ":/");
        snprintf(out, cap, "http://%.*s:1984", (int)n, h);
    }
    size_t n = strlen(out);
    while (n && out[n - 1] == '/') out[--n] = 0;
}

static void frame_url(const char *stream, char *out, size_t cap)
{
    char esc[160];
    snprintf(out, cap, "%s/api/frame.jpeg?src=%s", s_base, api_esc(stream, esc, sizeof(esc)));
}

static void pretty(const char *in, char *out, size_t cap)
{
    strlcpy(out, in, cap);
    for (char *p = out; *p; p++) if (*p == '_') *p = ' ';
}

// ---- live ---------------------------------------------------------------------------------------

static void live_start(void)
{
    // verpixeld turns go2rtc's H.264 into MJPEG (go2rtc's own stream.mjpeg stays empty for H.264 cameras)
    char path[220], url[320], esc[160];
    const char *src = s_hd ? s_cams[s_open].name : s_cams[s_open].still;
    snprintf(path, sizeof(path), "/api/cams/mjpeg?src=%s&w=1280&fps=%d&q=%d", api_esc(src, esc, sizeof(esc)), s_hd ? 12 : 20, s_hd ? 10 : 8);
    if (!api_url(path, url, sizeof(url))) return;
    lv_image_set_src(s_live_img, NULL);
    lv_label_set_text(s_live_wait, "Connecting\xE2\x80\xA6");
    lv_obj_set_hidden(s_live_wait, false);
    camstream_start(url, UI_W, UI_H);
}

static int s_calls;
static int64_t s_show_us;

static void live_frame(void)
{
    if (s_open < 0) return;
    s_calls++;
    const jpg_img_t *pic = camstream_take(&s_jser);
    if (!pic) {
        if (camstream_stalled_ms() > 8000) {
            lv_label_set_text(s_live_wait, "No picture from go2rtc\xE2\x80\xA6");
            lv_obj_set_hidden(s_live_wait, false);
        }
        return;
    }
    int64_t a = esp_timer_get_time();
    int r = wallpic_show(&s_lpic, s_live_img, pic);
    s_show_us += esp_timer_get_time() - a;
    static int fr, direct;
    static uint32_t t0;
    fr++;
    direct += r == 2;
    if (lv_tick_elaps(t0) > 10000) {
        if (t0) ESP_LOGI("cams", "live %d.%d fps (%d direct), %dx%d, %d ms each, timer %d/s", fr / 10, fr % 10, direct,
                         pic->w, pic->h, fr ? (int)(s_show_us / fr / 1000) : 0, s_calls / 10);
        s_show_us = 0;
        s_calls = 0;
        t0 = lv_tick_get();
        fr = direct = 0;
    }
    if (r && !lv_obj_is_hidden(s_live_wait)) lv_obj_set_hidden(s_live_wait, true);
    if (r == 2) {   // written past LVGL: what lies on top of the picture is drawn again
        lv_obj_invalidate(s_live_bar);
        lv_obj_invalidate(s_live_hint);
    }
}

static void live_timer_cb(lv_timer_t *t) { live_frame(); }

static void live_close(void)
{
    s_open = -1;
    if (s_live_timer) lv_timer_pause(s_live_timer);
    lv_image_set_src(s_live_img, NULL);   // before the stream frees the picture it shows
    camstream_stop();
    lv_obj_set_hidden(s_live, true);
    ui_saver_hold(false);
}

static void close_cb(lv_event_t *e) { live_close(); }

static void hd_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    s_hd = !s_hd;
    ui_on(s_live_hd, s_hd);
    live_start();
}

static void live_open(int i)
{
    s_open = i;
    s_hd = false;
    char name[80];
    pretty(s_cams[i].name, name, sizeof(name));
    lv_label_set_text(s_live_name, name);
    ui_on(s_live_hd, false);
    lv_obj_set_hidden(s_live_hd, !strcmp(s_cams[i].name, s_cams[i].still));
    lv_obj_set_hidden(s_live_wait, false);
    lv_obj_set_hidden(s_live, false);
    lv_obj_move_foreground(s_live);
    ui_saver_hold(true);
    live_start();
    lv_timer_resume(s_live_timer);
}

static void tile_cb(lv_event_t *e) { live_open((int)(intptr_t)lv_event_get_user_data(e)); }

static void build_live(void)
{
    s_live = ui_box(lv_layer_top());
    lv_obj_set_size(s_live, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_live, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_live, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_live, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_live, close_cb, LV_EVENT_CLICKED, NULL);
    s_live_img = lv_image_create(s_live);
    lv_obj_center(s_live_img);
    s_live_wait = ui_label(s_live, F_BODY, C_MUTED, "Connecting\xE2\x80\xA6");
    lv_obj_center(s_live_wait);
    lv_obj_t *bar = ui_flex(s_live, LV_FLEX_FLOW_ROW, 12);
    s_live_bar = bar;
    lv_obj_align(bar, LV_ALIGN_TOP_RIGHT, -20, 20);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_live_name = ui_label(bar, F_TITLE, C_TEXT, "");
    lv_obj_set_style_bg_color(s_live_name, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_live_name, LV_OPA_50, 0);
    lv_obj_set_style_pad_hor(s_live_name, 14, 0);
    lv_obj_set_style_pad_ver(s_live_name, 6, 0);
    lv_obj_set_style_radius(s_live_name, 10, 0);
    s_live_hd = ui_chip(bar, "HD", hd_cb, NULL);
    ui_icon_btn(bar, LV_SYMBOL_CLOSE, 56, close_cb, NULL);
    lv_obj_t *hint = ui_label(s_live, F_SMALL, C_MUTED, "Tap anywhere to close");
    lv_obj_align(hint, LV_ALIGN_BOTTOM_MID, 0, -16);
    s_live_hint = hint;
    lv_obj_set_hidden(s_live, true);
    s_live_timer = lv_timer_create(live_timer_cb, 15, NULL);
    lv_timer_pause(s_live_timer);
}

// ---- list ---------------------------------------------------------------------------------------

static int cmp_cam(const void *a, const void *b) { return strcasecmp(((const cam_t *)a)->name, ((const cam_t *)b)->name); }

static void streams_cb(int st, char *body, size_t len, void *ctx)
{
    lv_obj_clean(s_grid);
    memset(s_tiles, 0, sizeof(s_tiles));
    s_n = 0;
    cJSON *o = api_json(body);
    if (st != 200 || !cJSON_IsObject(o)) {
        cJSON_Delete(o);
        char t[200];
        snprintf(t, sizeof(t), "go2rtc does not answer at %s (MORE \xE2\x80\xBA Servers).", s_base);
        ui_empty(s_grid, t);
        lv_label_set_text(s_head, "Cameras");
        return;
    }
    cJSON *it;
    cJSON_ArrayForEach(it, o) {   // one tile per main stream; "<name>_sub" for the still when there is one
        const char *k = it->string;
        size_t n = strlen(k);
        if (n > 4 && !strcmp(k + n - 4, "_sub")) continue;
        if (s_n == MAX_CAMS) break;
        cam_t *c = &s_cams[s_n++];
        strlcpy(c->name, k, sizeof(c->name));
        char sub[80];
        snprintf(sub, sizeof(sub), "%s_sub", k);
        strlcpy(c->still, cJSON_HasObjectItem(o, sub) ? sub : k, sizeof(c->still));
    }
    cJSON_Delete(o);
    qsort(s_cams, s_n, sizeof(cam_t), cmp_cam);
    s_loaded = true;
    lv_label_set_text_fmt(s_head, "%d camera%s", s_n, s_n == 1 ? "" : "s");
    if (!s_n) ui_empty(s_grid, "go2rtc has no streams.");
    for (int i = 0; i < s_n; i++) {
        char url[260], name[80];
        frame_url(s_cams[i].still, url, sizeof(url));
        pretty(s_cams[i].name, name, sizeof(name));
        s_tiles[i] = ui_tile(s_grid, TILE_W, PIC_H, name, NULL, url, IMG_DIRECT | IMG_COVER, icon(IC_CAMERA, 64), NULL,
                             tile_cb, (void *)(intptr_t)i);
    }
    s_next = 0;
}

static void load(void)
{
    cam_base(s_base, sizeof(s_base));
    lv_obj_clean(s_grid);
    memset(s_tiles, 0, sizeof(s_tiles));
    s_n = 0;
    if (!s_base[0]) {
        ui_empty(s_grid, "No camera address yet: set it in MORE \xE2\x80\xBA Servers, or wait for verpixeld.");
        return;
    }
    ui_empty(s_grid, "Loading\xE2\x80\xA6");
    char url[200];
    snprintf(url, sizeof(url), "%s/api/streams", s_base);
    api_get(url, streams_cb, NULL);
}

static void refresh_cb(lv_event_t *e) { load(); }

static void build(lv_obj_t *root)
{
    s_head = ui_label(root, F_TITLE, C_TEXT, "Cameras");
    lv_obj_set_pos(s_head, PAD + 4, 4);
    lv_obj_t *r = ui_icon_btn(root, LV_SYMBOL_REFRESH, 48, refresh_cb, NULL);
    lv_obj_align(r, LV_ALIGN_TOP_RIGHT, -PAD, 0);
    s_grid = ui_grid(root, PAGE_W - 2 * PAD, PAGE_H - 64);
    lv_obj_set_pos(s_grid, PAD + 4, 64);
    build_live();
}

static void show(void)
{
    char base[120];
    cam_base(base, sizeof(base));
    if (!s_loaded || strcmp(base, s_base)) load();
}

static void hide(void) { if (s_open >= 0) live_close(); }

static void tick(void)
{
    // a fresh still about every 0.75 s, one camera after the other
    if (s_open >= 0 || !s_n || ++s_tick % 3) return;
    for (int k = 0; k < s_n; k++) {
        int i = s_next++ % s_n;
        if (!s_tiles[i]) continue;
        lv_obj_t *img = ui_pic_img(lv_obj_get_child(s_tiles[i], 0));
        if (!img || img_busy(img)) continue;
        char url[260];
        frame_url(s_cams[i].still, url, sizeof(url));
        img_set(img, url, TILE_W, PIC_H, IMG_DIRECT | IMG_COVER | IMG_FRESH);
        break;
    }
}

const page_def_t PAGE_CAMS = {
    .name = "Cams", .ic = IC_CAMERA, .build = build, .show = show, .hide = hide, .tick = tick,
};
