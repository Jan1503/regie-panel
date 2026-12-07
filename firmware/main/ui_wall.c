// WALL: the wall live, wall on/off, visualizer, night mode and brightness on the left; the saved layouts as
// cards (tap loads, hold makes it the default) and the extensions that run (restart, stop) on the right.
// Layouts, night mode and extensions come from verpixeld's API; without it the layout names PixTone sends.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "host.h"
#include "wallpic.h"
#include "status.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#define LEFT_W  580
#define LIVE_H  340
#define CARD_W  252
#define CARD_H  96

static lv_obj_t *s_live_tag;
static lv_obj_t *s_live, *s_live_img, *s_live_hint, *s_power, *s_vis, *s_night, *s_bright, *s_bright_lbl;
static lv_obj_t *s_layouts, *s_running;
static wallpic_t s_pic;
static cJSON *s_saved, *s_night_cfg, *s_content;
static uint8_t s_list_gen = 0xFF;
static int s_list_active = -2;
static bool s_dragging;
static uint32_t s_last_load;

// ---- layouts ------------------------------------------------------------------------------------

static void load(void);

static void active_name(char *out, size_t cap)
{
    out[0] = 0;
    char (*all)[HOST_NAME_BYTES] = heap_caps_malloc(HOST_LIST_MAX * HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!all) return;
    int active = -1;
    int n = host_list_copy(LIST_LAYOUTS, all, HOST_LIST_MAX, &active, NULL, NULL);
    if (active >= 0 && active < n) strlcpy(out, all[active], cap);
    free(all);
}

static void done_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st < 200 || st >= 300 || fail) ui_toast_err("%s", fail ? fail : "verpixeld said no");
    else if (ctx) ui_toast("%s", (const char *)ctx);
    free(ctx);   // the message is the request's own (two quick taps must not share one buffer)
    cJSON_Delete(o);
    load();
}

static void layout_cb(lv_event_t *e)
{
    cJSON *l = cJSON_GetArrayItem(s_saved, (int)(intptr_t)lv_event_get_user_data(e));
    if (!l) return;
    char esc[200], path[260];
    snprintf(path, sizeof(path), "/api/layout/load/%s", api_esc(jstr(l, "name"), esc, sizeof(esc)));
    char msg[140];
    snprintf(msg, sizeof(msg), "%s loaded", jstr(l, "name"));
    api_post(path, NULL, done_cb, strdup(msg));
}

static void layout_hold_cb(lv_event_t *e)
{
    cJSON *l = cJSON_GetArrayItem(s_saved, (int)(intptr_t)lv_event_get_user_data(e));
    if (!l) return;
    bool def = jbool(l, "isDefault", false);
    char esc[200], path[300];
    snprintf(path, sizeof(path), "/api/layout/saved/%s/%s", api_esc(jstr(l, "name"), esc, sizeof(esc)),
             def ? "clear-default" : "set-default");
    char msg[160];
    snprintf(msg, sizeof(msg), def ? "%s is no longer the default" : "%s is the default now", jstr(l, "name"));
    api_post(path, NULL, done_cb, strdup(msg));
}

static void list_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    ui_key_gen(KEY_SELECT, (LIST_LAYOUTS << 12) | i, g_host.lists[LIST_LAYOUTS - 1].gen);
}

static lv_obj_t *layout_card(lv_obj_t *p, const char *name, const char *meta, bool def, bool on, int i)
{
    lv_obj_t *b = ui_row_btn(p, NULL, name, NULL, NULL, NULL);
    lv_obj_set_size(b, CARD_W, CARD_H);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    lv_obj_set_style_pad_row(b, 4, 0);
    lv_obj_t *t = lv_obj_get_child_by_name(b, "title");
    lv_obj_set_style_text_font(t, F_BODYB, 0);
    lv_obj_set_width(t, LV_PCT(100));
    lv_obj_set_flex_grow(t, 0);
    lv_obj_t *m = ui_label(b, F_SMALL, def ? C_ACCENT : C_MUTED, meta);
    lv_obj_set_width(m, LV_PCT(100));
    lv_label_set_long_mode(m, LV_LABEL_LONG_MODE_DOTS);
    ui_on(b, on);
    if (i >= 0) {
        lv_obj_add_event_cb(b, layout_cb, LV_EVENT_SHORT_CLICKED, (void *)(intptr_t)i);
        lv_obj_add_event_cb(b, layout_hold_cb, LV_EVENT_LONG_PRESSED, (void *)(intptr_t)i);
    }
    return b;
}

static void render_layouts(void)
{
    lv_obj_clean(s_layouts);
    char act[HOST_NAME_BYTES];
    active_name(act, sizeof(act));
    if (!s_saved) {   // no API: PixTone's names
        char (*all)[HOST_NAME_BYTES] = heap_caps_malloc(HOST_LIST_MAX * HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
        if (!all) return;
        int active = -1;
        int n = host_list_copy(LIST_LAYOUTS, all, HOST_LIST_MAX, &active, NULL, NULL);
        if (!n) ui_empty(s_layouts, host_online() ? "No saved layouts." : "Waiting for verpixeld\xE2\x80\xA6");
        for (int i = 0; i < n; i++) {
            lv_obj_t *b = layout_card(s_layouts, all[i], i == active ? "on the wall" : "layout", false, i == active, -1);
            lv_obj_add_event_cb(b, list_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
        free(all);
        return;
    }
    int i = 0;
    cJSON *l;
    cJSON_ArrayForEach(l, s_saved) {
        const char *name = jstr(l, "name");
        int canv = (int)jnum(l, "canvasCount", 0), filt = (int)jnum(l, "filterCount", 0);
        bool def = jbool(l, "isDefault", false);
        char meta[80];
        int o = snprintf(meta, sizeof(meta), "%s%d canvas%s", def ? "DEFAULT \xC2\xB7 " : "", canv, canv == 1 ? "" : "es");
        if (filt) snprintf(meta + o, sizeof(meta) - o, " \xC2\xB7 %d filters", filt);
        layout_card(s_layouts, name, meta, def, act[0] && !strcmp(name, act), i);
        i++;
    }
    if (!i) ui_empty(s_layouts, "No saved layouts.");
}

// ---- running extensions -------------------------------------------------------------------------

static void run_cb(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    bool stop = v >= 1000;
    cJSON *c = cJSON_GetArrayItem(s_content, stop ? v - 1000 : v);
    if (!c) return;
    const char *what = jstr(c, "extensionName");
    if (!what[0]) what = jstr(c, "canvasName");
    char esc[160], path[220];
    snprintf(path, sizeof(path), "/api/layout/%s/%s", stop ? "stop" : "restart",
             api_esc(jstr(c, "canvasName"), esc, sizeof(esc)));
    char msg[160];
    snprintf(msg, sizeof(msg), stop ? "%s stopped" : "%s restarted", what);
    api_post(path, NULL, done_cb, strdup(msg));
}

static void render_running(void)
{
    lv_obj_clean(s_running);
    if (!s_content) {
        ui_empty(s_running, api_ready() ? "" : "Needs verpixeld's address.");
        return;
    }
    int i = 0;
    cJSON *c;
    cJSON_ArrayForEach(c, s_content) {
        const char *name = jstr(c, "extensionName");
        if (!name[0]) name = jstr(c, "contentType");
        lv_obj_t *r = ui_row_btn(s_running, LV_SYMBOL_PLAY, name, jstr(c, "canvasName"), NULL, NULL);
        lv_obj_set_style_pad_ver(r, 8, 0);
        lv_obj_t *re = ui_icon_btn(r, LV_SYMBOL_REFRESH, 44, run_cb, (void *)(intptr_t)i);
        (void)re;
        lv_obj_t *st = ui_icon_btn(r, LV_SYMBOL_STOP, 44, run_cb, (void *)(intptr_t)(1000 + i));
        lv_obj_set_style_text_color(st, lv_color_hex(C_BAD), 0);
        i++;
    }
    if (!i) ui_empty(s_running, "Nothing runs.");
}

// ---- night mode ---------------------------------------------------------------------------------

static void render_night(void)
{
    lv_obj_set_hidden(s_night, !s_night_cfg);
    if (!s_night_cfg) return;
    bool on = jbool(s_night_cfg, "enabled", false);
    char t[64];
    if (on) snprintf(t, sizeof(t), LV_SYMBOL_EYE_CLOSE " Night %s\xE2\x80\x93%s", jstr(s_night_cfg, "startTime"),
                     jstr(s_night_cfg, "endTime"));
    else snprintf(t, sizeof(t), LV_SYMBOL_EYE_CLOSE " Night mode off");
    ui_text(s_night, t);
    ui_on(s_night, on);
}

static void night_cb(lv_event_t *e)
{
    if (!s_night_cfg) return;
    cJSON *c = cJSON_Duplicate(s_night_cfg, true);
    cJSON_ReplaceItemInObject(c, "enabled", cJSON_CreateBool(!jbool(s_night_cfg, "enabled", false)));
    char *body = cJSON_PrintUnformatted(c);
    cJSON_Delete(c);
    api_post("/api/nightmode/config", body, done_cb, NULL);
    free(body);
}

// ---- loading ------------------------------------------------------------------------------------

static void saved_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON_Delete(s_saved);
    s_saved = NULL;
    if (st == 200 && o) s_saved = cJSON_DetachItemFromObject(o, "data");
    if (s_saved && !cJSON_IsArray(s_saved)) { cJSON_Delete(s_saved); s_saved = NULL; }
    cJSON_Delete(o);
    render_layouts();
}

static void night_get_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON_Delete(s_night_cfg);
    s_night_cfg = st == 200 && o ? cJSON_DetachItemFromObject(o, "data") : NULL;
    if (s_night_cfg && !cJSON_IsObject(s_night_cfg)) { cJSON_Delete(s_night_cfg); s_night_cfg = NULL; }
    cJSON_Delete(o);
    render_night();
}

static void content_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON_Delete(s_content);
    s_content = NULL;
    if (st == 200 && o) s_content = cJSON_DetachItemFromObject(jget(o, "data"), "contents");
    if (s_content && !cJSON_IsArray(s_content)) { cJSON_Delete(s_content); s_content = NULL; }
    cJSON_Delete(o);
    render_running();
}

static void load(void)
{
    s_last_load = lv_tick_get();
    if (!api_ready()) {
        cJSON_Delete(s_saved);
        s_saved = NULL;
        render_layouts();
        render_running();
        lv_obj_set_hidden(s_night, true);
        return;
    }
    api_get("/api/layout/saved", saved_cb, NULL);
    api_get("/api/nightmode/config", night_get_cb, NULL);
    api_get("/api/layout/content", content_cb, NULL);
}

// ---- controls -----------------------------------------------------------------------------------

static void key_cb(lv_event_t *e) { ui_key((int)(intptr_t)lv_event_get_user_data(e), 0); }

static void bright_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    int v = lv_slider_get_value(s_bright);
    if (c == LV_EVENT_PRESSED) s_dragging = true;
    else if (c == LV_EVENT_VALUE_CHANGED) lv_label_set_text_fmt(s_bright_lbl, "%d %%", v);
    else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        s_dragging = false;
        ui_key(KEY_BRIGHTNESS, v);
    }
}

static void update_controls(void)
{
    host_lock();
    int flags = g_host.flags, br = g_host.wall_bright;
    host_unlock();
    ui_on(s_power, flags & HF_WALL_ON);
    ui_text(s_power, (flags & HF_WALL_ON) ? LV_SYMBOL_POWER " Wall on" : LV_SYMBOL_POWER " Wall off");
    ui_on(s_vis, flags & HF_VISUALIZER);
    if (!s_dragging) {
        lv_slider_set_value(s_bright, br, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_bright_lbl, "%d %%", br);
    }
}


// The live picture at the wall's frame rate: written straight into the frame buffer, LVGL only redraws the
// LIVE tag and the card's round corners on top of it.
static void live_cb(lv_timer_t *t)
{
    if (!lv_obj_is_visible(s_live)) return;
    int r = wallpic_live(&s_pic, s_live_img, LEFT_W, LIVE_H);
    static int fr, direct;
    static uint32_t t0;
    fr += r != 0;
    direct += r == 2;
    if (lv_tick_elaps(t0) > 10000) {
        if (t0 && fr) ESP_LOGI("wall", "live %d.%d fps (%d direct)", fr / 10, fr % 10, direct);
        t0 = lv_tick_get();
        fr = direct = 0;
    }
    if (r != 2) return;
    lv_obj_invalidate(s_live_tag);
    lv_area_t c;
    lv_obj_get_coords(s_live, &c);
    int32_t rad = lv_obj_get_style_radius(s_live, 0) + 2;
    lv_area_t k[4] = {
        { c.x1, c.y1, c.x1 + rad, c.y1 + rad }, { c.x2 - rad, c.y1, c.x2, c.y1 + rad },
        { c.x1, c.y2 - rad, c.x1 + rad, c.y2 }, { c.x2 - rad, c.y2 - rad, c.x2, c.y2 },
    };
    for (int i = 0; i < 4; i++) lv_obj_invalidate_area(s_live, &k[i]);
}

static void build(lv_obj_t *root)
{
    const int x = PAD + 4;
    s_live = ui_card(root);
    lv_obj_set_size(s_live, LEFT_W, LIVE_H);
    lv_obj_set_pos(s_live, x, 0);
    lv_obj_set_style_pad_all(s_live, 0, 0);
    lv_obj_set_style_bg_color(s_live, lv_color_hex(0x000000), 0);
    s_live_img = lv_image_create(s_live);
    lv_obj_set_style_radius(s_live_img, lv_obj_get_style_radius(s_live, 0), 0);   // round corners without a layer
    lv_obj_center(s_live_img);
    s_live_hint = ui_label(s_live, F_BODY, C_MUTED, "Waiting for the wall picture\xE2\x80\xA6");
    lv_obj_center(s_live_hint);
    lv_obj_t *tag = ui_label(s_live, F_SMALL, C_TEXT, "LIVE");
    lv_obj_set_style_bg_color(tag, lv_color_hex(C_BAD), 0);
    lv_obj_set_style_bg_opa(tag, LV_OPA_80, 0);
    lv_obj_set_style_radius(tag, 6, 0);
    lv_obj_set_style_pad_hor(tag, 8, 0);
    lv_obj_set_style_pad_ver(tag, 2, 0);
    lv_obj_set_pos(tag, 12, 12);
    s_live_tag = tag;
    lv_timer_create(live_cb, 15, NULL);

    lv_obj_t *chips = ui_flex(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_pos(chips, x, LIVE_H + 18);
    s_power = ui_chip(chips, LV_SYMBOL_POWER " Wall", key_cb, (void *)KEY_WALLPOWER);
    s_vis = ui_chip(chips, LV_SYMBOL_AUDIO " Visualizer", key_cb, (void *)KEY_VISUALIZER);
    s_night = ui_chip(chips, LV_SYMBOL_EYE_CLOSE " Night mode", night_cb, NULL);
    lv_obj_set_hidden(s_night, true);

    lv_obj_t *br = ui_card(root);
    lv_obj_set_size(br, LEFT_W, 84);
    lv_obj_set_pos(br, x, LIVE_H + 80);
    lv_obj_t *bl = ui_label(br, F_SMALL, C_ACCENT, "BRIGHTNESS");
    lv_obj_align(bl, LV_ALIGN_LEFT_MID, 4, 0);
    s_bright = ui_slider(br, LEFT_W - 260, 0, 100, bright_cb, NULL);
    lv_obj_align(s_bright, LV_ALIGN_LEFT_MID, 140, 0);
    s_bright_lbl = ui_label(br, F_BODYB, C_TEXT, "-- %");
    lv_obj_align(s_bright_lbl, LV_ALIGN_RIGHT_MID, -4, 0);

    lv_obj_t *hint = ui_label(root, F_SMALL, C_MUTED, "Tap a layout to load it, hold it to make it the default.");
    lv_obj_set_pos(hint, x, LIVE_H + 180);
    lv_obj_set_width(hint, LEFT_W);
    lv_label_set_long_mode(hint, LV_LABEL_LONG_MODE_WRAP);

    const int rx = x + LEFT_W + 28, rw = PAGE_W - rx - PAD;
    lv_obj_t *s1 = ui_section(root, "LAYOUTS");
    lv_obj_set_pos(s1, rx, -8);
    s_layouts = ui_scroll(root, LV_FLEX_FLOW_ROW_WRAP, 12);
    lv_obj_set_size(s_layouts, rw, 330);
    lv_obj_set_pos(s_layouts, rx, 28);
    lv_obj_t *s2 = ui_section(root, "RUNNING ON THE WALL");
    lv_obj_set_pos(s2, rx, 362);
    s_running = ui_scroll(root, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_size(s_running, rw, PAGE_H - 400);
    lv_obj_set_pos(s_running, rx, 398);
}

static void show(void)
{
    update_controls();
    load();
}

static void tick(void)
{
    status_note_wall();
    if (wallpic_fresh(&s_pic, 1000)) {
        lv_obj_set_hidden(s_live_hint, true);
        lv_obj_set_hidden(s_live_img, false);
    } else if (!wallpic_fresh(&s_pic, 5000)) {
        // no pictures any more (wall preview off, verpixeld gone): not the last one forever
        lv_obj_set_hidden(s_live_hint, false);
        lv_obj_set_hidden(s_live_img, true);
    }
    update_controls();
    if (lv_tick_elaps(s_last_load) > 15000) {   // extensions come and go
        s_last_load = lv_tick_get();
        if (api_ready()) api_get("/api/layout/content", content_cb, NULL);
    }
}

static void host_changed(void)
{
    host_lock();
    uint8_t gen = g_host.lists[LIST_LAYOUTS - 1].gen;
    int act = g_host.lists[LIST_LAYOUTS - 1].active;
    host_unlock();
    if (gen == s_list_gen && act == s_list_active) return;
    s_list_gen = gen;
    s_list_active = act;
    if (ui_page() == P_WALL) render_layouts();
}

const page_def_t PAGE_WALL = {
    .name = "Wall", .ic = IC_WALL, .build = build, .show = show, .tick = tick, .host = host_changed,
};
