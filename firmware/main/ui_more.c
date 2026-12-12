// MORE: settings and the rest, in sections on the left:
//   Alarm & sleep   the alarm (time wheels, days, station, volume, fade, try it), sleep timer
//   Speakers        which panels play verpixeld's sound; A/V sync while this panel is one of them
//   Screen          brightness, turned by 180 degrees, screensaver (after, style, spectrum), weather place
//   Wi-Fi           networks around, connect with the password, forget
//   Servers         verpixeld's and go2rtc's address, the panel's name
//   verpixeld       the server's state (uptime, frame rate, wall size), the panels it knows, restart rendering
//   About           versions, addresses, memory, audio
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "host.h"
#include "img.h"
#include "audio.h"
#include "net.h"
#include "status.h"
#include "display.h"
#include "settings.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_app_desc.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#define NAV_W 212
enum { S_ALARM, S_SPEAKERS, S_SCREEN, S_WIFI, S_NET, S_VPX, S_ABOUT, S_COUNT };
static const char *const k_secs[S_COUNT] = { "Alarm", "Speakers", "Screen", "Wi-Fi", "Servers", "verpixeld", "About" };
static const char *const k_syms[S_COUNT] = { LV_SYMBOL_BELL, LV_SYMBOL_VOLUME_MAX, LV_SYMBOL_IMAGE, LV_SYMBOL_WIFI,
                                             LV_SYMBOL_SHUFFLE, LV_SYMBOL_DRIVE, LV_SYMBOL_LIST };

static lv_obj_t *s_nav[S_COUNT], *s_sec[S_COUNT];
static int s_cur = S_ALARM;
static int s_w;   // section width

// ---- helpers ------------------------------------------------------------------------------------

// A card row: text on the left, a flex box on the right for the controls (returned).
static lv_obj_t *row(lv_obj_t *p, const char *txt, lv_obj_t **label)
{
    lv_obj_t *r = ui_card(p);
    lv_obj_set_size(r, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_min_height(r, 70, 0);   // Screen's eight rows fit without scrolling
    lv_obj_set_style_pad_ver(r, 10, 0);
    lv_obj_set_style_pad_hor(r, 20, 0);
    lv_obj_t *l = ui_label(r, F_BODY, C_TEXT, txt);
    lv_obj_align(l, LV_ALIGN_LEFT_MID, 0, 0);
    if (label) *label = l;
    lv_obj_t *box = ui_flex(r, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(box, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_flex_align(box, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    return box;
}

static lv_obj_t *hint(lv_obj_t *p, const char *txt)
{
    lv_obj_t *l = ui_label(p, F_SMALL, C_MUTED, txt);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_pad_hor(l, 6, 0);
    return l;
}

static void ok_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st < 200 || st >= 300 || fail) ui_toast_err("%s", fail ? fail : "verpixeld said no");
    else if (ctx) ui_toast("%s", (const char *)ctx);
    cJSON_Delete(o);
}

static void key_cb(lv_event_t *e) { ui_key((int)(intptr_t)lv_event_get_user_data(e), 0); }

// ==== Alarm & sleep ==============================================================================

static lv_obj_t *s_al_on, *s_al_time, *s_al_h, *s_al_m, *s_al_days[7], *s_al_station, *s_al_vol, *s_al_vol_lbl;
static lv_obj_t *s_al_fade[5], *s_al_msg, *s_al_enabled, *s_al_box, *s_al_need, *s_sleep;
static cJSON *s_al_entry, *s_al_stations;
static int s_al_dayset = 0x1F, s_al_fade_min = 5, s_al_wait;
static const int k_fades[5] = { 0, 2, 5, 10, 15 };
static const char *const k_days[7] = { "Mo", "Tu", "We", "Th", "Fr", "Sa", "Su" };

static void al_render_days(void)
{
    for (int i = 0; i < 7; i++) ui_on(s_al_days[i], s_al_dayset & (1 << i));
    lv_label_set_text(s_al_msg, s_al_dayset == 0 ? "Once, at the next time" : s_al_dayset == 0x7F ? "Every day"
                               : s_al_dayset == 0x1F ? "On weekdays" : s_al_dayset == 0x60 ? "At the weekend" : " ");
}

static void al_day_cb(lv_event_t *e)
{
    s_al_dayset ^= 1 << (int)(intptr_t)lv_event_get_user_data(e);
    al_render_days();
}

static void al_fade_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    s_al_fade_min = k_fades[i];
    for (int k = 0; k < 5; k++) ui_on(s_al_fade[k], k == i);
}

static void al_vol_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_VALUE_CHANGED)
        lv_label_set_text_fmt(s_al_vol_lbl, "%d %%", (int)lv_slider_get_value(s_al_vol));
}

static void al_enabled_cb(lv_event_t *e)
{
    bool on = !ui_is_on(s_al_enabled);
    ui_on(s_al_enabled, on);
    ui_text(s_al_enabled, on ? LV_SYMBOL_BELL " On" : LV_SYMBOL_BELL " Off");
}

static void al_fill(void)
{
    cJSON *e = s_al_entry;
    s_al_dayset = (int)jnum(e, "days", 0x1F);
    lv_roller_set_selected(s_al_h, (int)jnum(e, "hour", 7), LV_ANIM_OFF);
    lv_roller_set_selected(s_al_m, (int)jnum(e, "minute", 0), LV_ANIM_OFF);
    int vol = (int)jnum(e, "volume", 40);
    lv_slider_set_value(s_al_vol, vol, LV_ANIM_OFF);
    lv_label_set_text_fmt(s_al_vol_lbl, "%d %%", vol);
    int fade = (int)jnum(e, "fadeMinutes", 5), fi = 2;
    for (int k = 0; k < 5; k++) if (k_fades[k] == fade) fi = k;
    s_al_fade_min = k_fades[fi];
    for (int k = 0; k < 5; k++) ui_on(s_al_fade[k], k == fi);
    bool en = jbool(e, "enabled", true);
    ui_on(s_al_enabled, en);
    ui_text(s_al_enabled, en ? LV_SYMBOL_BELL " On" : LV_SYMBOL_BELL " Off");
    // stations: "Last station" first
    const size_t cap = 12288;
    char *opts = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
    if (opts) {
        size_t o = snprintf(opts, cap, "Last station");
        int sel = 0, i = 1;
        const char *want = jstr(e, "stationId");
        cJSON *s;
        cJSON_ArrayForEach(s, s_al_stations) {
            if (o + 100 >= cap) break;
            o += snprintf(opts + o, cap - o, "\n%.90s", jstr(s, "name"));
            if (want[0] && !strcmp(jstr(s, "id"), want)) sel = i;
            i++;
        }
        lv_dropdown_set_options(s_al_station, opts);
        lv_dropdown_set_selected(s_al_station, sel);
        free(opts);
    }
    al_render_days();
}

static void al_got(void)
{
    if (--s_al_wait > 0) return;
    if (!s_al_entry) {
        s_al_entry = cJSON_CreateObject();
        cJSON_AddBoolToObject(s_al_entry, "enabled", true);
        cJSON_AddNumberToObject(s_al_entry, "hour", 7);
        cJSON_AddNumberToObject(s_al_entry, "minute", 0);
        cJSON_AddNumberToObject(s_al_entry, "days", 0x1F);
        cJSON_AddStringToObject(s_al_entry, "stationId", "");
        cJSON_AddNumberToObject(s_al_entry, "volume", 40);
        cJSON_AddNumberToObject(s_al_entry, "fadeMinutes", 5);
    }
    al_fill();
    lv_obj_set_hidden(s_al_box, false);
    lv_obj_set_hidden(s_al_need, true);
}

static void al_alarms_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON_Delete(s_al_entry);
    s_al_entry = NULL;
    cJSON *a = cJSON_GetArrayItem(jget(o, "alarms"), 0);
    if (a) s_al_entry = cJSON_Duplicate(a, true);
    cJSON_Delete(o);
    al_got();
}

static void al_stations_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON_Delete(s_al_stations);
    s_al_stations = o ? cJSON_DetachItemFromObject(o, "stations") : NULL;
    cJSON_Delete(o);
    al_got();
}

static void al_load(void)
{
    bool api = api_ready();
    lv_obj_set_hidden(s_al_need, api);
    if (!api) {
        lv_obj_set_hidden(s_al_box, true);
        return;
    }
    s_al_wait = 2;
    api_get("/api/alarms", al_alarms_cb, NULL);
    api_get("/api/radio/stations", al_stations_cb, NULL);
}

static void set_num(cJSON *o, const char *k, double v)
{
    cJSON_DeleteItemFromObject(o, k);
    cJSON_AddNumberToObject(o, k, v);
}

static cJSON *al_collect(void)
{
    cJSON *e = s_al_entry ? cJSON_Duplicate(s_al_entry, true) : cJSON_CreateObject();
    cJSON_DeleteItemFromObject(e, "next");
    cJSON_DeleteItemFromObject(e, "enabled");
    cJSON_AddBoolToObject(e, "enabled", ui_is_on(s_al_enabled));
    set_num(e, "hour", lv_roller_get_selected(s_al_h));
    set_num(e, "minute", lv_roller_get_selected(s_al_m));
    set_num(e, "days", s_al_dayset);
    set_num(e, "volume", lv_slider_get_value(s_al_vol));
    set_num(e, "fadeMinutes", s_al_fade_min);
    int sel = lv_dropdown_get_selected(s_al_station);
    cJSON *s = sel > 0 ? cJSON_GetArrayItem(s_al_stations, sel - 1) : NULL;
    cJSON_DeleteItemFromObject(e, "stationId");
    cJSON_AddStringToObject(e, "stationId", s ? jstr(s, "id") : "");
    return e;
}

static void al_saved_cb(int st, char *body, size_t len, void *ctx)
{
    bool test = ctx != NULL;
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        ui_toast_err("The alarm was not saved");
        cJSON_Delete(o);
        return;
    }
    cJSON *a = jget(o, "alarm");
    if (a) {
        cJSON_Delete(s_al_entry);
        s_al_entry = cJSON_Duplicate(a, true);
    }
    cJSON *e = s_al_entry;
    if (test) {
        char esc[80], path[140];
        snprintf(path, sizeof(path), "/api/alarms/%s/test", api_esc(jstr(e, "id"), esc, sizeof(esc)));
        api_post(path, NULL, ok_cb, "The alarm plays now; Stop on PLAY ends it.");
    } else if (jbool(e, "enabled", true)) {
        ui_toast("Alarm at %02d:%02d", (int)jnum(e, "hour", 0), (int)jnum(e, "minute", 0));
    } else {
        ui_toast("Alarm off");
    }
    cJSON_Delete(o);
}

static void al_save(bool test)
{
    cJSON *e = al_collect();
    char *body = cJSON_PrintUnformatted(e);
    cJSON_Delete(e);
    api_post("/api/alarms", body, al_saved_cb, test ? (void *)1 : NULL);
    free(body);
}

static void al_save_cb(lv_event_t *e) { al_save(false); }
static void al_test_cb(lv_event_t *e) { al_save(true); }

static void sync_cb(lv_event_t *e)
{
    int d = (int)(intptr_t)lv_event_get_user_data(e);
    host_lock();
    int ms = g_host.sync_ms + d;
    host_unlock();
    if (ms < -2000) ms = -2000;
    if (ms > 2000) ms = 2000;
    ui_key(KEY_SYNC, ms + 2000);
}

static lv_obj_t *roller(lv_obj_t *p, int count)
{
    char opts[60 * 3 + 1] = "";   // up to 60 entries (minutes)
    size_t o = 0;
    for (int i = 0; i < count && i < 60; i++) o += snprintf(opts + o, sizeof(opts) - o, i ? "\n%02d" : "%02d", i);
    lv_obj_t *r = lv_roller_create(p);
    lv_roller_set_options(r, opts, LV_ROLLER_MODE_INFINITE);
    lv_obj_set_style_text_font(r, F_H1, 0);
    lv_obj_set_style_text_font(r, F_H1, LV_PART_SELECTED);
    lv_obj_set_style_text_line_space(r, 22, 0);
    lv_roller_set_visible_row_count(r, 3);
    lv_obj_set_width(r, 120);
    lv_obj_set_style_bg_color(r, lv_color_hex(C_CARD2), 0);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(r, lv_color_hex(C_MUTED), 0);
    lv_obj_set_style_text_align(r, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_border_width(r, 0, 0);
    lv_obj_set_style_radius(r, 16, 0);
    lv_obj_set_style_bg_color(r, lv_color_hex(C_ACCENT), LV_PART_SELECTED);
    lv_obj_set_style_bg_grad_color(r, lv_color_hex(C_ACCENT2), LV_PART_SELECTED);
    lv_obj_set_style_bg_grad_dir(r, LV_GRAD_DIR_HOR, LV_PART_SELECTED);
    lv_obj_set_style_bg_opa(r, LV_OPA_COVER, LV_PART_SELECTED);
    lv_obj_set_style_text_color(r, lv_color_hex(C_TEXT), LV_PART_SELECTED);
    return r;
}

static void build_alarm(lv_obj_t *p)
{
    lv_obj_t *b = row(p, "Alarm", NULL);
    s_al_time = ui_label(b, F_TITLE, C_TEXT, "--:--");
    s_al_on = ui_chip(b, "Off", key_cb, (void *)KEY_ALARM);
    b = row(p, "Sleep timer", NULL);
    s_sleep = ui_chip(b, "Off", key_cb, (void *)KEY_SLEEP);
    hint(p, "Sleep steps through off, 15, 30, 60 and 90 minutes.");

    ui_section(p, "ALARM TIME, DAYS AND STATION");
    s_al_need = hint(p, "Setting the alarm needs verpixeld's address (Servers).");
    // the alarm window, in place (the screen is big enough)
    s_al_box = ui_card(p);
    lv_obj_set_size(s_al_box, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(s_al_box, 20, 0);
    lv_obj_t *wheels = ui_flex(s_al_box, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_pos(wheels, 0, 0);
    lv_obj_set_flex_align(wheels, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_al_h = roller(wheels, 24);
    ui_label(wheels, F_H1, C_TEXT, ":");
    s_al_m = roller(wheels, 60);
    const int sx = 300;
    lv_obj_t *side = ui_flex(s_al_box, LV_FLEX_FLOW_COLUMN, 14);
    lv_obj_set_pos(side, sx, 0);
    lv_obj_set_width(side, s_w - sx - 40);
    lv_obj_t *days = ui_flex(side, LV_FLEX_FLOW_ROW, 6);
    lv_obj_set_flex_align(days, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    for (int i = 0; i < 7; i++) s_al_days[i] = ui_chip(days, k_days[i], al_day_cb, (void *)(intptr_t)i);
    s_al_msg = ui_label(side, F_SMALL, C_MUTED, " ");
    s_al_station = lv_dropdown_create(side);
    lv_obj_set_width(s_al_station, LV_PCT(100));
    lv_obj_set_style_text_font(s_al_station, F_BODY, 0);
    lv_obj_set_style_bg_color(s_al_station, lv_color_hex(C_BTN), 0);
    lv_obj_set_style_text_color(s_al_station, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_width(s_al_station, 0, 0);
    lv_obj_set_style_radius(s_al_station, 14, 0);
    lv_obj_set_style_pad_all(s_al_station, 14, 0);
    lv_obj_t *list = lv_dropdown_get_list(s_al_station);
    lv_obj_set_style_text_font(list, F_BODY, 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(C_CARD2), 0);
    lv_obj_set_style_text_color(list, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_color(list, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_max_height(list, 380, 0);
    lv_obj_set_style_bg_color(list, lv_color_hex(C_ACCENT), LV_PART_SELECTED | LV_STATE_CHECKED);
    lv_obj_t *vr = ui_flex(side, LV_FLEX_FLOW_ROW, 14);
    lv_obj_set_flex_align(vr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_label(vr, &lv_font_montserrat_24, C_MUTED, LV_SYMBOL_VOLUME_MID);
    s_al_vol = ui_slider(vr, s_w - sx - 200, 5, 100, al_vol_cb, NULL);
    s_al_vol_lbl = ui_label(vr, F_BODYB, C_TEXT, "40 %");
    lv_obj_t *fr = ui_flex(side, LV_FLEX_FLOW_ROW, 6);
    lv_obj_set_flex_align(fr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_label(fr, F_SMALL, C_MUTED, "Fade in");
    for (int i = 0; i < 5; i++) {
        char t2[12];
        if (k_fades[i]) snprintf(t2, sizeof(t2), "%d min", k_fades[i]);
        else strcpy(t2, "none");
        s_al_fade[i] = ui_chip(fr, t2, al_fade_cb, (void *)(intptr_t)i);
    }
    lv_obj_t *act = ui_flex(side, LV_FLEX_FLOW_ROW, 10);
    s_al_enabled = ui_chip(act, LV_SYMBOL_BELL " On", al_enabled_cb, NULL);
    ui_btn(act, LV_SYMBOL_PLAY, "Try it", al_test_cb, NULL);
    lv_obj_t *save = ui_btn(act, LV_SYMBOL_OK, "Save", al_save_cb, NULL);
    ui_gradient(save);
    lv_obj_set_hidden(s_al_box, true);
}

static void update_alarm(void)
{
    host_lock();
    int flags = g_host.flags, am = g_host.alarm_minute, sl = g_host.sleep_min;
    host_unlock();
    bool on = flags & HF_ALARM;
    ui_on(s_al_on, on);
    ui_text(s_al_on, on ? "On" : "Off");
    if (am >= 0 && am < 1440) lv_label_set_text_fmt(s_al_time, "%02d:%02d", am / 60, am % 60);
    else lv_label_set_text(s_al_time, "--:--");
    char t[24];
    if (sl > 0) snprintf(t, sizeof(t), "%d min", sl);
    else strcpy(t, "Off");
    ui_text(s_sleep, t);
    ui_on(s_sleep, sl > 0);
}

// ==== Speakers ===================================================================================

static lv_obj_t *s_spk, *s_sync_box, *s_sync;
static cJSON *s_spk_list;

static void update_sync(void)
{
    host_lock();
    int sy = g_host.sync_ms;
    host_unlock();
    lv_label_set_text_fmt(s_sync, "%s%d ms", sy > 0 ? "+" : "", sy);
}

// this panel in verpixeld's list: by its address, else by its name
static bool spk_is_me(const cJSON *p)
{
    const char *host = jstr(p, "host"), *name = jstr(p, "name");
    const char *w = wifi_ip(), *e = net_ip();
    return (w[0] && !strcmp(host, w)) || (e[0] && !strcmp(host, e)) || !strcmp(host, settings_name())
           || (name[0] && !strcmp(name, settings_name()));
}

static void spk_load(void);

static void spk_set_cb(int st, char *body, size_t len, void *ctx)
{
    if (st < 200 || st >= 300) ui_toast_err("Not changed");
    spk_load();
}

static void spk_toggle_cb(lv_event_t *e)
{
    cJSON *p = cJSON_GetArrayItem(s_spk_list, (int)(intptr_t)lv_event_get_user_data(e));
    if (!p) return;
    char esc[120], path[200];
    snprintf(path, sizeof(path), "/api/audio/pixtone/panels/%s?audio=%s", api_esc(jstr(p, "host"), esc, sizeof(esc)),
             jbool(p, "audio", false) ? "false" : "true");
    api_post(path, NULL, spk_set_cb, NULL);
}

static void spk_cb(int st, char *body, size_t len, void *ctx)
{
    lv_obj_clean(s_spk);
    cJSON *o = api_json(body);
    cJSON_Delete(s_spk_list);
    s_spk_list = st == 200 && o ? cJSON_DetachItemFromObject(o, "data") : NULL;
    cJSON_Delete(o);
    int i = 0;
    bool me_plays = false;
    cJSON *p;
    cJSON_ArrayForEach(p, s_spk_list) {
        const char *name = jstr(p, "name"), *host = jstr(p, "host");
        if (spk_is_me(p) && jbool(p, "audio", false) && jbool(p, "enabled", true)) me_plays = true;
        bool online = jbool(p, "online", false), audio = jbool(p, "audio", false), en = jbool(p, "enabled", true);
        char meta[120];
        snprintf(meta, sizeof(meta), "%s%s", host, jbool(p, "primary", false) ? " \xC2\xB7 main" : "");
        lv_obj_t *r = ui_row_btn(s_spk, LV_SYMBOL_VOLUME_MAX, name[0] && strcmp(name, host) ? name : host, meta, NULL,
                                 NULL);
        lv_obj_set_style_text_color(lv_obj_get_child(r, 0), lv_color_hex(online ? C_GOOD : C_MUTED), 0);
        lv_obj_t *c = ui_chip(r, audio ? "Sound" : "No sound", spk_toggle_cb, (void *)(intptr_t)i);
        ui_on(c, audio);
        if (!en) lv_obj_add_state(c, LV_STATE_DISABLED);
        i++;
    }
    if (!i) ui_empty(s_spk, s_spk_list ? "No panels." : "verpixeld does not answer.");
    lv_obj_set_hidden(s_sync_box, !me_plays);
    if (me_plays) update_sync();
}

static void spk_load(void)
{
    if (!api_ready()) {
        lv_obj_clean(s_spk);
        lv_obj_set_hidden(s_sync_box, true);
        ui_empty(s_spk, "Needs verpixeld's address (Servers).");
        return;
    }
    api_get("/api/audio/pixtone/panels", spk_cb, NULL);
}

static void build_speakers(lv_obj_t *p)
{
    hint(p, "Which panels play verpixeld's sound. A green speaker is online.");
    s_spk = ui_flex(p, LV_FLEX_FLOW_COLUMN, 10);
    lv_obj_set_width(s_spk, LV_PCT(100));
    // only while this panel plays verpixeld's sound
    s_sync_box = ui_flex(p, LV_FLEX_FLOW_COLUMN, 12);
    lv_obj_set_width(s_sync_box, LV_PCT(100));
    ui_section(s_sync_box, "THIS PANEL");
    lv_obj_t *b = row(s_sync_box, "A/V sync", NULL);
    ui_icon_btn(b, LV_SYMBOL_MINUS, 48, sync_cb, (void *)-20);
    s_sync = ui_label(b, F_BODYB, C_TEXT, "0 ms");
    lv_obj_set_width(s_sync, 110);
    lv_obj_set_style_text_align(s_sync, LV_TEXT_ALIGN_CENTER, 0);
    ui_icon_btn(b, LV_SYMBOL_PLUS, 48, sync_cb, (void *)20);
    hint(s_sync_box, "For films: minus brings the sound earlier, plus later. verpixeld already allows for this "
                     "panel's own delay; this is the fine tuning on top.");
    lv_obj_set_hidden(s_sync_box, true);
}

// ==== Screen =====================================================================================

static lv_obj_t *s_scr, *s_scr_lbl, *s_flip, *s_after[5], *s_mode[3], *s_spec, *s_place;
static const int k_after[5] = { 15, 30, 60, 300, 0 };
static const char *const k_modes[3] = { "auto", "clock", "wall" };

static void scr_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_VALUE_CHANGED && c != LV_EVENT_RELEASED) return;
    g_set.screen = lv_slider_get_value(s_scr);
    lv_label_set_text_fmt(s_scr_lbl, "%d %%", g_set.screen);
    ui_backlight_apply();
    if (c == LV_EVENT_RELEASED) settings_save();
}

static void render_screen(void)
{
    for (int i = 0; i < 5; i++) ui_on(s_after[i], g_set.saver_seconds == k_after[i]);
    for (int i = 0; i < 3; i++) ui_on(s_mode[i], !strcmp(g_set.saver_mode, k_modes[i]));
    ui_on(s_spec, g_set.saver_spectrum);
    ui_text(s_spec, g_set.saver_spectrum ? "On" : "Off");
    ui_text(s_place, g_set.weather_place[0] ? g_set.weather_place : "Set place");
    ui_on(s_flip, display_flipped());
}

static void flip_cb(lv_event_t *e)
{
    display_set_flipped(!display_flipped());
    render_screen();
}

static void after_cb(lv_event_t *e)
{
    g_set.saver_seconds = k_after[(int)(intptr_t)lv_event_get_user_data(e)];
    settings_save();
    render_screen();
}

static void mode_cb(lv_event_t *e)
{
    strlcpy(g_set.saver_mode, k_modes[(int)(intptr_t)lv_event_get_user_data(e)], sizeof(g_set.saver_mode));
    settings_save();
    render_screen();
}

static void spec_cb(lv_event_t *e)
{
    g_set.saver_spectrum = !g_set.saver_spectrum;
    settings_save();
    render_screen();
}

static void try_saver_cb(lv_event_t *e) { ui_saver(true); }

// weather place: search while typing
static cJSON *s_hits;
static lv_timer_t *s_place_timer;
static char s_place_q[64];
static uint32_t s_place_req;

static void use_place(const cJSON *p)
{
    strlcpy(g_set.weather_place, jstr(p, "name"), sizeof(g_set.weather_place));
    const cJSON *la = jget(p, "lat"), *lo = jget(p, "lon");
    g_set.weather_lat = cJSON_IsNumber(la) ? (float)la->valuedouble : strtof(jstr(p, "lat"), NULL);
    g_set.weather_lon = cJSON_IsNumber(lo) ? (float)lo->valuedouble : strtof(jstr(p, "lon"), NULL);
    settings_save();
    ui_weather_refresh();
    ui_toast("Weather for %s", g_set.weather_place);
    render_screen();
}

static void hint_pick(int i)
{
    const cJSON *p = cJSON_GetArrayItem(s_hits, i);
    if (p) use_place(p);
}

static void geo_cb(int st, char *body, size_t len, void *ctx)
{
    bool final = (uintptr_t)ctx & 1;
    if (((uint32_t)(uintptr_t)ctx >> 1) != s_place_req) return;
    cJSON *o = api_json(body);
    cJSON_Delete(s_hits);
    s_hits = st == 200 && o ? cJSON_DetachItemFromObject(o, "data") : NULL;
    cJSON_Delete(o);
    if (final) {
        const cJSON *p = cJSON_GetArrayItem(s_hits, 0);
        if (p) use_place(p);
        else ui_toast_err("No place called \xE2\x80\x9C%s\xE2\x80\x9D", s_place_q);
        return;
    }
    const char *items[5];
    int n = 0;
    cJSON *p;
    cJSON_ArrayForEach(p, s_hits) {
        if (n == 5) break;
        const char *d = jstr(p, "displayName");
        items[n++] = d[0] ? d : jstr(p, "name");
    }
    ui_entry_hints(items, n, hint_pick);
}

static void geo_search(bool final)
{
    char esc[200], path[260];
    snprintf(path, sizeof(path), "/api/geo/search?q=%s", api_esc(s_place_q, esc, sizeof(esc)));
    s_place_req = (s_place_req + 1) & 0x3FFFFFFF;
    api_get(path, geo_cb, (void *)(uintptr_t)((s_place_req << 1) | (final ? 1 : 0)));
}

static void place_timer_cb(lv_timer_t *t)
{
    lv_timer_pause(t);
    if (strlen(s_place_q) >= 3) geo_search(false);
}

static void place_typed(const char *q)
{
    strlcpy(s_place_q, q, sizeof(s_place_q));
    lv_timer_reset(s_place_timer);
    lv_timer_resume(s_place_timer);
}

static void place_done(const char *q)
{
    lv_timer_pause(s_place_timer);
    if (!q || !q[0]) {
        g_set.weather_place[0] = 0;
        settings_save();
        ui_toast("No weather");
        render_screen();
        return;
    }
    // no hint chip was taken: the first place called like that
    strlcpy(s_place_q, q, sizeof(s_place_q));
    geo_search(true);
}

static void place_cb(lv_event_t *e)
{
    if (!api_ready()) {
        ui_toast_err("The place search needs verpixeld");
        return;
    }
    ui_entry("Weather: place (empty: no weather)", g_set.weather_place, "Use", place_done, place_typed);
}

static void off_cb(lv_event_t *e) { ui_screen_off(); }

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(600));
    esp_restart();
}

static uint32_t s_restart_arm;
static void restart_cb(lv_event_t *e)
{
    if (lv_tick_elaps(s_restart_arm) > 4000 || !s_restart_arm) {
        s_restart_arm = lv_tick_get() | 1;
        ui_toast("Tap again to restart the panel");
        return;
    }
    ui_toast("Restarting\xE2\x80\xA6");
    xTaskCreate(restart_task, "restart", 2048, NULL, 5, NULL);
}

static void build_screen(lv_obj_t *p)
{
    lv_obj_t *b = row(p, "Brightness", NULL);
    s_scr = ui_slider(b, 360, 5, 100, scr_cb, NULL);
    s_scr_lbl = ui_label(b, F_BODYB, C_TEXT, "");
    lv_obj_set_width(s_scr_lbl, 80);
    lv_obj_set_style_text_align(s_scr_lbl, LV_TEXT_ALIGN_RIGHT, 0);
    // one row for turning, screen off and restart: Screen's eight rows then still fit without scrolling
    b = row(p, "Panel", NULL);
    s_flip = ui_btn(b, LV_SYMBOL_REFRESH, "Turn 180\xC2\xB0", flip_cb, NULL);
    ui_btn(b, LV_SYMBOL_EYE_CLOSE, "Screen off", off_cb, NULL);
    ui_btn(b, LV_SYMBOL_POWER, "Restart panel", restart_cb, NULL);
    ui_section(p, "SCREENSAVER");
    b = row(p, "Starts after", NULL);
    static const char *const at[5] = { "15 s", "30 s", "1 min", "5 min", "never" };
    for (int i = 0; i < 5; i++) s_after[i] = ui_chip(b, at[i], after_cb, (void *)(intptr_t)i);
    b = row(p, "Shows", NULL);
    static const char *const mt[3] = { "Wall, cover for music", "Clock & weather", "Wall picture" };
    for (int i = 0; i < 3; i++) s_mode[i] = ui_chip(b, mt[i], mode_cb, (void *)(intptr_t)i);
    b = row(p, "Spectrum", NULL);
    s_spec = ui_chip(b, "On", spec_cb, NULL);
    b = row(p, "Weather", NULL);
    s_place = ui_chip(b, "Set place", place_cb, NULL);
    lv_obj_t *l = lv_obj_get_child(s_place, 0);
    ui_dots(l);
    lv_obj_set_style_max_width(l, 420, 0);
    b = row(p, "Try the screensaver", NULL);
    ui_btn(b, LV_SYMBOL_EYE_OPEN, "Show", try_saver_cb, NULL);
    s_place_timer = lv_timer_create(place_timer_cb, 400, NULL);
    lv_timer_pause(s_place_timer);
}

// ==== Wi-Fi ======================================================================================

static lv_obj_t *s_wifi_state, *s_wifi_list, *s_wifi_forget;
static wifi_ap_t s_aps[WIFI_MAX_APS];
static volatile int s_ap_n = -1;
static volatile bool s_scan_done;
static char s_join_ssid[33];

static void scan_done(const wifi_ap_t *aps, int count)   // Wi-Fi task
{
    if (count > WIFI_MAX_APS) count = WIFI_MAX_APS;
    if (count < 0) count = 0;
    memcpy(s_aps, aps, sizeof(wifi_ap_t) * count);
    s_ap_n = count;
    s_scan_done = true;
}

static void render_wifi_state(void)
{
    wifi_state_t st = wifi_state();
    const char *ssid = wifi_ssid();
    char t[160];
    switch (st) {
    case WIFI_ST_CONNECTED:
        snprintf(t, sizeof(t), "Connected to %s\n%s \xC2\xB7 %d dBm \xC2\xB7 channel %d", ssid, wifi_ip(),
                 wifi_rssi(), wifi_channel());
        break;
    case WIFI_ST_CONNECTING: snprintf(t, sizeof(t), "Connecting to %s\xE2\x80\xA6", ssid); break;
    case WIFI_ST_FAILED: snprintf(t, sizeof(t), "Could not connect to %s", ssid); break;
    case WIFI_ST_OFF: snprintf(t, sizeof(t), "The Wi-Fi chip does not answer"); break;
    default:
        if (ssid[0]) snprintf(t, sizeof(t), "Not connected (%s)", ssid);
        else snprintf(t, sizeof(t), "Not set up");
        break;
    }
    lv_label_set_text(s_wifi_state, t);
    lv_obj_set_hidden(s_wifi_forget, !ssid[0]);
}

static void join_done(const char *pw)
{
    if (!pw) return;
    if (wifi_connect(s_join_ssid, pw) == ESP_OK) ui_toast("Connecting to %s", s_join_ssid);
    else ui_toast_err("Could not start the connection");
    render_wifi_state();
}

static void ap_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_ap_n) return;
    strlcpy(s_join_ssid, s_aps[i].ssid, sizeof(s_join_ssid));
    if (!s_aps[i].secure) {
        join_done("");
        return;
    }
    char title[80];
    snprintf(title, sizeof(title), "Password for %s", s_join_ssid);
    ui_entry(title, "", "Connect", join_done, NULL);
}

static void render_aps(void)
{
    lv_obj_clean(s_wifi_list);
    if (s_ap_n < 0) {
        ui_empty(s_wifi_list, "Searching\xE2\x80\xA6");
        return;
    }
    const char *cur = wifi_ssid();
    for (int i = 0; i < s_ap_n; i++) {
        const wifi_ap_t *a = &s_aps[i];
        if (!a->ssid[0]) continue;
        char meta[60];
        snprintf(meta, sizeof(meta), "%s%s \xC2\xB7 %d dBm", a->channel > 14 ? "5 GHz" : "2.4 GHz",
                 a->secure ? " \xC2\xB7 " LV_SYMBOL_EYE_CLOSE : "", a->rssi);
        lv_obj_t *r = ui_row_btn(s_wifi_list, LV_SYMBOL_WIFI, a->ssid, meta, ap_cb, (void *)(intptr_t)i);
        ui_on(r, wifi_state() == WIFI_ST_CONNECTED && !strcmp(cur, a->ssid));
    }
    if (!s_ap_n) ui_empty(s_wifi_list, "No networks found.");
}

static void scan_cb(lv_event_t *e)
{
    s_ap_n = -1;
    render_aps();
    if (wifi_scan(scan_done) != ESP_OK) {
        s_ap_n = 0;
        render_aps();
        ui_toast_err("The search did not start");
    }
}

static void forget_cb(lv_event_t *e)
{
    wifi_forget();
    ui_toast("Wi-Fi forgotten");
    render_wifi_state();
}

static void build_wifi(lv_obj_t *p)
{
    lv_obj_t *b = row(p, "", &s_wifi_state);
    lv_obj_set_width(s_wifi_state, s_w - 380);
    lv_label_set_long_mode(s_wifi_state, LV_LABEL_LONG_MODE_WRAP);
    s_wifi_forget = ui_btn(b, LV_SYMBOL_TRASH, "Forget", forget_cb, NULL);
    ui_btn(b, LV_SYMBOL_REFRESH, "Search", scan_cb, NULL);
    ui_section(p, "NETWORKS");
    s_wifi_list = ui_flex(p, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_width(s_wifi_list, LV_PCT(100));
    hint(p, "The panel uses Ethernet when a cable is in; Wi-Fi is there for places without one.");
}

void ui_more_wifi_changed(void)
{
    if (!s_wifi_state) return;
    render_wifi_state();
    if (ui_page() == P_MORE && s_cur == S_WIFI && s_ap_n >= 0) render_aps();
}

// ==== Servers ====================================================================================

static lv_obj_t *s_vp_lbl, *s_cam_lbl, *s_name_lbl;

static void render_net(void)
{
    char t[200];
    if (g_set.vp_url[0]) {
        snprintf(t, sizeof(t), "%s (set here)", g_set.vp_url);
    } else {
        const char *b = api_base();
        if (b[0]) snprintf(t, sizeof(t), "%s (from verpixeld)", b);
        else snprintf(t, sizeof(t), "not known yet");
    }
    lv_label_set_text(s_vp_lbl, t);
    if (g_set.cam_url[0]) snprintf(t, sizeof(t), "%s (set here)", g_set.cam_url);
    else snprintf(t, sizeof(t), "verpixeld's host, port 1984");
    lv_label_set_text(s_cam_lbl, t);
    lv_label_set_text(s_name_lbl, settings_name());
}

static void vp_done(const char *v)
{
    strlcpy(g_set.vp_url, v ? v : "", sizeof(g_set.vp_url));
    settings_save();
    render_net();
}

static void cam_done(const char *v)
{
    strlcpy(g_set.cam_url, v ? v : "", sizeof(g_set.cam_url));
    settings_save();
    render_net();
}

static void name_done(const char *v)
{
    strlcpy(g_set.name, v ? v : "", sizeof(g_set.name));
    settings_save();
    render_net();
    ui_toast("verpixeld shows the new name with the next status");
}

static void vp_cb(lv_event_t *e)
{
    ui_entry("verpixeld address, e.g. https://host:5006 (empty: what verpixeld sends)", g_set.vp_url, "Save", vp_done, NULL);
}

static void cam_cb(lv_event_t *e)
{
    ui_entry("go2rtc address (empty: verpixeld's host, port 1984)", g_set.cam_url, "Save", cam_done, NULL);
}

static void name_cb(lv_event_t *e) { ui_entry("Name of this panel (empty: default)", g_set.name, "Save", name_done, NULL); }

static void net_row(lv_obj_t *p, const char *title, lv_obj_t **value, lv_event_cb_t cb)
{
    lv_obj_t *b = row(p, title, NULL);
    *value = ui_label(b, F_BODY, C_MUTED, "");
    lv_obj_set_style_max_width(*value, s_w - 440, 0);
    ui_dots(*value);
    ui_btn(b, LV_SYMBOL_EDIT, "Change", cb, NULL);
}

static void build_net(lv_obj_t *p)
{
    net_row(p, "verpixeld", &s_vp_lbl, vp_cb);
    net_row(p, "Cameras (go2rtc)", &s_cam_lbl, cam_cb);
    net_row(p, "Panel name", &s_name_lbl, name_cb);
    hint(p, "verpixeld tells the panel its address by itself; set one here only when that does not work.");
}

// ==== About ======================================================================================

static lv_obj_t *s_about;

static void render_about(void)
{
    audio_stats_t a;
    audio_stats(&a);
    const esp_app_desc_t *d = esp_app_get_description();
    long long up = esp_timer_get_time() / 1000000;
    char t[1400];
    snprintf(t, sizeof(t),
             "Panel:  %s\n"
             "Firmware:  %s (%s), built %s %s\n"
             "Wi-Fi chip:  ESP32-C5, firmware %s\n"
             "Ethernet:  %s\n"
             "Wi-Fi:  %s\n"
             "verpixeld:  %s%s\n"
             "Up for:  %lldh %02lldm\n"
             "Memory:  internal %u KB free (least %u KB), PSRAM %u KB free\n"
             "Pictures:  %u KB cached\n"
             "Sound:  %s, delay %d ms, %lu packets, %lu underruns, %lu jumps",
             settings_name(), STATUS_VERSION, d->version, d->date, d->time, wifi_cp_version(),
             net_ip()[0] ? net_ip() : "no cable", wifi_ip()[0] ? wifi_ip() : "not connected",
             api_base()[0] ? api_base() : "not known yet", host_online() ? " (online)" : "", up / 3600,
             (up / 60) % 60, (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024), (unsigned)(img_cache_bytes() / 1024),
             a.live ? "live" : "idle", a.target_ms, (unsigned long)a.packets, (unsigned long)a.underruns,
             (unsigned long)a.jumps);
    lv_label_set_text(s_about, t);
}

static void build_about(lv_obj_t *p)
{
    lv_obj_t *c = ui_card(p);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, 0);
    s_about = ui_label(c, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_about, LV_PCT(100));
    lv_label_set_long_mode(s_about, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(s_about, 10, 0);
    hint(p, "Updates over the network come from verpixeld's panel list (OTA). Logs: the USB-C port.");
}

// ==== verpixeld ==================================================================================

static lv_obj_t *s_vp_state, *s_vp_panels, *s_vp_restart;
static uint32_t s_vp_arm;   // the restart button's first tap (a second one within 4 s restarts)

static void vp_status_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *d = jget(o, "data");
    if (st != 200 || !d) {
        lv_label_set_text(s_vp_state, api_ready() ? "verpixeld does not answer." : "Needs verpixeld's address (Servers).");
        cJSON_Delete(o);
        return;
    }
    const char *fps = jstr(d, "fps");
    char t[400];
    snprintf(t, sizeof(t),
             "Address  %s\nRunning for  %s\nWall  %s, %s fps\nSending to the wall  %s\nFilters on  %d%s",
             api_base(), jstr(d, "uptimeFormatted"), jstr(d, "displayResolution"), fps[0] ? fps : "?",
             jbool(d, "isStreaming", false) ? "yes" : "no", (int)jnum(d, "activeFiltersCount", 0),
             jbool(d, "inContainer", false) ? "\nRuns in Docker" : "");
    lv_label_set_text(s_vp_state, t);
    cJSON_Delete(o);
}

static void vp_panels_cb(int st, char *body, size_t len, void *ctx)
{
    lv_obj_clean(s_vp_panels);
    cJSON *o = api_json(body);
    cJSON *p;
    int n = 0;
    cJSON_ArrayForEach(p, jget(o, "data")) {
        const char *name = jstr(p, "name"), *host = jstr(p, "host"), *ver = jstr(p, "version");
        bool online = jbool(p, "online", false), en = jbool(p, "enabled", true);
        char meta[160];
        snprintf(meta, sizeof(meta), "%s%s%s%s%s", name[0] ? host : "", name[0] && ver[0] ? " \xC2\xB7 " : "", ver,
                 jbool(p, "audio", false) ? " \xC2\xB7 sound" : "", en ? "" : " \xC2\xB7 switched off");
        lv_obj_t *r = ui_row_btn(s_vp_panels, online ? LV_SYMBOL_OK : LV_SYMBOL_CLOSE, name[0] ? name : host, meta, NULL, NULL);
        lv_obj_t *sym = lv_obj_get_child(r, 0);
        if (sym) lv_obj_set_style_text_color(sym, lv_color_hex(online ? C_GOOD : C_BAD), 0);
        n++;
    }
    if (!n) ui_empty(s_vp_panels, st == 200 ? "No panels." : "The panel list did not load.");
    cJSON_Delete(o);
}

static void vp_load(void)
{
    if (!api_ready()) {
        vp_status_cb(-1, NULL, 0, NULL);
        return;
    }
    api_get("/api/status", vp_status_cb, NULL);
    api_get("/api/audio/pixtone/panels", vp_panels_cb, NULL);
}

static void vp_restart_cb(lv_event_t *e)
{
    if (!api_ready()) return;
    if (!s_vp_arm || lv_tick_elaps(s_vp_arm) > 4000) {
        s_vp_arm = lv_tick_get();
        ui_text(s_vp_restart, "Tap again to restart");
        return;
    }
    s_vp_arm = 0;
    ui_text(s_vp_restart, "Restart rendering");
    api_post("/api/system/restart-render", NULL, ok_cb, "Rendering restarts");
}

static void vp_refresh_cb(lv_event_t *e) { vp_load(); }

static void build_vpx(lv_obj_t *p)
{
    lv_obj_t *c = ui_card(p);
    lv_obj_set_size(c, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 24, 0);
    s_vp_state = ui_label(c, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_vp_state, LV_PCT(100));
    lv_label_set_long_mode(s_vp_state, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_line_space(s_vp_state, 10, 0);
    lv_obj_t *ops = ui_flex(p, LV_FLEX_FLOW_ROW, 10);
    ui_btn(ops, LV_SYMBOL_REFRESH, "Refresh", vp_refresh_cb, NULL);
    s_vp_restart = ui_btn(ops, LV_SYMBOL_POWER, "Restart rendering", vp_restart_cb, NULL);
    ui_section(p, "PANELS");
    s_vp_panels = ui_flex(p, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_width(s_vp_panels, LV_PCT(100));
    hint(p, "Restart rendering: the wall goes dark for a moment and starts its layout again. Panels are added in "
            "verpixeld's web UI.");
}

// ==== page =======================================================================================

static void show_sec(int s)
{
    s_cur = s;
    for (int i = 0; i < S_COUNT; i++) {
        ui_on(s_nav[i], i == s);
        lv_obj_set_hidden(s_sec[i], i != s);
    }
    lv_obj_scroll_to_y(s_sec[s], 0, LV_ANIM_OFF);
    switch (s) {
    case S_ALARM: update_alarm(); al_load(); break;
    case S_SPEAKERS: spk_load(); break;
    case S_SCREEN:
        lv_slider_set_value(s_scr, g_set.screen, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_scr_lbl, "%d %%", g_set.screen);
        render_screen();
        break;
    case S_WIFI:
        render_wifi_state();
        if (s_ap_n < 0) scan_cb(NULL);
        else render_aps();
        break;
    case S_NET: render_net(); break;
    case S_VPX: vp_load(); break;
    case S_ABOUT: render_about(); break;
    }
}

static void nav_cb(lv_event_t *e) { show_sec((int)(intptr_t)lv_event_get_user_data(e)); }

static void build(lv_obj_t *root)
{
    lv_obj_t *nav = ui_flex(root, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_pos(nav, PAD + 4, 0);
    lv_obj_set_width(nav, NAV_W - 20);
    for (int i = 0; i < S_COUNT; i++) {
        s_nav[i] = ui_btn(nav, k_syms[i], k_secs[i], nav_cb, (void *)(intptr_t)i);
        lv_obj_set_width(s_nav[i], LV_PCT(100));
        lv_obj_set_flex_align(s_nav[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_radius(s_nav[i], 14, 0);
        // The symbols differ in width: a fixed column for them keeps the names in one line.
        lv_obj_t *sym = lv_obj_get_child(s_nav[i], 0);
        lv_obj_set_width(sym, 28);
        lv_obj_set_style_text_align(sym, LV_TEXT_ALIGN_CENTER, 0);
    }
    const int x = PAD + NAV_W;
    s_w = PAGE_W - x - PAD;
    void (*const builders[S_COUNT])(lv_obj_t *) = { build_alarm, build_speakers, build_screen, build_wifi, build_net,
                                                    build_vpx, build_about };
    for (int i = 0; i < S_COUNT; i++) {
        s_sec[i] = ui_scroll(root, LV_FLEX_FLOW_COLUMN, 10);
        lv_obj_set_size(s_sec[i], s_w, PAGE_H);
        lv_obj_set_pos(s_sec[i], x, 0);
        lv_obj_set_style_pad_bottom(s_sec[i], 24, 0);
        lv_obj_set_style_pad_right(s_sec[i], 8, 0);
        builders[i](s_sec[i]);
    }
}

static void show(void) { show_sec(s_cur); }

static void tick(void)
{
    static int n;
    if (s_scan_done) {
        s_scan_done = false;
        if (s_cur == S_WIFI) render_aps();
    }
    if (++n % 4) return;   // once a second
    if (s_cur == S_ALARM) update_alarm();
    else if (s_cur == S_SPEAKERS && !lv_obj_is_hidden(s_sync_box)) update_sync();
    else if (s_cur == S_WIFI) render_wifi_state();
    else if (s_cur == S_ABOUT) render_about();
    else if (s_cur == S_VPX && n % 40 == 0) vp_load();   // every 10 s
}

const page_def_t PAGE_MORE = { .name = "More", .sym = LV_SYMBOL_SETTINGS, .build = build, .show = show, .tick = tick };
