// WALL: the wall live, wall on/off, visualizer, night mode and brightness on the left. On the right four tabs:
//   Layouts    the saved layouts as cards (tap loads, hold makes it the default), the extensions that run
//   Rotation   verpixeld's layout playlist: start/stop, back/next, how often, which layouts take part
//   Schedules  the layout schedules: which one is active, the next change, tap one to make it active
//   Effects    the filters over the whole wall and the visualizer's style and colours
// Everything comes from verpixeld's API; without it only the layout names PixTone sends.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "ui_canvas.h"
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
enum { T_LAYOUTS, T_ROTATION, T_SCHEDULES, T_EFFECTS, T_COUNT };
static lv_obj_t *s_tab_btn[T_COUNT], *s_tab[T_COUNT];
static int s_tab_on = T_LAYOUTS;
static lv_obj_t *s_rot_state, *s_rot_sub, *s_rot_go, *s_rot_every, *s_rot_list;
static lv_obj_t *s_sch_next, *s_sch_list;
static lv_obj_t *s_fx_filters, *s_fx_modes, *s_fx_colors, *s_fx_vis_box;
static cJSON *s_playlist, *s_schedules, *s_filters_avail, *s_filters_on, *s_vis_status;
static char s_sch_active[64];
static wallpic_t s_pic;
static cJSON *s_saved, *s_night_cfg, *s_content, *s_stack;   // s_stack: the canvases (host overlays left out)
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
    ui_dots(m);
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

// The content running on a canvas (an entry of /api/layout/content), NULL when it is empty.
static cJSON *content_of(const char *canvas)
{
    cJSON *c;
    cJSON_ArrayForEach(c, s_content) if (!strcmp(jstr(c, "canvasName"), canvas)) return c;
    return NULL;
}

static void run_cb(lv_event_t *e)
{
    int v = (int)(intptr_t)lv_event_get_user_data(e);
    bool stop = v >= 1000;
    cJSON *cv = cJSON_GetArrayItem(s_stack, stop ? v - 1000 : v);
    if (!cv) return;
    const char *canvas = jstr(cv, "name");
    const char *what = jstr(content_of(canvas), "extensionName");
    if (!what[0]) what = canvas;
    char esc[160], path[220];
    snprintf(path, sizeof(path), "/api/layout/%s/%s", stop ? "stop" : "restart", api_esc(canvas, esc, sizeof(esc)));
    char msg[160];
    snprintf(msg, sizeof(msg), stop ? "%s stopped" : "%s restarted", what);
    api_post(path, NULL, done_cb, strdup(msg));
}

static void load(void);

static void canvas_row_cb(lv_event_t *e)
{
    cJSON *cv = cJSON_GetArrayItem(s_stack, (int)(intptr_t)lv_event_get_user_data(e));
    if (cv) canvas_pick_content(jstr(cv, "name"), load);
}

static void edit_canvases_cb(lv_event_t *e) { canvas_editor_open(load); }

static void render_running(void)
{
    lv_obj_clean(s_running);
    if (!s_stack) {
        ui_empty(s_running, api_ready() ? "" : "Needs verpixeld's address.");
        return;
    }
    int i = 0, n = 0;
    cJSON *cv;
    cJSON_ArrayForEach(cv, s_stack) {
        const char *canvas = jstr(cv, "name");
        cJSON *c = content_of(canvas);
        const char *type = jstr(c, "contentType");
        bool empty = !c || !type[0] || !strcmp(type, "None");
        const char *name = jstr(c, "extensionName");
        if (!name[0]) name = empty ? "Empty \xC2\xB7 tap to choose" : type;
        char meta[96];
        snprintf(meta, sizeof(meta), "%s%s", canvas, jbool(cv, "isVisible", true) ? "" : " \xC2\xB7 hidden");
        lv_obj_t *r = ui_row_btn(s_running, empty ? LV_SYMBOL_PLUS : LV_SYMBOL_PLAY, name, meta, canvas_row_cb,
                                 (void *)(intptr_t)i);
        lv_obj_set_style_pad_ver(r, 8, 0);
        if (!empty) {
            ui_icon_btn(r, LV_SYMBOL_REFRESH, 44, run_cb, (void *)(intptr_t)i);
            lv_obj_t *st = ui_icon_btn(r, LV_SYMBOL_STOP, 44, run_cb, (void *)(intptr_t)(1000 + i));
            lv_obj_set_style_text_color(st, lv_color_hex(C_BAD), 0);
        }
        i++;
        n++;
    }
    if (!n) ui_empty(s_running, "No canvases.");
}

// ---- night mode ---------------------------------------------------------------------------------

static bool s_night_now;

static void render_night(void)
{
    lv_obj_set_hidden(s_night, !s_night_cfg);
    if (!s_night_cfg) return;
    bool on = jbool(s_night_cfg, "enabled", false);
    char t[80];
    if (on) snprintf(t, sizeof(t), LV_SYMBOL_EYE_CLOSE " Night %s\xE2\x80\x93%s%s", jstr(s_night_cfg, "startTime"),
                     jstr(s_night_cfg, "endTime"), s_night_now ? " \xC2\xB7 now" : "");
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

// ---- rotation (verpixeld's layout playlist) ---------------------------------------------------------

static const int k_every[6] = { 10, 15, 30, 60, 300, 900 };
static const char *const k_every_txt[6] = { "10 s", "15 s", "30 s", "1 min", "5 min", "15 min" };

static void tab_load(void);

static void later_cb(lv_timer_t *t) { tab_load(); }

// The answer of a change: a toast, then the tab shows the new state.
static void tab_done_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st < 200 || st >= 300 || fail) ui_toast_err("%s", fail ? fail : "verpixeld said no");
    else if (ctx) ui_toast("%s", (const char *)ctx);
    free(ctx);
    cJSON_Delete(o);
    tab_load();
    // a started rotation names its layout a moment later
    if (s_tab_on == T_ROTATION) lv_timer_set_repeat_count(lv_timer_create(later_cb, 1500, NULL), 1);
}

static cJSON *rot_cfg(void) { return jget(jget(s_playlist, "data"), "config"); }

static bool rot_has(const char *name)
{
    cJSON *n;
    cJSON_ArrayForEach(n, jget(rot_cfg(), "layouts")) if (cJSON_IsString(n) && !strcmp(n->valuestring, name)) return true;
    return false;
}

// Sends the playlist settings with one change made by edit.
static void rot_configure(void (*edit)(cJSON *cfg, intptr_t arg), intptr_t arg, const char *msg)
{
    if (!rot_cfg()) return;
    cJSON *c = cJSON_Duplicate(rot_cfg(), true);
    edit(c, arg);
    char *body = cJSON_PrintUnformatted(c);
    cJSON_Delete(c);
    api_post("/api/playlist/configure", body, tab_done_cb, msg ? strdup(msg) : NULL);
    free(body);
}

static void edit_every(cJSON *c, intptr_t i) { cJSON_ReplaceItemInObject(c, "intervalSeconds", cJSON_CreateNumber(k_every[i])); }

static void edit_toggle(cJSON *c, intptr_t i)
{
    cJSON *l = cJSON_GetArrayItem(s_saved, (int)i);
    cJSON *arr = jget(c, "layouts");
    if (!l || !arr) return;
    const char *name = jstr(l, "name");
    int k = 0;
    cJSON *n;
    cJSON_ArrayForEach(n, arr) {
        if (cJSON_IsString(n) && !strcmp(n->valuestring, name)) {
            cJSON_DeleteItemFromArray(arr, k);
            return;
        }
        k++;
    }
    cJSON_AddItemToArray(arr, cJSON_CreateString(name));
}

static void rot_every_cb(lv_event_t *e) { rot_configure(edit_every, (intptr_t)lv_event_get_user_data(e), NULL); }

static void rot_layout_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    cJSON *l = cJSON_GetArrayItem(s_saved, i);
    if (!l) return;
    char msg[140];
    snprintf(msg, sizeof(msg), rot_has(jstr(l, "name")) ? "%s left the rotation" : "%s joined the rotation", jstr(l, "name"));
    rot_configure(edit_toggle, i, msg);
}

static void rot_op_cb(lv_event_t *e)
{
    const char *op = lv_event_get_user_data(e);
    bool running = jbool(jget(s_playlist, "data"), "isRunning", false);
    if (!strcmp(op, "go")) {
        if (!running && !cJSON_GetArraySize(jget(rot_cfg(), "layouts"))) {
            ui_toast_err("Add layouts to the rotation first");
            return;
        }
        api_post(running ? "/api/playlist/stop" : "/api/playlist/start", NULL, tab_done_cb,
                 strdup(running ? "Rotation stopped" : "Rotation started"));
    } else {
        api_post(!strcmp(op, "next") ? "/api/playlist/next" : "/api/playlist/previous", NULL, tab_done_cb, NULL);
    }
}

static void render_rotation(void)
{
    cJSON *d = jget(s_playlist, "data");
    lv_obj_clean(s_rot_list);
    if (!d) {
        lv_label_set_text(s_rot_state, api_ready() ? "Loading\xE2\x80\xA6" : "Needs verpixeld's address.");
        lv_label_set_text(s_rot_sub, "");
        return;
    }
    bool running = jbool(d, "isRunning", false);
    cJSON *cfg = rot_cfg();
    int n = cJSON_GetArraySize(jget(cfg, "layouts")), every = (int)jnum(cfg, "intervalSeconds", 15);
    lv_label_set_text(s_rot_state, running ? "Rotation runs" : "Rotation stopped");
    char sub[160];
    const char *cur = jstr(d, "currentLayout");
    if (running && cur[0]) snprintf(sub, sizeof(sub), "Now: %s \xC2\xB7 %d layout%s", cur, n, n == 1 ? "" : "s");
    else snprintf(sub, sizeof(sub), "%d layout%s in the rotation", n, n == 1 ? "" : "s");
    lv_label_set_text(s_rot_sub, sub);
    ui_text(s_rot_go, running ? LV_SYMBOL_STOP " Stop" : LV_SYMBOL_PLAY " Start");
    ui_on(s_rot_go, running);
    for (int i = 0; i < 6; i++) ui_on(lv_obj_get_child(s_rot_every, i), k_every[i] == every);
    int i = 0;
    cJSON *l;
    cJSON_ArrayForEach(l, s_saved) {
        lv_obj_t *c = ui_chip(s_rot_list, jstr(l, "name"), rot_layout_cb, (void *)(intptr_t)i);
        ui_on(c, rot_has(jstr(l, "name")));
        i++;
    }
    if (!i) ui_empty(s_rot_list, "No saved layouts.");
}

static void playlist_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON_Delete(s_playlist);
    s_playlist = st == 200 ? api_json(body) : NULL;
    if (s_playlist && !jget(s_playlist, "data")) { cJSON_Delete(s_playlist); s_playlist = NULL; }
    render_rotation();
}

static void build_rotation(lv_obj_t *p, int w)
{
    lv_obj_t *c = ui_card(p);
    lv_obj_set_size(c, w, 150);
    s_rot_state = ui_label(c, F_BODYB, C_TEXT, "");
    lv_obj_align(s_rot_state, LV_ALIGN_TOP_LEFT, 0, 0);
    s_rot_sub = ui_label(c, F_SMALL, C_MUTED, "");
    lv_obj_set_width(s_rot_sub, w - 40);
    ui_dots(s_rot_sub);
    lv_obj_align(s_rot_sub, LV_ALIGN_TOP_LEFT, 0, 30);
    lv_obj_t *ops = ui_flex(c, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(ops, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    ui_btn(ops, LV_SYMBOL_PREV, "Back", rot_op_cb, "prev");
    s_rot_go = ui_chip(ops, LV_SYMBOL_PLAY " Start", rot_op_cb, "go");
    ui_btn(ops, LV_SYMBOL_NEXT, "Next", rot_op_cb, "next");

    lv_obj_t *h1 = ui_section(p, "CHANGE EVERY");
    lv_obj_set_pos(h1, 0, 162);
    s_rot_every = ui_flex(p, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_pos(s_rot_every, 0, 194);
    for (int i = 0; i < 6; i++) ui_chip(s_rot_every, k_every_txt[i], rot_every_cb, (void *)(intptr_t)i);

    lv_obj_t *h2 = ui_section(p, "LAYOUTS IN THE ROTATION (TAP TO ADD OR REMOVE)");
    lv_obj_set_pos(h2, 0, 256);
    s_rot_list = ui_scroll(p, LV_FLEX_FLOW_ROW_WRAP, 10);
    lv_obj_set_size(s_rot_list, w, PAGE_H - 58 - 290);
    lv_obj_set_pos(s_rot_list, 0, 290);
}

// ---- schedules ------------------------------------------------------------------------------------

static void sch_cb(lv_event_t *e)
{
    cJSON *sc = cJSON_GetArrayItem(jget(s_schedules, "data"), (int)(intptr_t)lv_event_get_user_data(e));
    if (!sc) return;
    char esc[160], path[220], msg[140];
    snprintf(path, sizeof(path), "/api/schedule/activate/%s", api_esc(jstr(sc, "name"), esc, sizeof(esc)));
    snprintf(msg, sizeof(msg), "%s is active now", jstr(sc, "name"));
    api_post(path, NULL, tab_done_cb, strdup(msg));
}

static void render_schedules(void)
{
    lv_obj_clean(s_sch_list);
    cJSON *arr = jget(s_schedules, "data");
    int i = 0;
    cJSON *sc;
    cJSON_ArrayForEach(sc, arr) {
        const char *name = jstr(sc, "name");
        int n = cJSON_GetArraySize(jget(sc, "entries"));
        bool on = s_sch_active[0] && !strcmp(name, s_sch_active);
        char meta[120];
        snprintf(meta, sizeof(meta), "%s%s%d change%s a day%s", on ? "ACTIVE \xC2\xB7 " : "",
                 jbool(sc, "isDefault", false) ? "default \xC2\xB7 " : "", n, n == 1 ? "" : "s",
                 jbool(sc, "enabled", true) ? "" : " \xC2\xB7 off");
        lv_obj_t *r = ui_row_btn(s_sch_list, LV_SYMBOL_LIST, name, meta, sch_cb, (void *)(intptr_t)i);
        ui_on(r, on);
        i++;
    }
    if (!i) ui_empty(s_sch_list, s_schedules ? "No schedules yet. Make them in verpixeld's web UI (Schedules)."
                                             : (api_ready() ? "Loading\xE2\x80\xA6" : "Needs verpixeld's address."));
}

static void schedules_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON_Delete(s_schedules);
    s_schedules = st == 200 ? api_json(body) : NULL;
    render_schedules();
}

static void sch_active_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    strlcpy(s_sch_active, jstr(jget(o, "data"), "name"), sizeof(s_sch_active));
    cJSON_Delete(o);
    render_schedules();
}

static void sch_next_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *d = jget(o, "data");
    char t[200];
    if (cJSON_IsObject(d))
        snprintf(t, sizeof(t), "Next change: %s at %s (in %s)", jstr(d, "layoutName"), jstr(d, "time"),
                 jstr(jget(d, "timeUntil"), "formatted"));
    else strlcpy(t, "No change planned.", sizeof(t));
    lv_label_set_text(s_sch_next, t);
    cJSON_Delete(o);
}

static void build_schedules(lv_obj_t *p, int w)
{
    lv_obj_t *c = ui_card(p);
    lv_obj_set_size(c, w, LV_SIZE_CONTENT);
    s_sch_next = ui_label(c, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_sch_next, w - 40);
    lv_label_set_long_mode(s_sch_next, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *h = ui_section(p, "SCHEDULES (TAP ONE TO MAKE IT ACTIVE)");
    lv_obj_set_pos(h, 0, 86);
    s_sch_list = ui_scroll(p, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_size(s_sch_list, w, PAGE_H - 58 - 120);
    lv_obj_set_pos(s_sch_list, 0, 120);
}

// ---- effects: filters and the visualizer's look --------------------------------------------------

// "SpectrumBars" -> "Spectrum bars"
static void words(const char *in, char *out, size_t cap)
{
    size_t o = 0;
    for (size_t i = 0; in[i] && o + 2 < cap; i++) {
        char ch = in[i];
        if (i && ch >= 'A' && ch <= 'Z') {
            out[o++] = ' ';
            ch = ch - 'A' + 'a';
        }
        out[o++] = ch;
    }
    out[o] = 0;
}

static int filter_index(const char *type)
{
    int i = 0;
    cJSON *f;
    cJSON_ArrayForEach(f, jget(s_filters_on, "data")) {
        if (!strcmp(jstr(f, "type"), type)) return i;
        i++;
    }
    return -1;
}

static void filter_cb(lv_event_t *e)
{
    cJSON *f = cJSON_GetArrayItem(jget(s_filters_avail, "data"), (int)(intptr_t)lv_event_get_user_data(e));
    if (!f) return;
    int at = filter_index(jstr(f, "name"));
    char msg[120];
    if (at >= 0) {
        char path[64];
        snprintf(path, sizeof(path), "/api/filters/%d", at);
        snprintf(msg, sizeof(msg), "%s off", jstr(f, "displayName"));
        api_delete(path, tab_done_cb, strdup(msg));
    } else {
        cJSON *b = cJSON_CreateObject();
        cJSON_AddStringToObject(b, "filterType", jstr(f, "name"));
        char *body = cJSON_PrintUnformatted(b);
        cJSON_Delete(b);
        snprintf(msg, sizeof(msg), "%s on", jstr(f, "displayName"));
        api_post("/api/filters/add", body, tab_done_cb, strdup(msg));
        free(body);
    }
}

static void filters_off_cb(lv_event_t *e) { api_post("/api/filters/clear", NULL, tab_done_cb, strdup("All filters off")); }

static void vis_cb(lv_event_t *e)
{
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    bool color = v >= 100;
    cJSON *d = jget(s_vis_status, "data");
    cJSON *item = cJSON_GetArrayItem(jget(d, color ? "colorSchemes" : "modes"), (int)(color ? v - 100 : v));
    if (!cJSON_IsString(item)) return;
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, color ? "colorScheme" : "mode", item->valuestring);
    char *body = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    api_put("/api/visualizer/settings", body, tab_done_cb, NULL);
    free(body);
}

static void render_effects(void)
{
    lv_obj_clean(s_fx_filters);
    int i = 0;
    cJSON *f;
    cJSON_ArrayForEach(f, jget(s_filters_avail, "data")) {
        const char *dn = jstr(f, "displayName");
        lv_obj_t *c = ui_chip(s_fx_filters, dn[0] ? dn : jstr(f, "name"), filter_cb, (void *)(intptr_t)i);
        ui_on(c, filter_index(jstr(f, "name")) >= 0);
        i++;
    }
    if (!i) ui_empty(s_fx_filters, s_filters_avail ? "No filters." : (api_ready() ? "Loading\xE2\x80\xA6" : "Needs verpixeld's address."));

    cJSON *d = jget(s_vis_status, "data");
    lv_obj_set_hidden(s_fx_vis_box, !d || !jbool(d, "available", false));
    if (!d) return;
    lv_obj_clean(s_fx_modes);
    lv_obj_clean(s_fx_colors);
    char w[48];
    i = 0;
    cJSON *m;
    cJSON_ArrayForEach(m, jget(d, "modes")) {
        if (!cJSON_IsString(m)) continue;
        words(m->valuestring, w, sizeof(w));
        ui_on(ui_chip(s_fx_modes, w, vis_cb, (void *)(intptr_t)i), !strcmp(m->valuestring, jstr(d, "mode")));
        i++;
    }
    i = 0;
    cJSON_ArrayForEach(m, jget(d, "colorSchemes")) {
        if (!cJSON_IsString(m)) continue;
        ui_on(ui_chip(s_fx_colors, m->valuestring, vis_cb, (void *)(intptr_t)(100 + i)),
              !strcmp(m->valuestring, jstr(d, "colorScheme")));
        i++;
    }
}

static void filters_avail_cb(int st, char *body, size_t len, void *ctx)
{
    if (st == 200) {
        cJSON *o = api_json(body);
        if (o && cJSON_IsArray(jget(o, "data"))) {
            // the pictures are not used here: keep the list small
            cJSON *f;
            cJSON_ArrayForEach(f, jget(o, "data")) cJSON_DeleteItemFromObject(f, "iconData");
            cJSON_Delete(s_filters_avail);
            s_filters_avail = o;
        } else {
            cJSON_Delete(o);
        }
    }
    render_effects();
}

static void filters_on_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON_Delete(s_filters_on);
    s_filters_on = st == 200 ? api_json(body) : NULL;
    render_effects();
}

static void vis_status_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON_Delete(s_vis_status);
    s_vis_status = st == 200 ? api_json(body) : NULL;
    render_effects();
}

static void build_effects(lv_obj_t *p, int w)
{
    lv_obj_t *col = ui_scroll(p, LV_FLEX_FLOW_COLUMN, 10);
    lv_obj_set_size(col, w, PAGE_H - 58);
    lv_obj_set_style_pad_bottom(col, 20, 0);
    lv_obj_t *head = ui_flex(col, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_width(head, w - 8);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_section(head, "FILTERS ON THE WHOLE WALL");
    ui_btn(head, LV_SYMBOL_CLOSE, "All off", filters_off_cb, NULL);
    s_fx_filters = ui_flex(col, LV_FLEX_FLOW_ROW_WRAP, 8);
    lv_obj_set_width(s_fx_filters, w - 8);
    s_fx_vis_box = ui_flex(col, LV_FLEX_FLOW_COLUMN, 10);
    lv_obj_set_width(s_fx_vis_box, w - 8);
    ui_section(s_fx_vis_box, "VISUALIZER STYLE");
    s_fx_modes = ui_flex(s_fx_vis_box, LV_FLEX_FLOW_ROW_WRAP, 8);
    lv_obj_set_width(s_fx_modes, w - 8);
    ui_section(s_fx_vis_box, "VISUALIZER COLOURS");
    s_fx_colors = ui_flex(s_fx_vis_box, LV_FLEX_FLOW_ROW_WRAP, 8);
    lv_obj_set_width(s_fx_colors, w - 8);
    lv_obj_set_hidden(s_fx_vis_box, true);
}

// ---- tabs -------------------------------------------------------------------------------------------

static void tab_load(void)
{
    if (!api_ready()) {
        render_rotation();
        render_schedules();
        render_effects();
        return;
    }
    switch (s_tab_on) {
    case T_ROTATION: api_get("/api/playlist", playlist_cb, NULL); break;
    case T_SCHEDULES:
        api_get("/api/schedule/list", schedules_cb, NULL);
        api_get("/api/schedule/active", sch_active_cb, NULL);
        api_get("/api/schedule/next", sch_next_cb, NULL);
        break;
    case T_EFFECTS:
        if (!s_filters_avail) api_get("/api/filters/available", filters_avail_cb, NULL);
        api_get("/api/filters", filters_on_cb, NULL);
        api_get("/api/visualizer/status", vis_status_cb, NULL);
        break;
    default: break;
    }
}

static void set_tab(int t)
{
    s_tab_on = t;
    for (int i = 0; i < T_COUNT; i++) {
        ui_on(s_tab_btn[i], i == t);
        lv_obj_set_hidden(s_tab[i], i != t);
    }
    tab_load();
}

static void tab_cb(lv_event_t *e) { set_tab((int)(intptr_t)lv_event_get_user_data(e)); }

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
    if (s_tab_on == T_ROTATION) render_rotation();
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

static void night_status_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    s_night_now = st == 200 && jbool(jget(o, "data"), "isActive", false);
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

static void stack_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *arr = st == 200 ? cJSON_DetachItemFromObject(o, "data") : NULL;
    cJSON_Delete(o);
    if (!cJSON_IsArray(arr)) {
        cJSON_Delete(arr);
        return;
    }
    // the host's own overlays (toasts and the like) take no content
    for (int i = cJSON_GetArraySize(arr) - 1; i >= 0; i--)
        if (jbool(cJSON_GetArrayItem(arr, i), "isSystem", false)) cJSON_DeleteItemFromArray(arr, i);
    cJSON_Delete(s_stack);
    s_stack = arr;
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
    api_get("/api/nightmode/status", night_status_cb, NULL);
    api_get("/api/layout/content", content_cb, NULL);
    api_get("/api/canvas/stack", stack_cb, NULL);
    if (s_tab_on != T_LAYOUTS) tab_load();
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
    lv_obj_t *tabs = ui_flex(root, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_pos(tabs, rx, 0);
    static const char *const names[T_COUNT] = { "Layouts", "Rotation", "Schedules", "Effects" };
    for (int i = 0; i < T_COUNT; i++) {
        s_tab_btn[i] = ui_chip(tabs, names[i], tab_cb, (void *)(intptr_t)i);
        s_tab[i] = ui_box(root);
        lv_obj_set_size(s_tab[i], rw, PAGE_H - 58);
        lv_obj_set_pos(s_tab[i], rx, 58);
    }
    lv_obj_t *lt = s_tab[T_LAYOUTS];
    s_layouts = ui_scroll(lt, LV_FLEX_FLOW_ROW_WRAP, 12);
    lv_obj_set_size(s_layouts, rw, 300);
    lv_obj_t *s2 = ui_section(lt, "CANVASES");
    lv_obj_set_pos(s2, 0, 312);
    // small, on the section line: between the layout cards (end at 300) and the canvas list (from 346)
    lv_obj_t *ed = ui_btn(lt, LV_SYMBOL_EDIT, "Edit", edit_canvases_cb, NULL);
    lv_obj_set_style_pad_ver(ed, 4, 0);
    lv_obj_set_style_pad_hor(ed, 14, 0);
    lv_obj_set_style_pad_column(ed, 6, 0);
    lv_obj_set_style_text_font(ed, F_SMALL, 0);
    lv_obj_set_style_text_font(lv_obj_get_child(ed, 0), &lv_font_montserrat_16, 0);
    lv_obj_set_ext_click_area(ed, 6);
    lv_obj_align(ed, LV_ALIGN_TOP_RIGHT, 0, 306);
    s_running = ui_scroll(lt, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_size(s_running, rw, PAGE_H - 58 - 346);
    lv_obj_set_pos(s_running, 0, 346);
    build_rotation(s_tab[T_ROTATION], rw);
    build_schedules(s_tab[T_SCHEDULES], rw);
    build_effects(s_tab[T_EFFECTS], rw);
    set_tab(T_LAYOUTS);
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
    if (lv_tick_elaps(s_last_load) > 15000) {   // extensions come and go, the rotation moves on
        s_last_load = lv_tick_get();
        if (api_ready()) {
            api_get("/api/layout/content", content_cb, NULL);
            api_get("/api/canvas/stack", stack_cb, NULL);
            if (s_tab_on == T_ROTATION || s_tab_on == T_SCHEDULES) tab_load();
        }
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

static void wall_changed(void)
{
    canvas_editor_close();
    cJSON **const all[] = { &s_saved, &s_night_cfg, &s_content, &s_stack };
    for (int i = 0; i < 4; i++) {
        cJSON_Delete(*all[i]);
        *all[i] = NULL;
    }
    lv_obj_clean(s_layouts);
    lv_obj_clean(s_running);
    ui_empty(s_layouts, "Loading\xE2\x80\xA6");
    lv_obj_set_hidden(s_night, true);
}

const page_def_t PAGE_WALL = {
    .name = "Wall", .ic = IC_WALL, .build = build, .show = show, .tick = tick, .host = host_changed, .wall = wall_changed,
};
