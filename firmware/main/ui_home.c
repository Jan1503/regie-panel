// HOME: Home Assistant through verpixeld (/api/panel/home). Rooms (HA areas, by floor) as chips on top, the room's
// lights, switches, blinds, heating, locks and scenes as tiles. A tap switches (a lock asks first), a long press
// opens the sheet: brightness or position, temperature, on/off, and the favorite star.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "esp_timer.h"

#define TILE_W  206
#define TILE_H  132
#define CHIPS_H 56
#define FAV     "fav"
#define DOOR    "door"
#define SMOKE   "smoke"
#define DOOR_CAMS 2
#define DET_W   170     // detector tiles: six in a row
#define DET_H   136

static lv_obj_t *s_root, *s_chips, *s_name, *s_climate, *s_grid;
static lv_obj_t *s_sheet, *s_sheet_card;
static cJSON *s_areas, *s_tiles;       // the room list, the shown room's tiles
static char s_area[64] = "";           // the room shown ("" before the first list)
static uint32_t s_req, s_hash;
static int64_t s_quiet_until;          // no refresh while a change is on its way
static int s_tick;
static lv_obj_t *s_door_img[DOOR_CAMS];   // the Door view's cameras (live while it shows)
static int s_door_n, s_door_w, s_door_h;
static lv_obj_t *s_door_cfg;              // the Door view's button that chooses its cameras

// the sheet's entity
static struct {
    char id[96], kind[16], name[96];
    double target;
    lv_obj_t *value, *slider;
} s_sh;

static void load_area(const char *id);
static void close_sheet(void);

static uint32_t hash(const char *s)
{
    uint32_t h = 5381;
    while (s && *s) h = h * 33 + (uint8_t)*s++;
    return h;
}

// The picture: verpixeld's "icon" (a bulb for switches that are lights), else by kind.
static icon_id_t tile_icon(const cJSON *t)
{
    const char *ic = jstr(t, "icon"), *k = ic[0] ? ic : jstr(t, "kind");
    if (!strcmp(k, "bulb") || !strcmp(k, "light")) return IC_BULB;
    if (!strcmp(k, "cover")) return IC_BLIND;
    if (!strcmp(k, "climate")) return IC_THERMO;
    if (!strcmp(k, "lock")) return IC_LOCK;
    if (!strcmp(k, "fan")) return IC_FAN;
    if (!strcmp(k, "scene") || !strcmp(k, "script")) return IC_SPARKLE;
    return IC_PLUG;
}

// "On · 60 %", "Open 40 %", "Locked", "21.0 → 22.0 °C"
static void state_text(const cJSON *t, char *out, size_t cap)
{
    const char *k = jstr(t, "kind"), *st = jstr(t, "state"), *val = jstr(t, "value");
    int level = (int)jnum(t, "level", -1);
    bool on = jbool(t, "on", false);
    if (!jbool(t, "avail", true)) snprintf(out, cap, "Unavailable");
    else if (!strcmp(k, "scene") || !strcmp(k, "script")) snprintf(out, cap, "Tap to start");
    else if (!strcmp(k, "climate")) snprintf(out, cap, "%s%s%s", val[0] ? val : st, val[0] ? "  \xC2\xB7  " : "", val[0] ? st : "");
    else if (!strcmp(k, "lock")) snprintf(out, cap, "%s", !strcmp(st, "locked") ? "Locked" : !strcmp(st, "unlocked") ? "Unlocked" : st);
    else if (!strcmp(k, "cover")) {
        const char *w = !strcmp(st, "open") ? "Open" : !strcmp(st, "closed") ? "Closed" : !strcmp(st, "opening") ? "Opening"
                      : !strcmp(st, "closing") ? "Closing" : st;
        if (level >= 0 && strcmp(st, "closed")) snprintf(out, cap, "%s \xC2\xB7 %d %%", w, level);
        else snprintf(out, cap, "%s", w);
    } else if (on && level >= 0 && level < 100) snprintf(out, cap, "On \xC2\xB7 %d %%", level);
    else snprintf(out, cap, "%s", on ? "On" : "Off");
}

static cJSON *tile_of(const char *id)
{
    cJSON *t;
    cJSON_ArrayForEach(t, s_tiles) if (!strcmp(jstr(t, "id"), id)) return t;
    return NULL;
}

// ---- acting -------------------------------------------------------------------------------------

static void acted_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "Home Assistant did not answer");
    cJSON_Delete(o);
    // HA's new state reaches verpixeld within a moment; a little later the room is read again
    s_quiet_until = esp_timer_get_time() + 350000;
    s_tick = 10;   // read again two ticks from now
}

static void act(const char *id, const char *op, double value, bool has_value)
{
    cJSON *b = cJSON_CreateObject();
    cJSON_AddStringToObject(b, "id", id);
    cJSON_AddStringToObject(b, "op", op);
    if (has_value) cJSON_AddNumberToObject(b, "value", value);
    char *txt = cJSON_PrintUnformatted(b);
    cJSON_Delete(b);
    api_post("/api/panel/home/act", txt, acted_cb, NULL);
    free(txt);
    s_quiet_until = esp_timer_get_time() + 1500000;
}

// ---- the sheet (long press) -----------------------------------------------------------------------

static void sheet_btn_cb(lv_event_t *e)
{
    const char *op = lv_event_get_user_data(e);
    act(s_sh.id, op, 0, false);
    if (!strcmp(s_sh.kind, "lock") || !strcmp(s_sh.kind, "scene") || !strcmp(s_sh.kind, "script")) close_sheet();
}

static void sheet_slider_cb(lv_event_t *e)
{
    lv_obj_t *s = lv_event_get_target_obj(e);
    int v = lv_slider_get_value(s);
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_VALUE_CHANGED) lv_label_set_text_fmt(s_sh.value, "%d %%", v);
    if (c == LV_EVENT_RELEASED) act(s_sh.id, "level", v, true);
}

static void temp_cb(lv_event_t *e)
{
    int dir = (int)(intptr_t)lv_event_get_user_data(e);
    s_sh.target = round((s_sh.target + dir * 0.5) * 2) / 2;
    if (s_sh.target < 5) s_sh.target = 5;
    if (s_sh.target > 30) s_sh.target = 30;
    char t[24];
    snprintf(t, sizeof(t), "%.1f \xC2\xB0" "C", s_sh.target);
    lv_label_set_text(s_sh.value, t);
    act(s_sh.id, "temp", s_sh.target, true);
}

static void fav_done_cb(int st, char *body, size_t len, void *ctx)
{
    if (st != 200) ui_toast_err("Not saved");
    s_hash = 0;
    if (!strcmp(s_area, FAV)) load_area(FAV);
}

static void fav_cb(lv_event_t *e)
{
    lv_obj_t *chip = lv_event_get_target_obj(e);
    bool on = !ui_is_on(chip);
    ui_on(chip, on);
    ui_text(chip, on ? LV_SYMBOL_OK " Favorite" : "Add to favorites");
    char body[200];
    snprintf(body, sizeof(body), "{\"id\":\"%s\",\"on\":%s}", s_sh.id, on ? "true" : "false");
    api_post("/api/panel/home/fav", body, fav_done_cb, NULL);
}

static void close_cb(lv_event_t *e) { close_sheet(); }

static void backdrop_cb(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == s_sheet) close_sheet();
}

static void close_sheet(void)
{
    if (!s_sheet) return;
    lv_obj_delete(s_sheet);
    s_sheet = NULL;
    s_sh.value = s_sh.slider = NULL;
}

static void open_sheet(const cJSON *t)
{
    close_sheet();
    strlcpy(s_sh.id, jstr(t, "id"), sizeof(s_sh.id));
    strlcpy(s_sh.kind, jstr(t, "kind"), sizeof(s_sh.kind));
    strlcpy(s_sh.name, jstr(t, "name"), sizeof(s_sh.name));
    const char *k = s_sh.kind;

    s_sheet = ui_box(lv_layer_top());
    lv_obj_set_size(s_sheet, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_sheet, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_sheet, LV_OPA_60, 0);
    lv_obj_add_flag(s_sheet, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_sheet, backdrop_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *c = s_sheet_card = ui_card(s_sheet);
    lv_obj_set_size(c, 600, LV_SIZE_CONTENT);
    lv_obj_center(c);
    lv_obj_set_style_pad_all(c, 28, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(c, 22, 0);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *head = ui_flex(c, LV_FLEX_FLOW_ROW, 16);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *ic = lv_image_create(head);
    lv_image_set_src(ic, icon(tile_icon(t), 48));
    lv_obj_set_style_image_recolor(ic, lv_color_hex(jbool(t, "on", false) ? C_WARN : C_ACCENT), 0);
    lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, 0);
    lv_obj_t *nm = ui_label(head, F_TITLE, C_TEXT, s_sh.name);
    ui_dots(nm);
    lv_obj_set_width(nm, 470);

    char st[100];
    state_text(t, st, sizeof(st));
    s_sh.value = ui_label(c, F_BODY, C_MUTED, st);

    lv_obj_t *row = ui_flex(c, LV_FLEX_FLOW_ROW, 14);
    int level = (int)jnum(t, "level", -1);
    if (!strcmp(k, "light") || !strcmp(k, "fan") || (!strcmp(k, "cover") && level >= 0)) {
        lv_label_set_text_fmt(s_sh.value, "%d %%", level < 0 ? 0 : level);
        lv_obj_set_style_text_font(s_sh.value, F_H1, 0);
        lv_obj_set_style_text_color(s_sh.value, lv_color_hex(C_TEXT), 0);
        s_sh.slider = ui_slider(c, 520, !strcmp(k, "cover") ? 0 : 1, 100, sheet_slider_cb, NULL);
        lv_obj_set_height(s_sh.slider, 18);
        lv_slider_set_value(s_sh.slider, level < 1 ? 1 : level, LV_ANIM_OFF);
    }
    if (!strcmp(k, "cover")) {
        ui_btn(row, LV_SYMBOL_UP, "Open", sheet_btn_cb, "open");
        ui_btn(row, LV_SYMBOL_STOP, "Stop", sheet_btn_cb, "stop");
        ui_btn(row, LV_SYMBOL_DOWN, "Close", sheet_btn_cb, "close");
    } else if (!strcmp(k, "climate")) {
        const char *val = jstr(t, "value");
        const char *arrow = strstr(val, "\xE2\x86\x92");
        s_sh.target = arrow ? atof(arrow + 3) : 21;
        char tt[24];
        snprintf(tt, sizeof(tt), "%.1f \xC2\xB0" "C", s_sh.target);
        lv_label_set_text(s_sh.value, tt);
        lv_obj_set_style_text_font(s_sh.value, F_H1, 0);
        lv_obj_set_style_text_color(s_sh.value, lv_color_hex(C_TEXT), 0);
        ui_icon_btn(row, LV_SYMBOL_MINUS, 64, temp_cb, (void *)-1);
        ui_icon_btn(row, LV_SYMBOL_PLUS, 64, temp_cb, (void *)1);
        ui_btn(row, LV_SYMBOL_POWER, "On", sheet_btn_cb, "on");
        ui_btn(row, NULL, "Off", sheet_btn_cb, "off");
    } else if (!strcmp(k, "lock")) {
        ui_btn(row, NULL, "Lock", sheet_btn_cb, "off");
        lv_obj_t *u = ui_btn(row, NULL, "Unlock", sheet_btn_cb, "on");
        lv_obj_set_style_bg_color(u, lv_color_hex(C_WARN), 0);
        lv_obj_set_style_text_color(u, lv_color_hex(0x101010), 0);
    } else if (!strcmp(k, "scene") || !strcmp(k, "script")) {
        ui_btn(row, LV_SYMBOL_PLAY, "Start", sheet_btn_cb, "on");
    } else {
        ui_btn(row, LV_SYMBOL_POWER, "On", sheet_btn_cb, "on");
        ui_btn(row, NULL, "Off", sheet_btn_cb, "off");
    }

    lv_obj_t *foot = ui_flex(c, LV_FLEX_FLOW_ROW, 14);
    bool fav = jbool(t, "fav", false);
    lv_obj_t *f = ui_chip(foot, fav ? LV_SYMBOL_OK " Favorite" : "Add to favorites", fav_cb, NULL);
    ui_on(f, fav);
    ui_btn(foot, LV_SYMBOL_CLOSE, "Close", close_cb, NULL);
}

// ---- tiles --------------------------------------------------------------------------------------

static void tile_cb(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_current_target_obj(e);
    const char *id = lv_obj_get_name(b);
    cJSON *t = id ? tile_of(id) : NULL;
    if (!t) return;
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
        open_sheet(t);
        return;
    }
    const char *k = jstr(t, "kind");
    if (!jbool(t, "avail", true)) return;
    if (!strcmp(k, "lock")) {   // never on a single tap
        open_sheet(t);
        return;
    }
    if (!strcmp(k, "scene") || !strcmp(k, "script")) {
        act(id, "on", 0, false);
        ui_toast("%s", jstr(t, "name"));
        return;
    }
    act(id, "toggle", 0, false);
    ui_on(b, !ui_is_on(b));   // at once; the room is read again in a moment
}

static lv_obj_t *make_tile(const cJSON *t)
{
    const char *k = jstr(t, "kind");
    bool on = jbool(t, "on", false), avail = jbool(t, "avail", true);
    bool warm = tile_icon(t) == IC_BULB;   // lamps glow warm when on
    lv_obj_t *b = lv_button_create(s_grid);
    lv_obj_remove_style_all(b);
    lv_obj_set_size(b, TILE_W, TILE_H);
    lv_obj_set_style_radius(b, 18, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_BTN), LV_STATE_PRESSED);
    lv_obj_set_style_bg_color(b, lv_color_hex(warm ? 0x3a3020 : 0x14304a), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(b, 2, LV_STATE_CHECKED);
    lv_obj_set_style_border_color(b, lv_color_hex(warm ? C_WARN : C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_pad_all(b, 14, 0);
    if (!avail) lv_obj_set_style_opa(b, LV_OPA_50, 0);
    lv_obj_set_name(b, jstr(t, "id"));   // LVGL copies the name

    lv_obj_t *ic = lv_image_create(b);
    lv_image_set_src(ic, icon(tile_icon(t), 40));
    lv_obj_set_style_image_recolor(ic, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_image_recolor(ic, lv_color_hex(warm ? C_WARN : C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, 0);
    lv_obj_set_state_trickle(b, true);
    lv_obj_align(ic, LV_ALIGN_TOP_LEFT, 0, 0);

    if (jbool(t, "fav", false) && strcmp(s_area, FAV)) {
        lv_obj_t *star = lv_image_create(b);
        lv_image_set_src(star, icon(IC_STAR, 18));
        lv_obj_set_style_image_recolor(star, lv_color_hex(C_WARN), 0);
        lv_obj_set_style_image_recolor_opa(star, LV_OPA_COVER, 0);
        lv_obj_align(star, LV_ALIGN_TOP_RIGHT, 0, 0);
    }

    lv_obj_t *nm = ui_label(b, F_TILE, C_TEXT, jstr(t, "name"));
    lv_obj_set_width(nm, TILE_W - 28);
    lv_obj_set_height(nm, 44);
    ui_dots(nm);
    lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 46);

    char st[100];
    state_text(t, st, sizeof(st));
    lv_obj_t *sl = ui_label(b, F_TINY, C_MUTED, st);
    lv_obj_set_width(sl, TILE_W - 28);
    ui_dots(sl);
    lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);

    ui_on(b, on);
    lv_obj_add_event_cb(b, tile_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_add_event_cb(b, tile_cb, LV_EVENT_LONG_PRESSED, NULL);
    return b;
}

static void render(void)
{
    int32_t y = lv_obj_get_scroll_y(s_grid);
    lv_obj_clean(s_grid);
    int n = cJSON_GetArraySize(s_tiles);
    if (!n)
        ui_empty(s_grid, !strcmp(s_area, FAV) ? "No favorites yet. Hold a tile in a room and tap \"Add to favorites\"."
                                              : "Nothing to switch in this room.");
    cJSON *t;
    cJSON_ArrayForEach(t, s_tiles) make_tile(t);
    lv_obj_update_layout(s_grid);
    lv_obj_scroll_to_y(s_grid, y, LV_ANIM_OFF);
}

// ---- the door and the smoke detectors ---------------------------------------------------------------

static void ago_text(long secs, char *out, size_t cap)
{
    if (secs < 60) snprintf(out, cap, "%ld s ago", secs);
    else if (secs < 3600) snprintf(out, cap, "%ld min ago", secs / 60);
    else if (secs < 2 * 86400) snprintf(out, cap, "%ld h ago", secs / 3600);
    else snprintf(out, cap, "%ld days ago", secs / 86400);
}

// The Door view with one camera: the picture fills the page under the chips, the title, the last ring and the
// camera's name stand in a narrow column right of it. Everything else (rooms, two cameras) has the title row on top.
#define DOOR1_W 992     // 16:9, whole 16 px blocks for the hardware decoder
#define DOOR1_H 560
#define SIDE_X  (PAD + 4 + DOOR1_W + 16)

static void door_layout(int mode)   // 0: the usual rows, 1: one big camera, 2: the door with the title row
{
    lv_obj_set_hidden(s_door_cfg, mode == 0);
    lv_obj_set_style_pad_bottom(s_grid, mode == 1 ? 0 : 24, 0);
    if (mode == 1) {
        lv_obj_set_pos(s_grid, PAD + 4, CHIPS_H + 16);
        lv_obj_set_size(s_grid, DOOR1_W + 4, PAGE_H - CHIPS_H - 16);
        lv_obj_set_pos(s_name, SIDE_X, CHIPS_H + 12);
        lv_obj_set_width(s_climate, PAGE_W - SIDE_X - PAD);
        lv_label_set_long_mode(s_climate, LV_LABEL_LONG_WRAP);
        lv_obj_align(s_climate, LV_ALIGN_TOP_LEFT, SIDE_X, CHIPS_H + 60);
        lv_obj_align(s_door_cfg, LV_ALIGN_TOP_LEFT, SIDE_X, PAGE_H - 52 - 12);
        return;
    }
    lv_obj_set_pos(s_grid, PAD + 4, CHIPS_H + 66);
    lv_obj_set_size(s_grid, PAGE_W - 2 * PAD, PAGE_H - CHIPS_H - 70);
    lv_obj_set_pos(s_name, PAD + 4, CHIPS_H + 18);
    lv_obj_set_width(s_climate, LV_SIZE_CONTENT);
    lv_obj_align(s_climate, LV_ALIGN_TOP_RIGHT, mode == 2 ? -PAD - 4 - 52 - 16 : -PAD - 4, CHIPS_H + 22);
    lv_obj_align(s_door_cfg, LV_ALIGN_TOP_RIGHT, -PAD - 4, CHIPS_H + 10);
}

// choosing the door's cameras: the first, then an optional second (every camera HA has)
#define PICK_CAMS 32
static char s_pc_id[PICK_CAMS][80], s_pc_nm[PICK_CAMS][80];
static const char *s_pc_lbl[PICK_CAMS + 1], *s_pc_meta[PICK_CAMS + 1];
static int s_pc_n, s_pc_first, s_pc_on[2];

static void door_saved_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    bool ok = st == 200 && jbool(o, "success", false);
    cJSON_Delete(o);
    if (!ok) {
        ui_toast_err(st == 404 ? "Update verpixeld to set the door's cameras" : "verpixeld did not take the cameras");
        return;
    }
    ui_toast("Door cameras set");
    if (!strcmp(s_area, DOOR)) {
        s_hash = 0;
        load_area(DOOR);
    }
}

static void pick_second(int i)
{
    cJSON *o = cJSON_CreateObject(), *a = cJSON_AddArrayToObject(o, "cameras");
    cJSON_AddItemToArray(a, cJSON_CreateString(s_pc_id[s_pc_first]));
    if (i > 0 && i - 1 != s_pc_first) cJSON_AddItemToArray(a, cJSON_CreateString(s_pc_id[i - 1]));
    char *json = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    api_post("/api/panel/home/door/settings", json, door_saved_cb, NULL);
    free(json);
}

static void second_list(void *unused)
{
    s_pc_lbl[0] = "Only this one";
    s_pc_meta[0] = s_pc_nm[s_pc_first];
    for (int k = 0; k < s_pc_n; k++) {
        s_pc_lbl[k + 1] = s_pc_nm[k];
        s_pc_meta[k + 1] = s_pc_id[k];
    }
    ui_pick("Second door camera", s_pc_lbl, s_pc_meta, s_pc_n + 1, s_pc_on[1] + 1, pick_second);
}

static void pick_first(int i)
{
    s_pc_first = i;
    lv_async_call(second_list, NULL);   // the list is built again, not from inside its own button's event
}

static void cams_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        ui_toast_err(st == 404 ? "Update verpixeld to set the door's cameras" : "verpixeld did not answer");
        return;
    }
    s_pc_n = 0;
    s_pc_on[0] = s_pc_on[1] = -1;
    cJSON *c;
    cJSON_ArrayForEach(c, jget(o, "cameras")) {
        if (s_pc_n == PICK_CAMS) break;
        strlcpy(s_pc_id[s_pc_n], jstr(c, "id"), sizeof(s_pc_id[0]));
        strlcpy(s_pc_nm[s_pc_n], jstr(c, "name"), sizeof(s_pc_nm[0]));
        int k = 0;
        cJSON *ch;
        cJSON_ArrayForEach(ch, jget(o, "chosen")) {
            if (k < 2 && cJSON_IsString(ch) && !strcmp(ch->valuestring, s_pc_id[s_pc_n])) s_pc_on[k] = s_pc_n;
            k++;
        }
        s_pc_lbl[s_pc_n] = s_pc_nm[s_pc_n];
        s_pc_meta[s_pc_n] = s_pc_id[s_pc_n];
        s_pc_n++;
    }
    cJSON_Delete(o);
    if (!s_pc_n) {
        ui_toast_err("Home Assistant has no cameras");
        return;
    }
    ui_pick("Door camera", s_pc_lbl, s_pc_meta, s_pc_n, s_pc_on[0], pick_first);
}

static void door_cfg_cb(lv_event_t *e) { api_get("/api/panel/home/cameras", cams_cb, NULL); }

static void door_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(uintptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        lv_label_set_text(s_climate, st == 404 ? "Update verpixeld for the door" : "verpixeld did not answer");
        return;
    }
    long last = (long)jnum(o, "lastRing", 0), now = (long)jnum(o, "now", 0);
    char t[60] = "No ring yet";
    if (last > 0) {
        char a[30];
        ago_text(now - last, a, sizeof(a));
        snprintf(t, sizeof(t), "Last ring %s", a);
    }
    int n = cJSON_GetArraySize(jget(o, "cameras"));
    if (n == 1) {   // the side column: the ring, then the camera's name
        char t2[200];
        snprintf(t2, sizeof(t2), "%s\n\n%s", t, jstr(cJSON_GetArrayItem(jget(o, "cameras"), 0), "name"));
        lv_label_set_text(s_climate, t2);
    } else {
        lv_label_set_text(s_climate, t);
    }
    // the time moves on; only the cameras decide whether the view is built again
    char *cams = cJSON_PrintUnformatted(jget(o, "cameras"));
    uint32_t h = hash(cams);
    free(cams);
    if (h == s_hash) {
        cJSON_Delete(o);
        return;
    }
    s_hash = h;
    lv_obj_clean(s_grid);
    s_door_n = 0;
    door_layout(n == 1 ? 1 : 2);
    if (!n) ui_empty(s_grid, "No door camera known (a HA doorbell's camera, or set them in verpixeld).");
    if (n == 1) {
        s_door_w = DOOR1_W;
        s_door_h = DOOR1_H;
    } else {
        s_door_w = (PAGE_W - 2 * PAD - 8 - 18) / 2 / 16 * 16;
        s_door_h = s_door_w * 9 / 16 / 16 * 16;
    }
    cJSON *c;
    cJSON_ArrayForEach(c, jget(o, "cameras")) {
        if (s_door_n == DOOR_CAMS) break;
        lv_obj_t *col = ui_flex(s_grid, LV_FLEX_FLOW_COLUMN, 8);
        lv_obj_t *pic = ui_pic(col, s_door_w, s_door_h, icon(IC_CAMERA, 72));
        if (n > 1) ui_label(col, F_SMALL, C_MUTED, jstr(c, "name"));
        s_door_img[s_door_n++] = ui_pic_img(pic);
    }
    cJSON_Delete(o);
}

static void door_frames(void)
{
    for (int i = 0; i < s_door_n; i++) {
        if (!s_door_img[i] || img_busy(s_door_img[i])) continue;
        char path[80], url[200];
        snprintf(path, sizeof(path), "/api/panel/home/door.jpg?i=%d&w=%d&h=%d", i, s_door_w, s_door_h);
        if (api_url(path, url, sizeof(url))) img_set(s_door_img[i], url, s_door_w, s_door_h, IMG_DIRECT | IMG_FRESH);
    }
}

static void detectors_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(uintptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        lv_label_set_text(s_climate, st == 404 ? "Update verpixeld for the detectors" : "verpixeld did not answer");
        return;
    }
    cJSON *list = jget(o, "detectors"), *d;
    int n = cJSON_GetArraySize(list), alarms = 0, issues = 0;
    cJSON_ArrayForEach(d, list) {
        if (jbool(d, "alarm", false)) alarms++;
        else if (jstr(d, "notes")[0] || !jbool(d, "avail", true) ||
                 (jnum(d, "battery", -1) >= 0 && jnum(d, "battery", -1) < 20)) issues++;
    }
    char sum[80];
    if (alarms) snprintf(sum, sizeof(sum), "%d alarm%s!", alarms, alarms == 1 ? "" : "s");
    else if (issues) snprintf(sum, sizeof(sum), "%d of %d need a look", issues, n);
    else snprintf(sum, sizeof(sum), n ? "All %d clear" : "", n);
    lv_label_set_text(s_climate, sum);
    lv_obj_set_style_text_color(s_climate, lv_color_hex(alarms ? C_BAD : issues ? C_WARN : C_GOOD), 0);
    uint32_t h = hash(body);
    if (h == s_hash) {
        cJSON_Delete(o);
        return;
    }
    s_hash = h;
    int32_t y = lv_obj_get_scroll_y(s_grid);
    lv_obj_clean(s_grid);
    if (!n) ui_empty(s_grid, "No smoke detectors in Home Assistant.");
    cJSON_ArrayForEach(d, list) {
        bool alarm = jbool(d, "alarm", false), avail = jbool(d, "avail", true);
        int bat = (int)jnum(d, "battery", -1);
        const char *notes = jstr(d, "notes"), *room = jstr(d, "room");
        // a tile: flame and battery on top, the room, the state under it (6 in a row, a button so the grid scrolls)
        uint32_t col = alarm ? C_BAD : !avail ? C_MUTED : notes[0] ? C_WARN : C_GOOD;
        lv_obj_t *r = lv_button_create(s_grid);
        lv_obj_remove_style_all(r);
        lv_obj_set_size(r, DET_W, DET_H);
        lv_obj_set_style_radius(r, 18, 0);
        lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(r, lv_color_hex(alarm ? 0x5a1010 : C_CARD), 0);
        lv_obj_set_style_border_width(r, alarm ? 2 : 0, 0);
        lv_obj_set_style_border_color(r, lv_color_hex(C_BAD), 0);
        lv_obj_set_style_pad_all(r, 14, 0);
        lv_obj_t *ic = lv_image_create(r);
        lv_image_set_src(ic, icon(IC_FLAME, 30));
        lv_obj_set_style_image_recolor(ic, lv_color_hex(col), 0);
        lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, 0);
        lv_obj_align(ic, LV_ALIGN_TOP_LEFT, 0, 0);
        if (bat >= 0) {
            lv_obj_t *bt = ui_label(r, F_TINY, bat < 20 ? C_WARN : C_MUTED, "");
            lv_label_set_text_fmt(bt, "%d %%", bat);
            lv_obj_align(bt, LV_ALIGN_TOP_RIGHT, 0, 0);
            lv_obj_t *bar = lv_bar_create(r);
            lv_obj_remove_style_all(bar);
            lv_obj_set_size(bar, 44, 6);
            lv_obj_set_style_radius(bar, 3, 0);
            lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(bar, lv_color_hex(C_LINE), 0);
            lv_obj_set_style_radius(bar, 3, LV_PART_INDICATOR);
            lv_obj_set_style_bg_opa(bar, LV_OPA_COVER, LV_PART_INDICATOR);
            lv_obj_set_style_bg_color(bar, lv_color_hex(bat < 20 ? C_WARN : C_GOOD), LV_PART_INDICATOR);
            lv_bar_set_range(bar, 0, 100);
            lv_bar_set_value(bar, bat, LV_ANIM_OFF);
            lv_obj_align(bar, LV_ALIGN_TOP_RIGHT, 0, 22);
        }
        lv_obj_t *nm = ui_label(r, F_TILE, C_TEXT, room[0] ? room : "No room");
        lv_obj_set_width(nm, DET_W - 28);
        ui_dots(nm);
        // two lines: where a detector hangs must be readable at once ("Basement - Office - Hall")
        int32_t two = 2 * lv_font_get_line_height(F_TILE) + lv_obj_get_style_text_line_space(nm, LV_PART_MAIN);
        lv_obj_set_style_max_height(nm, two, 0);
        lv_obj_set_height(nm, two);
        lv_obj_align(nm, LV_ALIGN_TOP_LEFT, 0, 40);
        char st[120];
        snprintf(st, sizeof(st), "%s", alarm ? "SMOKE!" : !avail ? "Unavailable" : notes[0] ? notes : "Clear");
        lv_obj_t *sl = ui_label(r, alarm ? F_BODYB : F_SMALL, col, st);
        lv_obj_set_width(sl, DET_W - 28);
        ui_dots(sl);
        lv_obj_align(sl, LV_ALIGN_BOTTOM_LEFT, 0, 2);
    }
    lv_obj_update_layout(s_grid);
    lv_obj_scroll_to_y(s_grid, y, LV_ANIM_OFF);
    cJSON_Delete(o);
}

// ---- loading ------------------------------------------------------------------------------------

static void mark_chips(void)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(s_chips); i++) {
        lv_obj_t *c = lv_obj_get_child(s_chips, i);
        const char *nm = lv_obj_get_name(c);
        if (nm) ui_on(c, !strcmp(nm, s_area));
    }
}

static void area_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(uintptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    if (st != 200 || !o || jfail(o)) {
        cJSON_Delete(o);
        if (st != 200) lv_label_set_text(s_climate, "verpixeld did not answer");
        return;
    }
    uint32_t h = hash(body);
    lv_label_set_text(s_name, jstr(o, "name"));
    lv_label_set_text(s_climate, jstr(o, "climate"));
    if (h == s_hash) {   // nothing changed: no new tiles (no flicker, the scroll stays)
        cJSON_Delete(o);
        return;
    }
    s_hash = h;
    cJSON_Delete(s_tiles);
    s_tiles = cJSON_DetachItemFromObject(o, "tiles");
    if (!s_tiles) s_tiles = cJSON_CreateArray();
    cJSON_Delete(o);
    render();
}

static void load_area(const char *id)
{
    if (strcmp(id, s_area)) {
        strlcpy(s_area, id, sizeof(s_area));
        s_hash = 0;
        s_door_n = 0;
        door_layout(strcmp(id, DOOR) ? 0 : 2);
        lv_obj_set_style_text_color(s_climate, lv_color_hex(C_MUTED), 0);
        lv_obj_clean(s_grid);
        ui_empty(s_grid, "Loading\xE2\x80\xA6");
        lv_obj_scroll_to_y(s_grid, 0, LV_ANIM_OFF);
        mark_chips();
    }
    if (!strcmp(id, DOOR)) {
        lv_label_set_text(s_name, "Door");
        api_get("/api/panel/home/door", door_cb, (void *)(uintptr_t)++s_req);
        return;
    }
    if (!strcmp(id, SMOKE)) {
        lv_label_set_text(s_name, "Smoke detectors");
        api_get("/api/panel/home/detectors", detectors_cb, (void *)(uintptr_t)++s_req);
        return;
    }
    char e[96], path[160];
    snprintf(path, sizeof(path), "/api/panel/home/area?id=%s", api_esc(id, e, sizeof(e)));
    api_get(path, area_cb, (void *)(uintptr_t)++s_req);
}

static void chip_cb(lv_event_t *e)
{
    const char *id = lv_obj_get_name(lv_event_get_current_target_obj(e));
    if (id) load_area(id);
}

static void areas_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        lv_label_set_text(s_name, "Home");
        lv_label_set_text(s_climate, st == 404 ? "This verpixeld has no Home yet (update it)" : "verpixeld did not answer");
        return;
    }
    char *now = cJSON_PrintUnformatted(jget(o, "areas"));
    char *was = s_areas ? cJSON_PrintUnformatted(s_areas) : NULL;
    bool same = now && was && !strcmp(now, was);
    free(now);
    free(was);
    bool connected = jbool(o, "connected", false);
    int favs = (int)jnum(o, "favorites", 0);
    if (!same) {
        cJSON_Delete(s_areas);
        s_areas = cJSON_DetachItemFromObject(o, "areas");
        lv_obj_clean(s_chips);
        lv_obj_t *f = ui_chip(s_chips, LV_SYMBOL_HOME " Favorites", chip_cb, NULL);
        lv_obj_set_name(f, FAV);
        lv_obj_set_name(ui_chip(s_chips, LV_SYMBOL_BELL " Door", chip_cb, NULL), DOOR);
        lv_obj_set_name(ui_chip(s_chips, LV_SYMBOL_WARNING " Detectors", chip_cb, NULL), SMOKE);
        const char *floor = NULL;
        cJSON *a;
        cJSON_ArrayForEach(a, s_areas) {
            const char *fl = jstr(a, "floor");
            if (fl[0] && (!floor || strcmp(fl, floor))) {
                lv_obj_t *l = ui_label(s_chips, F_TINY, C_MUTED, fl);
                lv_obj_set_style_pad_left(l, 8, 0);
            }
            floor = fl;
            lv_obj_t *c = ui_chip(s_chips, jstr(a, "name"), chip_cb, NULL);
            lv_obj_set_name(c, jstr(a, "id"));
        }
    }
    cJSON_Delete(o);
    if (!connected) {
        lv_label_set_text(s_name, "Home");
        lv_label_set_text(s_climate, "Home Assistant is not connected in verpixeld");
        return;
    }
    if (!s_area[0]) {
        cJSON *first = cJSON_GetArrayItem(s_areas, 0);
        load_area(favs > 0 || !first ? FAV : jstr(first, "id"));
    } else {
        mark_chips();
        load_area(s_area);
    }
}

static void load(void)
{
    if (!api_ready()) {
        lv_label_set_text(s_name, "Home");
        lv_label_set_text(s_climate, "Waiting for verpixeld\xE2\x80\xA6");
        return;
    }
    api_get("/api/panel/home", areas_cb, NULL);
}

// ---- page ---------------------------------------------------------------------------------------

static void build(lv_obj_t *root)
{
    s_root = root;
    s_tiles = cJSON_CreateArray();
    s_chips = ui_scroll(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_size(s_chips, PAGE_W - 2 * PAD, CHIPS_H);
    lv_obj_set_pos(s_chips, PAD, 6);
    lv_obj_set_scroll_dir(s_chips, LV_DIR_HOR);
    lv_obj_set_flex_align(s_chips, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_bottom(s_chips, 0, 0);

    s_name = ui_label(root, F_TITLE, C_TEXT, "Home");
    lv_obj_set_pos(s_name, PAD + 4, CHIPS_H + 18);
    s_climate = ui_label(root, F_BODY, C_MUTED, "");
    lv_obj_align(s_climate, LV_ALIGN_TOP_RIGHT, -PAD - 4, CHIPS_H + 22);

    s_grid = ui_grid(root, PAGE_W - 2 * PAD, PAGE_H - CHIPS_H - 70);
    lv_obj_set_pos(s_grid, PAD + 4, CHIPS_H + 66);

    s_door_cfg = ui_icon_btn(root, LV_SYMBOL_SETTINGS, 52, door_cfg_cb, NULL);
    lv_obj_set_hidden(s_door_cfg, true);
}

static void show(void)
{
    s_tick = 0;
    load();
}

static void hide(void) { close_sheet(); }

static void tick(void)
{
    // the room every 3 s (switched elsewhere, a lamp's timer), the room list every minute
    if (!api_ready() || esp_timer_get_time() < s_quiet_until) return;
    if (!strcmp(s_area, DOOR)) door_frames();   // live, one picture after the other
    if (!s_areas && s_tick % 4 == 0) {   // verpixeld became known after the page showed
        ++s_tick;
        load();
        return;
    }
    if (++s_tick % 240 == 0) load();
    else if (s_tick % 12 == 0 && s_area[0] && !(s_sh.slider && lv_obj_has_state(s_sh.slider, LV_STATE_PRESSED)))
        load_area(s_area);
}

const page_def_t PAGE_HOME = {
    .name = "Home", .ic = IC_HOME, .build = build, .show = show, .hide = hide, .tick = tick,
};
