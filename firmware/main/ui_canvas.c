// The wall's canvases, from the panel.
//   Content  a canvas gets an extension: categories first, then the extensions in it (/api/layout/assign).
//   Editor   over the whole screen: the wall to scale (any size: it follows /api/canvas/display), every canvas
//            a box to drag (moves) with a handle in its corner (sizes), snapped to an 8 px grid of the wall.
//            For the chosen canvas: content, restart, stop, show/hide, to front/back, rename, remove,
//            opacity, ready-made places (whole wall, halves, quarters) and 1-step nudges. New canvases come
//            from the same places; "Save as layout" keeps the arrangement under a name.
// The host's own overlays (toasts and the like, isSystem) are left out.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "ui_canvas.h"

#define CV_MAX  16
#define GRID    8
#define VIEW_X  40
#define VIEW_Y  96
#define VIEW_W  (UI_W - 2 * VIEW_X)
#define VIEW_H  300
#define HANDLE  40

static const uint32_t k_cols[] = { 0x12a4d9, 0xe0a030, 0x3cc47c, 0xbf5af2, 0xe05555, 0x00c7c7, 0xff7ab6, 0xc0c060 };

static void done_cb(int st, char *body, size_t len, void *ctx);

// ---- content: pick an extension -------------------------------------------------------------------

static cJSON *s_ext;               // /api/extensions/by-category
static char s_pick_canvas[64];
static int s_pick_cat;
static void (*s_pick_after)(void);

static void assigned_cb(int st, char *body, size_t len, void *ctx)
{
    done_cb(st, body, len, ctx);
    if (s_pick_after) s_pick_after();
}

static void ext_pick(int i)
{
    cJSON *cat = cJSON_GetArrayItem(jget(s_ext, "data"), s_pick_cat);
    cJSON *e = cJSON_GetArrayItem(jget(cat, "extensions"), i);
    if (!e) return;
    const char *dn = jstr(e, "displayName");
    if (!dn[0]) dn = jstr(e, "name");
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "canvasName", s_pick_canvas);
    cJSON_AddStringToObject(o, "extensionName", dn);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char msg[160];
    snprintf(msg, sizeof(msg), "%s on %s", dn, s_pick_canvas);
    api_post("/api/layout/assign", body, assigned_cb, strdup(msg));
    free(body);
}

static void cat_pick(int c)
{
    cJSON *cat = cJSON_GetArrayItem(jget(s_ext, "data"), c);
    cJSON *list = jget(cat, "extensions");
    int n = cJSON_GetArraySize(list);
    if (!n) return;
    if (n > 40) n = 40;
    s_pick_cat = c;
    const char *labels[40];
    for (int i = 0; i < n; i++) {
        cJSON *e = cJSON_GetArrayItem(list, i);
        labels[i] = jstr(e, "displayName")[0] ? jstr(e, "displayName") : jstr(e, "name");
    }
    char t[120];
    snprintf(t, sizeof(t), "%s on %s", jstr(cat, "category"), s_pick_canvas);
    ui_pick(t, labels, NULL, n, -1, ext_pick);   // the descriptions are too long for the rows
}

static void cats_show(void)
{
    cJSON *arr = jget(s_ext, "data");
    int n = cJSON_GetArraySize(arr);
    if (!n) {
        ui_toast_err("verpixeld lists no extensions");
        return;
    }
    if (n > 24) n = 24;
    const char *labels[24], *metas[24];
    char meta[24][16];
    for (int i = 0; i < n; i++) {
        cJSON *c = cJSON_GetArrayItem(arr, i);
        labels[i] = jstr(c, "category");
        int k = cJSON_GetArraySize(jget(c, "extensions"));
        snprintf(meta[i], sizeof(meta[i]), "%d", k);
        metas[i] = meta[i];
    }
    char t[120];
    snprintf(t, sizeof(t), "What runs on %s?", s_pick_canvas);
    ui_pick(t, labels, metas, n, -1, cat_pick);
}

static void ext_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = st == 200 ? api_json(body) : NULL;
    if (!o || !cJSON_IsArray(jget(o, "data"))) {
        cJSON_Delete(o);
        ui_toast_err("The extension list did not load");
        return;
    }
    cJSON_Delete(s_ext);
    s_ext = o;
    if (ctx) cats_show();
}

void canvas_pick_content(const char *canvas, void (*after)(void))
{
    if (!api_ready()) {
        ui_toast_err("Needs verpixeld's address (MORE \xE2\x86\x92 Servers)");
        return;
    }
    strlcpy(s_pick_canvas, canvas, sizeof(s_pick_canvas));
    s_pick_after = after;
    if (s_ext) cats_show();
    else api_get("/api/extensions/by-category", ext_cb, (void *)1);
}

// ---- editor: data ---------------------------------------------------------------------------------

typedef struct {
    char name[64];
    int x, y, w, h, z;
    float opacity;
    bool visible;
    char what[64];     // the extension on it, "" when empty
    lv_obj_t *box, *handle;
} cv_t;

static cv_t s_cv[CV_MAX];
static int s_n, s_sel = -1;
static int s_dw = 512, s_dh = 128;     // the wall in pixels
static float s_k = 1;                  // screen px per wall px
static int s_ox, s_oy;                 // the wall's top left on screen
static void (*s_after)(void);
static char s_scene[64];
static char s_want[64];                // the canvas to choose after the next load (a new or renamed one)

static lv_obj_t *s_ed, *s_wall, *s_size_lbl, *s_info, *s_name, *s_what, *s_vis, *s_op, *s_tools;

static void ed_load(void);
static void render(void);

static void done_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st < 200 || st >= 300 || fail) ui_toast_err("%s", fail ? fail : "verpixeld said no");
    else if (ctx) ui_toast("%s", (const char *)ctx);
    free(ctx);
    cJSON_Delete(o);
}

// An action's answer: the toast, then the editor shows verpixeld's state again.
static void act_cb(int st, char *body, size_t len, void *ctx)
{
    done_cb(st, body, len, ctx);
    if (s_ed && !lv_obj_is_hidden(s_ed)) ed_load();
}

static void path_for(char *out, size_t cap, const char *fmt, const char *name)
{
    char esc[160];
    snprintf(out, cap, fmt, api_esc(name, esc, sizeof(esc)));
}

static cv_t *sel(void) { return s_sel >= 0 && s_sel < s_n ? &s_cv[s_sel] : NULL; }

static void put_bounds(cv_t *c, int x, int y, int w, int h, const char *msg)
{
    char path[200], body[120];
    path_for(path, sizeof(path), "/api/canvas/%s/bounds", c->name);
    snprintf(body, sizeof(body), "{\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d}", x, y, w, h);
    api_put(path, body, act_cb, msg ? strdup(msg) : NULL);
}

// ---- editor: the wall view ------------------------------------------------------------------------

static int snap(int v) { return (v + GRID / 2) / GRID * GRID; }

static void place_box(cv_t *c)
{
    lv_obj_set_pos(c->box, (int)(c->x * s_k), (int)(c->y * s_k));
    lv_obj_set_size(c->box, (int)(c->w * s_k) < 24 ? 24 : (int)(c->w * s_k), (int)(c->h * s_k) < 24 ? 24 : (int)(c->h * s_k));
}

static void show_info(void)
{
    cv_t *c = sel();
    lv_obj_set_hidden(s_tools, !c);
    if (!c) {
        lv_label_set_text(s_name, s_n ? "Tap a canvas to change it." : "No canvases. Add one.");
        lv_label_set_text(s_info, "");
        lv_label_set_text(s_what, "");
        return;
    }
    lv_label_set_text(s_name, c->name);
    lv_label_set_text_fmt(s_info, "%d, %d \xC2\xB7 %d\xC3\x97%d px \xC2\xB7 layer %d", c->x, c->y, c->w, c->h, c->z);
    lv_label_set_text_fmt(s_what, "Shows: %s", c->what[0] ? c->what : "nothing");
    ui_text(s_vis, c->visible ? LV_SYMBOL_EYE_OPEN " Shown" : LV_SYMBOL_EYE_CLOSE " Hidden");
    ui_on(s_vis, c->visible);
    lv_slider_set_value(s_op, (int)(c->opacity * 100 + 0.5f), LV_ANIM_OFF);
}

static void select_cv(int i)
{
    s_sel = i;
    for (int k = 0; k < s_n; k++) {
        bool on = k == i;
        lv_obj_set_style_border_width(s_cv[k].box, on ? 4 : 2, 0);
        lv_obj_set_style_bg_opa(s_cv[k].box, on ? LV_OPA_80 : LV_OPA_30, 0);   // the chosen one hides the names below it
        lv_obj_set_hidden(s_cv[k].handle, !on);
        if (on) lv_obj_move_foreground(s_cv[k].box);
    }
    show_info();
}

static lv_point_t s_p0;
static int s_x0, s_y0, s_w0, s_h0;
static bool s_moved, s_was_sel;

// A tap (no drag) on the canvas already chosen chooses the next one under that spot: the chosen canvas comes to the
// front, so a full-wall one would otherwise hide all the others.
static void pick_under(int i, lv_point_t p)
{
    lv_area_t wa;
    lv_obj_get_coords(s_wall, &wa);
    float wx = (p.x - wa.x1) / s_k, wy = (p.y - wa.y1) / s_k;
    for (int k = 1; k < s_n; k++) {
        int j = (i + k) % s_n;
        cv_t *c = &s_cv[j];
        if (wx >= c->x && wx < c->x + c->w && wy >= c->y && wy < c->y + c->h) {
            select_cv(j);
            return;
        }
    }
}

static void drag_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    bool size = v >= 100;
    int i = (int)(size ? v - 100 : v);
    if (i >= s_n) return;
    cv_t *c = &s_cv[i];
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    if (code == LV_EVENT_PRESSED) {
        s_was_sel = s_sel == i;
        if (!s_was_sel) select_cv(i);
        s_p0 = p;
        s_x0 = c->x; s_y0 = c->y; s_w0 = c->w; s_h0 = c->h;
        s_moved = false;
    } else if (code == LV_EVENT_PRESSING) {
        int dx = (int)((p.x - s_p0.x) / s_k), dy = (int)((p.y - s_p0.y) / s_k);
        if (!s_moved && abs(p.x - s_p0.x) < 6 && abs(p.y - s_p0.y) < 6) return;
        s_moved = true;
        if (size) {
            int w = snap(s_w0 + dx), h = snap(s_h0 + dy);
            if (w < GRID) w = GRID;
            if (h < GRID) h = GRID;
            if (c->x + w > s_dw) w = s_dw - c->x;
            if (c->y + h > s_dh) h = s_dh - c->y;
            c->w = w; c->h = h;
        } else {
            int x = snap(s_x0 + dx), y = snap(s_y0 + dy);
            if (x < 0) x = 0;
            if (y < 0) y = 0;
            if (x + c->w > s_dw) x = s_dw - c->w;
            if (y + c->h > s_dh) y = s_dh - c->h;
            c->x = x; c->y = y;
        }
        place_box(c);
        show_info();
    } else if (code == LV_EVENT_RELEASED && !s_moved && s_was_sel && !size) {
        pick_under(i, p);
    } else if (code == LV_EVENT_RELEASED && s_moved) {
        s_moved = false;
        if (c->x != s_x0 || c->y != s_y0 || c->w != s_w0 || c->h != s_h0) put_bounds(c, c->x, c->y, c->w, c->h, NULL);
    }
}

static void render(void)
{
    lv_obj_clean(s_wall);
    float kx = (float)VIEW_W / s_dw, ky = (float)VIEW_H / s_dh;
    s_k = kx < ky ? kx : ky;
    int ww = (int)(s_dw * s_k), wh = (int)(s_dh * s_k);
    s_ox = VIEW_X + (VIEW_W - ww) / 2;
    s_oy = VIEW_Y + (VIEW_H - wh) / 2;
    lv_obj_set_pos(s_wall, s_ox, s_oy);
    lv_obj_set_size(s_wall, ww, wh);
    lv_label_set_text_fmt(s_size_lbl, "Wall %d\xC3\x97%d px \xC2\xB7 drag a canvas to move it, its corner to size it, tap it again for the one below", s_dw, s_dh);
    // the panels' seams every 64 px, faint
    for (int gx = 64; gx < s_dw; gx += 64) {
        lv_obj_t *l = ui_box(s_wall);
        lv_obj_set_size(l, 1, wh);
        lv_obj_set_pos(l, (int)(gx * s_k), 0);
        lv_obj_set_style_bg_color(l, lv_color_hex(C_LINE), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    }
    for (int gy = 64; gy < s_dh; gy += 64) {
        lv_obj_t *l = ui_box(s_wall);
        lv_obj_set_size(l, ww, 1);
        lv_obj_set_pos(l, 0, (int)(gy * s_k));
        lv_obj_set_style_bg_color(l, lv_color_hex(C_LINE), 0);
        lv_obj_set_style_bg_opa(l, LV_OPA_COVER, 0);
    }
    for (int i = 0; i < s_n; i++) {
        cv_t *c = &s_cv[i];
        uint32_t col = k_cols[i % (sizeof(k_cols) / sizeof(k_cols[0]))];
        c->box = lv_obj_create(s_wall);
        lv_obj_remove_style_all(c->box);
        lv_obj_add_flag(c->box, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c->box, LV_OBJ_FLAG_SCROLLABLE | LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_set_style_bg_color(c->box, lv_color_hex(col), 0);
        lv_obj_set_style_bg_opa(c->box, LV_OPA_30, 0);
        lv_obj_set_style_border_color(c->box, lv_color_hex(col), 0);
        lv_obj_set_style_border_width(c->box, 2, 0);
        lv_obj_set_style_radius(c->box, 4, 0);
        if (!c->visible) lv_obj_set_style_border_opa(c->box, LV_OPA_40, 0);
        lv_obj_t *t = ui_label(c->box, F_BODYB, C_TEXT, c->name);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 8, 6);
        lv_obj_t *m = ui_label(c->box, F_SMALL, C_TEXT, c->what[0] ? c->what : (c->visible ? "empty" : "hidden"));
        lv_obj_align(m, LV_ALIGN_TOP_LEFT, 8, 34);
        c->handle = lv_obj_create(c->box);
        lv_obj_remove_style_all(c->handle);
        lv_obj_set_size(c->handle, HANDLE, HANDLE);
        lv_obj_align(c->handle, LV_ALIGN_BOTTOM_RIGHT, 0, 0);
        lv_obj_set_style_bg_color(c->handle, lv_color_hex(col), 0);
        lv_obj_set_style_bg_opa(c->handle, LV_OPA_COVER, 0);
        lv_obj_set_style_radius(c->handle, 6, 0);
        lv_obj_add_flag(c->handle, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_remove_flag(c->handle, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
        lv_obj_t *hi = ui_label(c->handle, &lv_font_montserrat_20, C_BG, LV_SYMBOL_PLUS);
        lv_obj_center(hi);
        lv_obj_set_hidden(c->handle, true);
        static const lv_event_code_t codes[] = { LV_EVENT_PRESSED, LV_EVENT_PRESSING, LV_EVENT_RELEASED };
        for (int k = 0; k < 3; k++) {
            lv_obj_add_event_cb(c->box, drag_cb, codes[k], (void *)(intptr_t)i);
            lv_obj_add_event_cb(c->handle, drag_cb, codes[k], (void *)(intptr_t)(100 + i));
        }
        place_box(c);
    }
    int keep = s_sel;
    s_sel = -1;
    select_cv(keep < s_n ? keep : -1);
}

// ---- editor: loading ------------------------------------------------------------------------------

static void content_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body), *c;
    for (int i = 0; i < s_n; i++) s_cv[i].what[0] = 0;
    cJSON_ArrayForEach(c, jget(jget(o, "data"), "contents")) {
        const char *t = jstr(c, "contentType");
        if (!strcmp(t, "None")) continue;
        for (int i = 0; i < s_n; i++)
            if (!strcmp(s_cv[i].name, jstr(c, "canvasName")))
                strlcpy(s_cv[i].what, jstr(c, "extensionName")[0] ? jstr(c, "extensionName") : t, sizeof(s_cv[i].what));
    }
    cJSON_Delete(o);
    render();
}

static void stack_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body), *c;
    if (st != 200 || !cJSON_IsArray(jget(o, "data"))) {
        cJSON_Delete(o);
        ui_toast_err("The canvases did not load");
        return;
    }
    char keep[64] = "";
    if (s_want[0]) strlcpy(keep, s_want, sizeof(keep));
    else if (sel()) strlcpy(keep, sel()->name, sizeof(keep));
    s_want[0] = 0;
    s_n = 0;
    s_sel = -1;
    cJSON_ArrayForEach(c, jget(o, "data")) {
        if (jbool(c, "isSystem", false) || s_n == CV_MAX) continue;
        cv_t *v = &s_cv[s_n];
        memset(v, 0, sizeof(*v));
        strlcpy(v->name, jstr(c, "name"), sizeof(v->name));
        v->x = (int)jnum(c, "x", 0);
        v->y = (int)jnum(c, "y", 0);
        v->w = (int)jnum(c, "width", 64);
        v->h = (int)jnum(c, "height", 64);
        v->z = (int)jnum(c, "zOrder", 0);
        v->opacity = (float)jnum(c, "opacity", 1);
        v->visible = jbool(c, "isVisible", true);
        if (keep[0] && !strcmp(keep, v->name)) s_sel = s_n;
        s_n++;
    }
    cJSON_Delete(o);
    render();
    api_get("/api/layout/content", content_cb, NULL);
}

static void display_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *d = jget(o, "data");
    if (st == 200 && d) {
        s_dw = (int)jnum(d, "width", 512);
        s_dh = (int)jnum(d, "height", 128);
        if (s_dw < 8) s_dw = 8;
        if (s_dh < 8) s_dh = 8;
    }
    cJSON_Delete(o);
    api_get("/api/canvas/stack", stack_cb, NULL);
}

static void scene_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    strlcpy(s_scene, jstr(jget(o, "data"), "scene"), sizeof(s_scene));
    cJSON_Delete(o);
}

static void ed_load(void)
{
    api_get("/api/canvas/display", display_cb, NULL);
}

// ---- editor: actions on the chosen canvas ---------------------------------------------------------

static void content_btn_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (c) canvas_pick_content(c->name, ed_load);
}

static void simple_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (!c) return;
    const char *op = lv_event_get_user_data(e);
    char path[200], msg[160];
    if (!strcmp(op, "restart") || !strcmp(op, "stop")) {
        snprintf(msg, sizeof(msg), "%s: %s", c->name, !strcmp(op, "stop") ? "stopped" : "restarted");
        char fmt[40];
        snprintf(fmt, sizeof(fmt), "/api/layout/%s/%%s", op);
        path_for(path, sizeof(path), fmt, c->name);
        api_post(path, NULL, act_cb, strdup(msg));
    } else if (!strcmp(op, "front") || !strcmp(op, "back")) {
        path_for(path, sizeof(path), !strcmp(op, "front") ? "/api/canvas/%s/bring-to-front" : "/api/canvas/%s/send-to-back",
                 c->name);
        api_post(path, NULL, act_cb, NULL);
    } else if (!strcmp(op, "vis")) {
        path_for(path, sizeof(path), "/api/canvas/%s/visible", c->name);
        api_put(path, c->visible ? "{\"visible\":false}" : "{\"visible\":true}", act_cb, NULL);
    }
}

static uint32_t s_rm_arm;

static void remove_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (!c) return;
    lv_obj_t *b = lv_event_get_target(e);
    if (!s_rm_arm || lv_tick_elaps(s_rm_arm) > 4000) {
        s_rm_arm = lv_tick_get();
        ui_text(b, "Tap again to remove");
        return;
    }
    s_rm_arm = 0;
    ui_text(b, "Remove");
    char path[200], msg[120];
    path_for(path, sizeof(path), "/api/canvas/%s/remove", c->name);
    snprintf(msg, sizeof(msg), "%s removed", c->name);
    s_sel = -1;
    api_post(path, NULL, act_cb, strdup(msg));
}

static void rename_done(const char *text)
{
    cv_t *c = sel();
    if (!c || !text || !text[0] || !strcmp(text, c->name)) return;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "newName", text);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char path[200];
    path_for(path, sizeof(path), "/api/canvas/%s/rename", c->name);
    strlcpy(s_want, text, sizeof(s_want));   // stays chosen after the reload
    api_put(path, body, act_cb, strdup("Renamed"));
    free(body);
}

static void rename_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (c) ui_entry("Name of the canvas", c->name, "Rename", rename_done, NULL);
}

static void opacity_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code != LV_EVENT_RELEASED && code != LV_EVENT_PRESS_LOST) return;
    cv_t *c = sel();
    if (!c) return;
    char path[200], body[40];
    path_for(path, sizeof(path), "/api/canvas/%s/opacity", c->name);
    snprintf(body, sizeof(body), "{\"opacity\":%.2f}", lv_slider_get_value(s_op) / 100.0);
    api_put(path, body, act_cb, NULL);
}

// The ready-made places, in fractions of the wall: x, y, w, h (quarters along the long side).
typedef struct { const char *txt; float x, y, w, h; } spot_t;
static const spot_t k_spots[] = {
    { "Whole wall", 0, 0, 1, 1 },      { "Left half", 0, 0, .5f, 1 },    { "Right half", .5f, 0, .5f, 1 },
    { "Top half", 0, 0, 1, .5f },      { "Bottom half", 0, .5f, 1, .5f }, { "1st quarter", 0, 0, .25f, 1 },
    { "2nd quarter", .25f, 0, .25f, 1 }, { "3rd quarter", .5f, 0, .25f, 1 }, { "4th quarter", .75f, 0, .25f, 1 },
};
#define N_SPOTS (int)(sizeof(k_spots) / sizeof(k_spots[0]))

static void spot_px(int i, int *x, int *y, int *w, int *h)
{
    *x = (int)(k_spots[i].x * s_dw);
    *y = (int)(k_spots[i].y * s_dh);
    *w = (int)(k_spots[i].w * s_dw);
    *h = (int)(k_spots[i].h * s_dh);
}

static void spot_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (!c) return;
    int x, y, w, h;
    spot_px((int)(intptr_t)lv_event_get_user_data(e), &x, &y, &w, &h);
    put_bounds(c, x, y, w, h, NULL);
}

static void nudge_cb(lv_event_t *e)
{
    cv_t *c = sel();
    if (!c) return;
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    int x = c->x + (d == 0 ? -1 : d == 1 ? 1 : 0), y = c->y + (d == 2 ? -1 : d == 3 ? 1 : 0);
    if (x < 0 || y < 0 || x + c->w > s_dw || y + c->h > s_dh) return;
    c->x = x;
    c->y = y;
    place_box(c);
    show_info();
    put_bounds(c, x, y, c->w, c->h, NULL);
}

// ---- editor: add, save, close ---------------------------------------------------------------------

static int s_add_spot;

static void add_named(const char *text)
{
    if (!text || !text[0]) return;
    int x, y, w, h, z = 0;
    spot_px(s_add_spot, &x, &y, &w, &h);
    for (int i = 0; i < s_n; i++) if (s_cv[i].z > z) z = s_cv[i].z;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", text);
    cJSON_AddNumberToObject(o, "x", x);
    cJSON_AddNumberToObject(o, "y", y);
    cJSON_AddNumberToObject(o, "width", w);
    cJSON_AddNumberToObject(o, "height", h);
    cJSON_AddNumberToObject(o, "zOrder", z + 1);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char msg[120];
    snprintf(msg, sizeof(msg), "%s added. Tap it, then Content.", text);
    strlcpy(s_want, text, sizeof(s_want));
    api_post("/api/canvas/create", body, act_cb, strdup(msg));
    free(body);
}

static void add_spot(int i)
{
    s_add_spot = i;
    char name[24];
    for (int k = 2; k < 100; k++) {
        snprintf(name, sizeof(name), "Canvas%d", k);
        bool used = false;
        for (int j = 0; j < s_n; j++) used |= !strcmp(s_cv[j].name, name);
        if (!used) break;
    }
    ui_entry("Name of the new canvas", name, "Add", add_named, NULL);
}

static void add_cb(lv_event_t *e)
{
    const char *labels[N_SPOTS];
    for (int i = 0; i < N_SPOTS; i++) labels[i] = k_spots[i].txt;
    ui_pick("Where does the new canvas go?", labels, NULL, N_SPOTS, -1, add_spot);
}

static void save_named(const char *text)
{
    if (!text || !text[0]) return;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", text);
    cJSON_AddStringToObject(o, "description", "");
    cJSON_AddBoolToObject(o, "isDefault", false);
    cJSON_AddBoolToObject(o, "includeFilters", false);
    cJSON_AddBoolToObject(o, "overrideGlobalBrightness", true);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char msg[120];
    snprintf(msg, sizeof(msg), "Saved as layout %s", text);
    api_post("/api/layout/save", body, done_cb, strdup(msg));
    free(body);
}

static void save_cb(lv_event_t *e) { ui_entry("Save the canvases as layout", s_scene, "Save", save_named, NULL); }

static void close_cb(lv_event_t *e)
{
    lv_obj_set_hidden(s_ed, true);
    if (s_after) s_after();
}

void canvas_editor_close(void) { if (s_ed) lv_obj_set_hidden(s_ed, true); }

static void reload_cb(lv_event_t *e) { ed_load(); }

static void build(void)
{
    s_ed = lv_obj_create(lv_screen_active());
    lv_obj_remove_style_all(s_ed);
    lv_obj_set_size(s_ed, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_ed, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s_ed, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_ed, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_ed, LV_OBJ_FLAG_SCROLLABLE);

    lv_obj_t *t = ui_label(s_ed, F_TITLE, C_TEXT, "Canvases");
    lv_obj_set_pos(t, VIEW_X, 20);
    s_size_lbl = ui_label(s_ed, F_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_size_lbl, VIEW_X, 62);
    lv_obj_t *top = ui_flex(s_ed, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(top, LV_ALIGN_TOP_RIGHT, -VIEW_X, 14);
    ui_btn(top, LV_SYMBOL_REFRESH, NULL, reload_cb, NULL);
    ui_btn(top, LV_SYMBOL_PLUS, "Add", add_cb, NULL);
    ui_btn(top, LV_SYMBOL_SAVE, "Save as layout", save_cb, NULL);
    lv_obj_t *done = ui_btn(top, LV_SYMBOL_OK, "Done", close_cb, NULL);
    ui_on(done, true);

    s_wall = lv_obj_create(s_ed);
    lv_obj_remove_style_all(s_wall);
    lv_obj_set_style_bg_color(s_wall, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_wall, LV_OPA_COVER, 0);
    lv_obj_set_style_outline_color(s_wall, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_outline_width(s_wall, 2, 0);
    lv_obj_remove_flag(s_wall, LV_OBJ_FLAG_SCROLLABLE);

    const int y0 = VIEW_Y + VIEW_H + 24;
    s_name = ui_label(s_ed, F_TITLE, C_TEXT, "");
    lv_obj_set_pos(s_name, VIEW_X, y0);
    s_info = ui_label(s_ed, F_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_info, VIEW_X, y0 + 40);
    s_what = ui_label(s_ed, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_what, 520);
    ui_dots(s_what);
    lv_obj_set_pos(s_what, VIEW_X, y0 + 66);

    s_tools = ui_box(s_ed);
    lv_obj_set_size(s_tools, UI_W - 2 * VIEW_X, UI_H - y0 - 10);
    lv_obj_set_pos(s_tools, VIEW_X, y0);
    lv_obj_remove_flag(s_tools, LV_OBJ_FLAG_CLICKABLE);

    // right of the name: content and the canvas's state
    lv_obj_t *r1 = ui_flex(s_tools, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(r1, LV_ALIGN_TOP_RIGHT, 0, 0);
    lv_obj_t *cb = ui_btn(r1, LV_SYMBOL_PLAY, "Content", content_btn_cb, NULL);
    ui_on(cb, true);
    ui_btn(r1, LV_SYMBOL_REFRESH, "Restart", simple_cb, "restart");
    ui_btn(r1, LV_SYMBOL_STOP, "Stop", simple_cb, "stop");
    s_vis = ui_chip(r1, "Shown", simple_cb, "vis");

    lv_obj_t *r2 = ui_flex(s_tools, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(r2, LV_ALIGN_TOP_RIGHT, 0, 66);
    ui_btn(r2, LV_SYMBOL_UP, "To front", simple_cb, "front");
    ui_btn(r2, LV_SYMBOL_DOWN, "To back", simple_cb, "back");
    ui_btn(r2, LV_SYMBOL_EDIT, "Rename", rename_cb, NULL);
    lv_obj_t *rm = ui_btn(r2, LV_SYMBOL_TRASH, "Remove", remove_cb, NULL);
    lv_obj_set_style_text_color(rm, lv_color_hex(C_BAD), 0);

    lv_obj_t *r3 = ui_flex(s_tools, LV_FLEX_FLOW_ROW_WRAP, 8);
    lv_obj_set_width(r3, UI_W - 2 * VIEW_X);
    lv_obj_set_flex_align(r3, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_pos(r3, 0, 136);
    ui_label(r3, F_SMALL, C_MUTED, "PLACE");
    for (int i = 0; i < N_SPOTS; i++) ui_chip(r3, k_spots[i].txt, spot_cb, (void *)(intptr_t)i);

    lv_obj_t *r4 = ui_flex(s_tools, LV_FLEX_FLOW_ROW, 12);
    lv_obj_set_pos(r4, 0, 290);
    lv_obj_set_flex_align(r4, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_label(r4, F_SMALL, C_MUTED, "NUDGE 1 PX");
    static const char *const arrows[4] = { LV_SYMBOL_LEFT, LV_SYMBOL_RIGHT, LV_SYMBOL_UP, LV_SYMBOL_DOWN };
    for (int i = 0; i < 4; i++) ui_icon_btn(r4, arrows[i], 52, nudge_cb, (void *)(intptr_t)i);
    lv_obj_t *ol = ui_label(r4, F_SMALL, C_MUTED, "   OPACITY");
    (void)ol;
    s_op = ui_slider(r4, 360, 0, 100, opacity_cb, NULL);
}

void canvas_editor_open(void (*after)(void))
{
    if (!api_ready()) {
        ui_toast_err("Needs verpixeld's address (MORE \xE2\x86\x92 Servers)");
        return;
    }
    if (!s_ed) build();
    s_after = after;
    s_sel = -1;
    lv_obj_set_hidden(s_ed, false);
    lv_obj_move_foreground(s_ed);
    api_get("/api/layout/current", scene_cb, NULL);
    ed_load();
}
