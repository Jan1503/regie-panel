// The doorbell and the smoke alarm, over everything (screensaver too), from verpixeld's VALR datagram (host.c).
// Ring: the door camera live, a gong, "Hold to open" (only when verpixeld says the door can be opened) and
// "Done", which ends the ring on every panel. Smoke: red, pulsing, beeping until "Silence" (this panel only);
// it goes when the detectors are clear. Either goes when verpixeld has not sent VALR for 15 s.
// Gong and beeps play at full volume, whatever the panel's own volume or mute (audio_alarm).
// This panel is an extra: the detectors themselves are the alarm.
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"
#include "audio.h"
#include "esp_timer.h"

#define STALE_US (15 * 1000000LL)
#define MAX_CAMS 2
#define HEAD_H   104     // title and buttons; the cameras get everything under it
#define EDGE     48

static lv_obj_t *s_root, *s_ring, *s_smoke;
static lv_obj_t *s_cams_row, *s_cam[MAX_CAMS], *s_cam_img[MAX_CAMS];
static int s_ncams, s_cam_w, s_cam_h;
static lv_obj_t *s_ring_where, *s_ring_ago, *s_open, *s_smoke_text, *s_silence;
static uint32_t s_shown_id;
static int s_kind;                 // what is shown (ALERT_*)
static bool s_silenced, s_done;   // this panel: smoke beeps off, ring answered
static int64_t s_since_us;
static int s_n;
static lv_anim_t s_pulse;

bool ui_alert_active(void) { return s_kind != ALERT_NONE; }

// A quiet test alert goes the whole way through the player too, with silence instead of the tone.
static float tone_hz(float hz) { return g_host.alert_flags & ALERT_F_QUIET ? 0 : hz; }

static void gong(void)
{
    audio_alarm(tone_hz(659.25f), 380);
    audio_alarm(tone_hz(523.25f), 700);
}

static void beeps(void)
{
    for (int i = 0; i < 3; i++) {
        audio_alarm(tone_hz(2900), 420);
        audio_alarm(0, 180);   // the gap
    }
}

static void pulse_cb(void *o, int32_t v) { lv_obj_set_style_bg_color(o, lv_color_mix(lv_color_hex(0xc81e1e), lv_color_hex(0x3a0606), v), 0); }

static void hide_all(void)
{
    if (s_kind == ALERT_SMOKE) lv_anim_delete(s_smoke, pulse_cb);
    lv_obj_set_hidden(s_root, true);
    lv_obj_set_hidden(s_ring, true);
    lv_obj_set_hidden(s_smoke, true);
    for (int i = 0; i < s_ncams; i++) img_set(s_cam_img[i], NULL, 0, 0, 0);
    s_kind = ALERT_NONE;
    audio_alarm_stop();
    ui_backlight_apply();
    lv_display_trigger_activity(NULL);
}

static void opened_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "The door did not open");
    else ui_toast("Door opened");
    cJSON_Delete(o);
}

static void open_cb(lv_event_t *e)
{
    lv_obj_t *b = lv_event_get_target_obj(e);
    if (lv_event_get_code(e) == LV_EVENT_LONG_PRESSED) {
        api_post("/api/panel/home/door/open", NULL, opened_cb, NULL);
        ui_text(b, "Opening\xE2\x80\xA6");
    } else if (lv_event_get_code(e) == LV_EVENT_SHORT_CLICKED) {
        ui_toast("Hold the button to open the door");
    }
}

static void done_cb(lv_event_t *e)
{
    s_done = true;
    api_post("/api/panel/home/alert/dismiss", NULL, NULL, NULL);
    hide_all();
}

static void silence_cb(lv_event_t *e)
{
    s_silenced = true;
    audio_alarm_stop();
    lv_obj_set_hidden(s_silence, true);
}

// One or two door cameras side by side, as large as the screen allows (16:9, whole 16 px blocks for the
// hardware decoder), centred under the header.
static void make_cams(int n)
{
    lv_obj_clean(s_cams_row);
    s_ncams = n < 0 ? 0 : n > MAX_CAMS ? MAX_CAMS : n;
    if (!s_ncams) return;
    s_cam_w = s_ncams == 1 ? 1184 : 608;
    s_cam_h = s_ncams == 1 ? 672 : 336;
    lv_obj_align(s_cams_row, LV_ALIGN_TOP_MID, 0, HEAD_H + (UI_H - HEAD_H - s_cam_h) / 2);
    for (int i = 0; i < s_ncams; i++) {
        s_cam[i] = ui_pic(s_cams_row, s_cam_w, s_cam_h, icon(IC_CAMERA, 96));
        s_cam_img[i] = ui_pic_img(s_cam[i]);
    }
}

static void show(int kind)
{
    s_kind = kind;
    s_since_us = esp_timer_get_time();
    s_n = 0;
    ui_entry_close();
    ui_saver(false);
    lv_obj_move_foreground(s_root);
    lv_obj_set_hidden(s_root, false);
    lv_obj_set_hidden(s_ring, kind != ALERT_RING);
    lv_obj_set_hidden(s_smoke, kind != ALERT_SMOKE);
    ui_backlight_apply();
    if (kind == ALERT_RING) {
        make_cams((g_host.alert_flags & ALERT_F_CAMERA) ? ((g_host.alert_flags >> 2) & 3 ? (g_host.alert_flags >> 2) & 3 : 1) : 0);
        lv_obj_set_hidden(s_open, !(g_host.alert_flags & ALERT_F_OPEN));
        ui_text(s_open, "Hold to open");
        gong();
    } else {
        lv_obj_set_hidden(s_silence, s_silenced);
        lv_anim_init(&s_pulse);
        lv_anim_set_var(&s_pulse, s_smoke);
        lv_anim_set_exec_cb(&s_pulse, pulse_cb);
        lv_anim_set_values(&s_pulse, 0, 255);
        lv_anim_set_duration(&s_pulse, 600);
        lv_anim_set_playback_duration(&s_pulse, 600);
        lv_anim_set_repeat_count(&s_pulse, LV_ANIM_REPEAT_INFINITE);
        lv_anim_start(&s_pulse);
        if (!s_silenced) beeps();
    }
}

void ui_alert_tick(void)
{
    int kind = g_host.alert_kind;
    uint32_t id = g_host.alert_id;
    bool stale = esp_timer_get_time() - g_host.alert_at_us > STALE_US;
    if (stale || g_host.alert_at_us == 0) kind = ALERT_NONE;

    if (kind == ALERT_NONE) {
        if (s_kind != ALERT_NONE) hide_all();
        s_silenced = s_done = false;
        return;
    }
    if (id != s_shown_id) {   // a new alert: a new ring rings again, new smoke beeps again
        s_shown_id = id;
        s_silenced = s_done = false;
        if (s_kind != ALERT_NONE && s_kind != kind) hide_all();
        show(kind);
    } else if (s_kind == ALERT_NONE && !s_done) {
        show(kind);
    }
    if (s_kind == ALERT_NONE) return;

    int secs = (int)((esp_timer_get_time() - s_since_us) / 1000000);
    if (s_kind == ALERT_RING) {
        if (strcmp(lv_label_get_text(s_ring_where), g_host.alert_text)) lv_label_set_text(s_ring_where, g_host.alert_text);
        char ago[40];
        snprintf(ago, sizeof(ago), secs < 5 ? "Ringing now" : "Rang %d s ago", secs);
        if (strcmp(lv_label_get_text(s_ring_ago), ago)) lv_label_set_text(s_ring_ago, ago);
        // each camera: the next picture as soon as its last one is there
        for (int i = 0; i < s_ncams; i++) {
            if (img_busy(s_cam_img[i])) continue;
            char path[80], url[200];
            snprintf(path, sizeof(path), "/api/panel/home/door.jpg?i=%d&w=%d&h=%d", i, s_cam_w, s_cam_h);
            if (api_url(path, url, sizeof(url))) img_set(s_cam_img[i], url, s_cam_w, s_cam_h, IMG_DIRECT | IMG_FRESH);
        }
    } else {
        if (strcmp(lv_label_get_text(s_smoke_text), g_host.alert_text)) lv_label_set_text(s_smoke_text, g_host.alert_text);
        if (!s_silenced && ++s_n % 24 == 0) beeps();   // every 3 s
    }
}

void ui_alert_build(void)
{
    s_root = ui_box(lv_layer_top());
    lv_obj_set_size(s_root, UI_W, UI_H);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);   // nothing under it can be touched
    lv_obj_set_hidden(s_root, true);

    // ---- ring ----
    s_ring = ui_box(s_root);
    lv_obj_set_size(s_ring, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_ring, lv_color_hex(0x06080c), 0);
    lv_obj_set_style_bg_opa(s_ring, LV_OPA_COVER, 0);

    // header: bell, "Doorbell", where, how long ago
    lv_obj_t *head = ui_flex(s_ring, LV_FLEX_FLOW_ROW, 22);
    lv_obj_set_flex_align(head, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_pos(head, EDGE, 18);
    lv_obj_t *bell = lv_image_create(head);
    lv_image_set_src(bell, icon(IC_BELL, 72));
    lv_obj_set_style_image_recolor(bell, lv_color_hex(C_WARN), 0);
    lv_obj_set_style_image_recolor_opa(bell, LV_OPA_COVER, 0);
    lv_obj_t *txt = ui_flex(head, LV_FLEX_FLOW_COLUMN, 4);
    lv_obj_t *l1 = ui_flex(txt, LV_FLEX_FLOW_ROW, 18);
    lv_obj_set_flex_align(l1, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    ui_label(l1, F_H1, C_TEXT, "Doorbell");
    s_ring_where = ui_label(l1, F_TITLE, C_ACCENT, "");
    ui_dots(s_ring_where);
    lv_obj_set_style_max_width(s_ring_where, 360, 0);
    s_ring_ago = ui_label(txt, F_BODY, C_MUTED, "");

    // the cameras, centred (make_cams fills the row)
    s_cams_row = ui_flex(s_ring, LV_FLEX_FLOW_ROW, 24);

    // buttons, top right
    lv_obj_t *btns = ui_flex(s_ring, LV_FLEX_FLOW_ROW, 20);
    lv_obj_align(btns, LV_ALIGN_TOP_RIGHT, -EDGE, 16);
    s_open = ui_btn(btns, LV_SYMBOL_HOME, "Hold to open", NULL, NULL);
    lv_obj_set_style_bg_color(s_open, lv_color_hex(C_GOOD), 0);
    lv_obj_set_style_text_color(s_open, lv_color_hex(0x08140c), 0);
    lv_obj_set_style_pad_ver(s_open, 24, 0);
    lv_obj_set_width(s_open, 250);
    lv_obj_add_event_cb(s_open, open_cb, LV_EVENT_LONG_PRESSED, NULL);
    lv_obj_add_event_cb(s_open, open_cb, LV_EVENT_SHORT_CLICKED, NULL);
    lv_obj_t *done = ui_btn(btns, LV_SYMBOL_CLOSE, "Done", done_cb, NULL);
    lv_obj_set_style_pad_ver(done, 24, 0);
    lv_obj_set_width(done, 180);

    // ---- smoke ----
    s_smoke = ui_box(s_root);
    lv_obj_set_size(s_smoke, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_smoke, lv_color_hex(0xc81e1e), 0);
    lv_obj_set_style_bg_opa(s_smoke, LV_OPA_COVER, 0);
    lv_obj_t *sc = ui_flex(s_smoke, LV_FLEX_FLOW_COLUMN, 22);
    lv_obj_set_flex_align(sc, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(sc, UI_W - 160);
    lv_obj_center(sc);
    lv_obj_t *flame = lv_image_create(sc);
    lv_image_set_src(flame, icon(IC_FLAME, 140));
    lv_obj_set_style_image_recolor(flame, lv_color_hex(0xffffff), 0);
    lv_obj_set_style_image_recolor_opa(flame, LV_OPA_COVER, 0);
    ui_label(sc, F_H1, 0xffd0d0, "ALARM");
    s_smoke_text = ui_label(sc, F_BIG, 0xffffff, "");   // where: readable from across the room
    lv_label_set_long_mode(s_smoke_text, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_width(s_smoke_text, UI_W - 200);
    lv_obj_set_style_text_align(s_smoke_text, LV_TEXT_ALIGN_CENTER, 0);
    ui_label(sc, F_BODY, 0xffd0d0, "Leave the house if it is real. This screen is only an extra; the detectors raise the alarm.");
    s_silence = ui_btn(sc, LV_SYMBOL_MUTE, "Silence this panel", silence_cb, NULL);
    lv_obj_set_style_pad_ver(s_silence, 22, 0);
    lv_obj_set_style_pad_hor(s_silence, 36, 0);
}
