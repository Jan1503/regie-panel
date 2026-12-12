// The UI shell (see ui.h): navigation rail, status strip, mini player, toast, keyboard entry, pick list, and
// the data every page shares (volume, queue, weather, what plays).
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"
#include "proto.h"
#include "audio.h"
#include "display.h"
#include "settings.h"
#include "lradio.h"
#include "net.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_lvgl_port.h"

static const char *TAG = "ui";

static const page_def_t *const k_pages[P_COUNT] = {
    &PAGE_PLAY, &PAGE_HOME, &PAGE_FAVS, &PAGE_RADIO, &PAGE_MUSIC, &PAGE_LIBRARY, &PAGE_WALL, &PAGE_STUDIO, &PAGE_CAMS,
    &PAGE_MORE,
};

static lv_obj_t *s_rail, *s_rail_btn[P_COUNT], *s_rail_ind, *s_top, *s_title, *s_clock, *s_wifi, *s_link, *s_link_dot;
static lv_obj_t *s_wx_icon, *s_wx_temp, *s_vol_badge;
static lv_obj_t *s_roots[P_COUNT];
static bool s_built[P_COUNT];
static int s_page = -1;
static lv_obj_t *s_mini, *s_mini_pic, *s_mini_title, *s_mini_sub, *s_mini_play, *s_mini_prev, *s_mini_next,
    *s_mini_bar, *s_mini_vol, *s_mini_mute;
static lv_obj_t *s_toast, *s_toast_lbl;
static lv_timer_t *s_toast_timer;
static uint32_t s_host_ver = UINT32_MAX;
static volatile bool s_wifi_changed;
volatile const char *g_where = "";   // diagnostics: what the UI did last (devcon "where")
volatile uint32_t g_ticks;

// ---- shared data --------------------------------------------------------------------------------

static ui_vol_t s_vol;
static int64_t s_vol_busy_until;
static ui_queue_t s_queue;
static ui_weather_t s_wx;
static char s_now_key[160];

// ---- helpers ------------------------------------------------------------------------------------

void ui_fmt_time(char *out, size_t cap, uint32_t ms)
{
    uint32_t s = ms / 1000;
    if (s >= 3600) snprintf(out, cap, "%lu:%02lu:%02lu", (unsigned long)(s / 3600), (unsigned long)(s / 60 % 60),
                            (unsigned long)(s % 60));
    else snprintf(out, cap, "%lu:%02lu", (unsigned long)(s / 60), (unsigned long)(s % 60));
}

static void trim(char *s)
{
    size_t n = strlen(s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) s[--n] = 0;
    size_t i = 0;
    while (s[i] == ' ' || s[i] == '\t') i++;
    if (i) memmove(s, s + i, strlen(s + i) + 1);
}

void ui_split_title(const char *text, char *title, size_t tcap, char *artist, size_t acap, char *station, size_t scap)
{
    char t[256];
    strlcpy(t, text ? text : "", sizeof(t));
    trim(t);
    station[0] = artist[0] = 0;
    // the last " · " separates the station
    char *dot = NULL;
    for (char *p = strstr(t, " \xC2\xB7 "); p; p = strstr(p + 1, " \xC2\xB7 ")) dot = p;
    if (dot && dot > t) {
        strlcpy(station, dot + 4, scap);
        trim(station);
        *dot = 0;
        trim(t);
    }
    char *dash = strstr(t, " - ");
    if (dash && dash > t) {
        *dash = 0;
        strlcpy(artist, t, acap);
        trim(artist);
        strlcpy(title, dash + 3, tcap);
        trim(title);
    } else {
        strlcpy(title, t, tcap);
    }
}

void ui_now(ui_now_t *n)
{
    memset(n, 0, sizeof(*n));
    int lr = lradio_state();
    host_lock();
    int state = g_host.state;
    bool online = host_online();
    char title[100];
    strlcpy(title, g_host.title, sizeof(title));
    n->radio = g_host.flags & HF_RADIO;
    n->can_seek = g_host.play_flags & PF_CAN_SEEK;
    n->has_prev = g_host.play_flags & PF_HAS_PREV;
    n->has_next = g_host.play_flags & PF_HAS_NEXT;
    n->dur_ms = g_host.dur_ms;
    host_unlock();
    // verpixeld's play state unless the panel's radio plays; its error shows only while verpixeld is quiet
    bool host_plays = online && state != PS_STOPPED;
    if (host_plays && (lr == LR_OFF || lr == LR_ERROR)) {
        n->playing = true;
        n->paused = state == PS_PAUSED;
        n->pos_ms = host_position_ms();
        ui_split_title(title, n->title, sizeof(n->title), n->artist, sizeof(n->artist), n->station, sizeof(n->station));
    } else if (lr != LR_OFF) {
        char logo[4], err[64], t[100];
        n->playing = true;
        n->local = true;
        n->radio = true;
        n->can_seek = n->has_prev = n->has_next = false;
        n->dur_ms = 0;
        lradio_info(n->station, sizeof(n->station), logo, sizeof(logo), t, sizeof(t), err, sizeof(err));
        char st2[4];
        ui_split_title(t, n->title, sizeof(n->title), n->artist, sizeof(n->artist), st2, sizeof(st2));
        if (lr == LR_CONNECTING) strlcpy(n->title, "Connecting…", sizeof(n->title));
        else if (lr == LR_ERROR) strlcpy(n->title, err[0] ? err : "Stream failed", sizeof(n->title));
        else if (!n->title[0]) strlcpy(n->title, n->station, sizeof(n->title));
    } else {
        n->can_seek = n->has_prev = n->has_next = false;
        n->dur_ms = 0;
    }
    if (n->artist[0] && n->station[0] && strcmp(n->title, n->station))
        snprintf(n->sub, sizeof(n->sub), "%s \xC2\xB7 %s", n->artist, n->station);
    else if (n->artist[0]) strlcpy(n->sub, n->artist, sizeof(n->sub));
    else if (n->station[0] && strcmp(n->title, n->station)) strlcpy(n->sub, n->station, sizeof(n->sub));
    if (n->local && !n->sub[0]) strlcpy(n->sub, "Panel radio", sizeof(n->sub));
}

// ---- toast --------------------------------------------------------------------------------------

static void toast_hide(lv_timer_t *t)
{
    lv_obj_fade_out(s_toast, 250, 0);
    lv_timer_pause(t);
}

static void toast_v(bool err, const char *fmt, va_list ap)
{
    char buf[200];
    vsnprintf(buf, sizeof(buf), fmt, ap);
    lv_label_set_text(s_toast_lbl, buf);
    lv_obj_set_style_bg_color(s_toast, lv_color_hex(err ? 0x5a1f24 : 0x1f2a3d), 0);
    lv_obj_set_style_border_color(s_toast, lv_color_hex(err ? C_BAD : C_ACCENT), 0);
    lv_obj_set_hidden(s_toast, false);
    lv_obj_move_foreground(s_toast);
    lv_obj_fade_in(s_toast, 150, 0);
    lv_timer_set_period(s_toast_timer, err ? 4500 : 2600);
    lv_timer_reset(s_toast_timer);
    lv_timer_resume(s_toast_timer);
}

void ui_toast(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    toast_v(false, fmt, ap);
    va_end(ap);
}

void ui_toast_err(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    toast_v(true, fmt, ap);
    va_end(ap);
}

// ---- keys ---------------------------------------------------------------------------------------

void ui_key_gen(int key, int arg, int gen)
{
    if (!proto_send_key(key, (uint16_t)arg, (uint8_t)gen)) ui_toast_err("verpixeld has not talked to this panel yet");
}

void ui_key(int key, int arg) { ui_key_gen(key, arg, 0); }

void ui_host_takes_over(void)
{
    if (lradio_state() != LR_OFF) lradio_stop();   // a failed stream goes too, or it would stay on show
}

void ui_transport(int k)
{
    if (lradio_active() && (k == KEY_PLAYPAUSE || k == KEY_STOP)) {
        lradio_stop();
        return;
    }
    if (k == KEY_NEXT && s_queue.valid && s_queue.n) {
        api_post("/api/music/queue/skip", NULL, NULL, NULL);
        return;
    }
    ui_key(k, 0);
}

// ---- volume -------------------------------------------------------------------------------------

void ui_volume(ui_vol_t *v)
{
    if (s_vol.remote && !lradio_active()) *v = s_vol;
    else {
        v->vol = audio_volume();
        v->muted = audio_muted();
        v->remote = false;
    }
}

static void local_volume(int vol, bool muted)
{
    audio_set_volume(vol, muted);
    g_set.volume = vol;
    g_set.muted = muted;
    settings_save();
}

void ui_volume_set(int v)
{
    s_vol_busy_until = esp_timer_get_time() + 2500000;
    if (s_vol.remote && !lradio_active()) {
        s_vol.vol = v;
        char path[64];
        snprintf(path, sizeof(path), "/api/audio/volume?volume=%d", v);
        api_post(path, NULL, NULL, NULL);
    } else {
        local_volume(v, audio_muted() && v > 0 ? false : audio_muted());
    }
}

void ui_mute_toggle(void)
{
    s_vol_busy_until = esp_timer_get_time() + 2500000;
    if (s_vol.remote && !lradio_active()) {
        s_vol.muted = !s_vol.muted;
        api_post("/api/audio/mute/toggle", NULL, NULL, NULL);
    } else {
        local_volume(audio_volume(), !audio_muted());
    }
}

static void vol_cb(int st, char *body, size_t len, void *ctx)
{
    if (esp_timer_get_time() < s_vol_busy_until) return;
    // No cJSON here: a verpixeld without ?lite=true sends its whole library with it (1.3 MB, 185 ms of parsing
    // under the LVGL lock every 3 s). volume and isMuted come before the file lists.
    const char *v = (st == 200 && body) ? strstr(body, "\"volume\":") : NULL;
    if (v) {
        s_vol.vol = atoi(v + 9);
        const char *m = strstr(body, "\"isMuted\":");
        s_vol.muted = m && !strncmp(m + 10, "true", 4);
        s_vol.remote = true;
    } else if (st < 0) {
        s_vol.remote = false;
    }
}

// ---- queue --------------------------------------------------------------------------------------

const ui_queue_t *ui_queue(void) { return &s_queue; }

static void copy_item(const cJSON *it, char *title, size_t tc, char *artist, size_t ac)
{
    strlcpy(title, jstr(it, "title"), tc);
    strlcpy(artist, jstr(it, "artist"), ac);
}

static void queue_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        if (s_queue.valid && st < 0) { s_queue.valid = false; s_queue.gen++; }
        return;
    }
    cJSON *root = o;
    if (cJSON_IsObject(jget(o, "data"))) o = jget(o, "data");   // verpixeld answers {success, data: {...}}
    ui_queue_t q = { .valid = true };
    q.waiting = jbool(o, "waiting", false);
    q.video = jbool(o, "video", false);
    cJSON *cur = jget(o, "current");
    if (cJSON_IsObject(cur)) copy_item(cur, q.cur_title, sizeof(q.cur_title), q.cur_artist, sizeof(q.cur_artist));
    cJSON *items = jget(o, "items"), *it;
    cJSON_ArrayForEach(it, items) {
        if (q.n == UI_QUEUE_MAX) break;
        copy_item(it, q.items[q.n].title, sizeof(q.items[0].title), q.items[q.n].artist, sizeof(q.items[0].artist));
        q.n++;
    }
    // a notice once, when its time changes (noticeAt is an ISO time); none for what was there before start-up
    const char *notice = jstr(o, "notice"), *at = jstr(o, "noticeAt");
    static char last_at[40];
    static bool seen;
    if (notice[0] && at[0] && strcmp(at, last_at) && seen) ui_toast("%s", notice);
    strlcpy(last_at, at, sizeof(last_at));
    seen = true;
    q.gen = s_queue.gen;
    if (memcmp(&q, &s_queue, sizeof(q))) {
        q.gen = s_queue.gen + 1;
        s_queue = q;
    }
    cJSON_Delete(root);
}

void ui_queue_refresh(void)
{
    if (api_ready()) api_get("/api/music/queue", queue_cb, NULL);
}

// ---- weather ------------------------------------------------------------------------------------

const ui_weather_t *ui_weather(void) { return &s_wx; }

static void wx_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *d = jget(o, "data");
    if (!d) d = o;
    if (st == 200 && cJSON_IsNumber(jget(d, "temp"))) {
        ui_weather_t w = { .valid = true };
        w.temp = jnum(d, "temp", 0);
        w.code = (int)jnum(d, "code", 0);
        cJSON *day = jget(d, "day");
        w.day = cJSON_IsBool(day) ? cJSON_IsTrue(day) : jnum(d, "day", 1) != 0;
        w.wind = jnum(d, "wind", 0);
        strlcpy(w.place, jstr(d, "place"), sizeof(w.place));
        int i = 0;
        cJSON *it;
        cJSON_ArrayForEach(it, jget(d, "days")) {
            if (i == 3) break;
            strlcpy(w.days[i].date, jstr(it, "date"), sizeof(w.days[i].date));
            w.days[i].max = jnum(it, "max", 0);
            w.days[i].min = jnum(it, "min", 0);
            w.days[i].code = (int)jnum(it, "code", 0);
            w.days[i].rain = (int)jnum(it, "rain", 0);
            i++;
        }
        s_wx = w;
    }
    cJSON_Delete(o);
}

void ui_weather_refresh(void)
{
    if (!g_set.weather_place[0]) {
        s_wx.valid = false;
        return;
    }
    if (!api_ready()) return;
    char path[200], place[100];
    snprintf(path, sizeof(path), "/api/weather?lat=%.4f&lon=%.4f&place=%s", g_set.weather_lat, g_set.weather_lon,
             api_esc(g_set.weather_place, place, sizeof(place)));
    api_get(path, wx_cb, NULL);
}

// ---- pages --------------------------------------------------------------------------------------

int ui_page(void) { return s_page; }
bool ui_visible(int p) { return s_page == p && !ui_saver_on(); }

static void layout_page(void)
{
    bool full = k_pages[s_page]->full;
    lv_obj_set_hidden(s_mini, full);
    for (int i = 0; i < P_COUNT; i++) {
        if (!s_roots[i]) continue;
        lv_obj_set_hidden(s_roots[i], i != s_page);
        lv_obj_set_height(s_roots[i], k_pages[i]->full ? PAGE_H_FULL : PAGE_H);
    }
}

void ui_goto(int p)
{
    if (p < 0 || p >= P_COUNT) return;
    if (p == s_page) {
        if (k_pages[p]->show) k_pages[p]->show();   // tapping again refreshes
        return;
    }
    int old = s_page;
    if (old >= 0 && k_pages[old]->hide) k_pages[old]->hide();
    if (old >= 0) lv_obj_set_checked(s_rail_btn[old], false);
    s_page = p;
    lv_obj_set_checked(s_rail_btn[p], true);
    if (!s_built[p]) {
        s_built[p] = true;
        k_pages[p]->build(s_roots[p]);
        if (k_pages[p]->host) k_pages[p]->host();
    }
    layout_page();
    lv_label_set_text(s_title, k_pages[p]->name);
    // the indicator glides to the new item
    lv_anim_t a;
    lv_anim_init(&a);
    lv_anim_set_var(&a, s_rail_ind);
    lv_anim_set_exec_cb(&a, (lv_anim_exec_xcb_t)lv_obj_set_y);
    lv_anim_set_values(&a, lv_obj_get_y(s_rail_ind), lv_obj_get_y(s_rail_btn[p]) + 18);
    lv_anim_set_duration(&a, 180);
    lv_anim_set_path_cb(&a, lv_anim_path_ease_out);
    lv_anim_start(&a);
    if (k_pages[p]->show) k_pages[p]->show();
}

static void rail_cb(lv_event_t *e) { ui_goto((int)(intptr_t)lv_event_get_user_data(e)); }

static void build_rail(void)
{
    s_rail = ui_box(lv_screen_active());
    lv_obj_set_size(s_rail, RAIL_W, UI_H);
    lv_obj_set_style_bg_color(s_rail, lv_color_hex(C_RAIL), 0);
    lv_obj_set_style_bg_opa(s_rail, LV_OPA_COVER, 0);
    lv_obj_set_style_border_side(s_rail, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_width(s_rail, 1, 0);
    lv_obj_set_style_border_color(s_rail, lv_color_hex(C_LINE), 0);

    // the mark: a gradient disc with the wall's dots
    lv_obj_t *logo = ui_box(s_rail);
    lv_obj_set_size(logo, 52, 52);
    lv_obj_set_style_radius(logo, LV_RADIUS_CIRCLE, 0);
    ui_gradient(logo);
    lv_obj_align(logo, LV_ALIGN_TOP_MID, 0, 8);
    lv_obj_t *li = lv_image_create(logo);
    lv_image_set_src(li, icon(IC_WALL, 30));
    lv_obj_center(li);

    s_rail_ind = ui_box(s_rail);
    lv_obj_set_size(s_rail_ind, 5, 50);
    lv_obj_set_style_radius(s_rail_ind, 3, 0);
    lv_obj_set_style_bg_color(s_rail_ind, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_bg_grad_color(s_rail_ind, lv_color_hex(C_ACCENT2), 0);
    lv_obj_set_style_bg_grad_dir(s_rail_ind, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_opa(s_rail_ind, LV_OPA_COVER, 0);
    lv_obj_set_x(s_rail_ind, 0);

    const int top = 76, h = (UI_H - top - 8) / P_COUNT;
    for (int i = 0; i < P_COUNT; i++) {
        lv_obj_t *b = lv_button_create(s_rail);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, RAIL_W - 16, h - 6);
        lv_obj_set_pos(b, 10, top + i * h);
        lv_obj_set_style_radius(b, 16, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_CARD), LV_STATE_CHECKED);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_CHECKED);
        lv_obj_set_style_bg_color(b, lv_color_hex(C_BTN), LV_STATE_PRESSED);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, LV_STATE_PRESSED);
        lv_obj_set_style_text_color(b, lv_color_hex(C_MUTED), 0);
        lv_obj_set_style_text_color(b, lv_color_hex(C_TEXT), LV_STATE_CHECKED);
        lv_obj_set_style_image_recolor(b, lv_color_hex(C_MUTED), 0);
        lv_obj_set_style_image_recolor(b, lv_color_hex(C_ACCENT), LV_STATE_CHECKED);
        lv_obj_set_style_image_recolor_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_flex_flow(b, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(b, 4, 0);
        if (k_pages[i]->sym) {
            lv_obj_t *ic = lv_label_create(b);
            lv_obj_set_style_text_font(ic, F_ICON, 0);
            lv_label_set_text(ic, k_pages[i]->sym);
            lv_obj_set_style_text_color(ic, lv_color_hex(C_ACCENT), LV_STATE_CHECKED);
            lv_obj_set_state_trickle(b, true);
        } else {
            lv_obj_t *ic = lv_image_create(b);
            lv_image_set_src(ic, icon(k_pages[i]->ic, 32));
            lv_obj_set_style_image_recolor(ic, lv_color_hex(C_MUTED), 0);
            lv_obj_set_style_image_recolor(ic, lv_color_hex(C_ACCENT), LV_STATE_CHECKED);
            lv_obj_set_style_image_recolor_opa(ic, LV_OPA_COVER, 0);
            lv_obj_set_state_trickle(b, true);
        }
        lv_obj_t *l = lv_label_create(b);
        lv_obj_set_style_text_font(l, F_SMALL, 0);
        lv_label_set_text(l, k_pages[i]->name);
        lv_obj_add_event_cb(b, rail_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        s_rail_btn[i] = b;
    }
}

static void vol_badge_cb(lv_event_t *e) { ui_goto(P_PLAY); }

static void build_top(void)
{
    s_top = ui_box(lv_screen_active());
    lv_obj_set_size(s_top, PAGE_W, TOP_H);
    lv_obj_set_pos(s_top, RAIL_W, 0);
    lv_obj_t *left = ui_flex(s_top, LV_FLEX_FLOW_ROW, 22);
    lv_obj_set_flex_align(left, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(left, LV_ALIGN_LEFT_MID, PAD + 4, 0);
    s_title = ui_label(left, F_TITLE, C_TEXT, "");
    ui_walls_build(left);

    lv_obj_t *right = ui_flex(s_top, LV_FLEX_FLOW_ROW, 22);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(right, LV_ALIGN_RIGHT_MID, -PAD, 0);

    lv_obj_t *wx = ui_flex(right, LV_FLEX_FLOW_ROW, 6);
    lv_obj_set_flex_align(wx, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_wx_icon = lv_image_create(wx);
    s_wx_temp = ui_label(wx, F_BODYB, C_TEXT, "");

    s_vol_badge = ui_label(right, F_BODY, C_MUTED, "");
    lv_obj_set_clickable(s_vol_badge, true);
    lv_obj_add_event_cb(s_vol_badge, vol_badge_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *link = ui_flex(right, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_flex_align(link, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_link_dot = ui_box(link);
    lv_obj_set_size(s_link_dot, 12, 12);
    lv_obj_set_style_radius(s_link_dot, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_link_dot, LV_OPA_COVER, 0);
    s_link = ui_label(link, F_SMALL, C_MUTED, "verpixeld");

    s_wifi = ui_label(right, F_SMALL, C_MUTED, "");
    s_clock = ui_label(right, F_TITLE, C_TEXT, "--:--");
}

static void update_top(void)
{
    int h, m, s;
    char buf[48];
    if (host_time(&h, &m, &s)) snprintf(buf, sizeof(buf), "%02d:%02d", h, m);
    else {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        if (tm.tm_year > 120) snprintf(buf, sizeof(buf), "%02d:%02d", tm.tm_hour, tm.tm_min);
        else strcpy(buf, "--:--");
    }
    lv_label_set_text(s_clock, buf);

    bool online = host_online();
    bool api = api_ready();
    lv_obj_set_style_bg_color(s_link_dot, lv_color_hex(online ? C_GOOD : api ? C_WARN : C_BAD), 0);
    lv_label_set_text(s_link, online ? "verpixeld" : api ? "verpixeld (no data)" : "offline");

    const char *eth = net_ip();
    if (eth[0]) snprintf(buf, sizeof(buf), LV_SYMBOL_DRIVE " LAN");
    else if (wifi_state() == WIFI_ST_CONNECTED) snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI " %d", wifi_rssi());
    else snprintf(buf, sizeof(buf), LV_SYMBOL_WIFI " –");
    lv_label_set_text(s_wifi, buf);

    ui_vol_t v;
    ui_volume(&v);
    if (v.muted) lv_label_set_text(s_vol_badge, LV_SYMBOL_MUTE);
    else lv_label_set_text_fmt(s_vol_badge, LV_SYMBOL_VOLUME_MAX " %d", v.vol);

    if (s_wx.valid) {
        lv_image_set_src(s_wx_icon, icon(icon_weather(s_wx.code, s_wx.day), 40));
        lv_label_set_text_fmt(s_wx_temp, "%d\xC2\xB0", (int)(s_wx.temp + (s_wx.temp < 0 ? -0.5f : 0.5f)));
        lv_obj_set_hidden(lv_obj_get_parent(s_wx_icon), false);
    } else {
        lv_obj_set_hidden(lv_obj_get_parent(s_wx_icon), true);
    }
}

// ---- mini player --------------------------------------------------------------------------------

static void mini_key_cb(lv_event_t *e) { ui_transport((int)(intptr_t)lv_event_get_user_data(e)); }

static void mini_open_cb(lv_event_t *e) { ui_goto(P_PLAY); }

static void mini_vol_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_VALUE_CHANGED || c == LV_EVENT_RELEASED) {
        int v = lv_slider_get_value(lv_event_get_target_obj(e));
        static int last = -1;
        if (v != last || c == LV_EVENT_RELEASED) {
            last = v;
            ui_volume_set(v);
        }
    }
}

static void mini_mute_cb(lv_event_t *e) { ui_mute_toggle(); }

static void build_mini(void)
{
    s_mini = ui_box(lv_screen_active());
    lv_obj_set_size(s_mini, PAGE_W, MINI_H);
    lv_obj_set_pos(s_mini, RAIL_W, UI_H - MINI_H);
    lv_obj_set_style_bg_color(s_mini, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_bg_opa(s_mini, LV_OPA_COVER, 0);

    s_mini_bar = lv_bar_create(s_mini);
    lv_obj_remove_style_all(s_mini_bar);
    lv_obj_set_size(s_mini_bar, PAGE_W, 4);
    lv_obj_set_style_bg_color(s_mini_bar, lv_color_hex(C_LINE), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_mini_bar, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_bg_color(s_mini_bar, lv_color_hex(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s_mini_bar, lv_color_hex(C_ACCENT2), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(s_mini_bar, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    lv_obj_set_style_bg_opa(s_mini_bar, LV_OPA_COVER, LV_PART_INDICATOR);
    lv_bar_set_range(s_mini_bar, 0, 1000);
    lv_obj_align(s_mini_bar, LV_ALIGN_TOP_LEFT, 0, 0);

    s_mini_pic = ui_pic(s_mini, 70, 70, NULL);
    lv_obj_align(s_mini_pic, LV_ALIGN_LEFT_MID, PAD, 2);
    lv_obj_set_style_radius(s_mini_pic, 12, 0);
    lv_obj_t *ph = lv_label_create(s_mini_pic);
    lv_obj_set_style_text_font(ph, F_ICON, 0);
    lv_obj_set_style_text_color(ph, lv_color_hex(C_MUTED), 0);
    lv_label_set_text(ph, LV_SYMBOL_AUDIO);
    lv_obj_center(ph);
    lv_obj_move_background(ph);
    lv_obj_set_clickable(s_mini_pic, true);
    lv_obj_add_event_cb(s_mini_pic, mini_open_cb, LV_EVENT_CLICKED, NULL);

    lv_obj_t *txt = ui_box(s_mini);
    lv_obj_set_size(txt, 520, 70);
    lv_obj_align(txt, LV_ALIGN_LEFT_MID, PAD + 70 + 18, 2);
    lv_obj_set_clickable(txt, true);
    lv_obj_add_event_cb(txt, mini_open_cb, LV_EVENT_CLICKED, NULL);
    s_mini_title = ui_label(txt, F_BODYB, C_TEXT, "");
    ui_marquee(s_mini_title, 520);
    lv_obj_align(s_mini_title, LV_ALIGN_TOP_LEFT, 0, 8);
    s_mini_sub = ui_label(txt, F_SMALL, C_MUTED, "");
    ui_marquee(s_mini_sub, 520);
    lv_obj_align(s_mini_sub, LV_ALIGN_TOP_LEFT, 0, 40);

    lv_obj_t *ctl = ui_flex(s_mini, LV_FLEX_FLOW_ROW, 12);
    lv_obj_set_flex_align(ctl, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(ctl, LV_ALIGN_RIGHT_MID, -PAD, 2);
    s_mini_prev = ui_icon_btn(ctl, LV_SYMBOL_PREV, 56, mini_key_cb, (void *)KEY_PREV);
    s_mini_play = ui_icon_btn(ctl, LV_SYMBOL_PLAY, 68, mini_key_cb, (void *)KEY_PLAYPAUSE);
    ui_gradient(s_mini_play);
    s_mini_next = ui_icon_btn(ctl, LV_SYMBOL_NEXT, 56, mini_key_cb, (void *)KEY_NEXT);
    lv_obj_t *gap = ui_box(ctl);
    lv_obj_set_size(gap, 14, 1);
    s_mini_mute = ui_icon_btn(ctl, LV_SYMBOL_VOLUME_MAX, 50, mini_mute_cb, NULL);
    s_mini_vol = ui_slider(ctl, 190, 0, 100, mini_vol_cb, NULL);
}

static void set_label(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
}

static void update_mini(void)
{
    ui_now_t n;
    ui_now(&n);
    set_label(s_mini_title, n.playing ? n.title : "Nothing playing");
    set_label(s_mini_sub, n.playing ? n.sub : (host_online() ? "verpixeld is idle" : "Waiting for verpixeld…"));
    lv_label_set_text(lv_obj_get_child(s_mini_play, 0), n.playing && !n.paused ? (n.local ? LV_SYMBOL_STOP : LV_SYMBOL_PAUSE)
                                                                                : LV_SYMBOL_PLAY);
    lv_obj_set_disabled(s_mini_prev, !n.has_prev);
    lv_obj_set_disabled(s_mini_next, !n.has_next && !(s_queue.valid && s_queue.n));
    lv_bar_set_value(s_mini_bar, n.dur_ms ? (int)((uint64_t)n.pos_ms * 1000 / n.dur_ms) : 0, LV_ANIM_OFF);
    ui_vol_t v;
    ui_volume(&v);
    if (!lv_obj_has_state(s_mini_vol, LV_STATE_PRESSED)) lv_slider_set_value(s_mini_vol, v.vol, LV_ANIM_OFF);
    lv_label_set_text(lv_obj_get_child(s_mini_mute, 0), v.muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);

    // the picture of what plays: verpixeld's own (poster, station logo, thumbnail) or the local station's logo
    char key[160];
    snprintf(key, sizeof(key), "%d|%s|%s", n.playing, n.local ? n.station : n.title, n.station);
    if (strcmp(key, s_now_key)) {
        strlcpy(s_now_key, key, sizeof(s_now_key));
        lv_obj_t *img = ui_pic_img(s_mini_pic);
        if (!n.playing) img_set(img, NULL, 0, 0, 0);
        else if (n.local) {
            char st[4], logo[300], t[4], err[4];
            lradio_info(st, sizeof(st), logo, sizeof(logo), t, sizeof(t), err, sizeof(err));
            img_set(img, logo[0] ? logo : NULL, 70, 70, IMG_COVER);
        } else {
            char src[40];
            uint32_t h = 2166136261u;
            for (const char *p = key; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            snprintf(src, sizeof(src), "@current?%08lx", (unsigned long)h);
            img_set(img, src, 70, 70, IMG_COVER);
        }
    }
}

// ---- entry (keyboard) ---------------------------------------------------------------------------

static lv_obj_t *s_entry, *s_entry_ta, *s_entry_title, *s_entry_hints, *s_entry_kb, *s_entry_go;
static ui_text_cb_t s_entry_done, s_entry_typed;
static void (*s_hint_pick)(int);

#define KB_CTRL_W(n) ((lv_buttonmatrix_ctrl_t)(n))
static const char *const kb_lower[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "\xC3\x9F", LV_SYMBOL_BACKSPACE, "\n",
    "q", "w", "e", "r", "t", "z", "u", "i", "o", "p", "\xC3\xBC", "\n",
    "a", "s", "d", "f", "g", "h", "j", "k", "l", "\xC3\xB6", "\xC3\xA4", "\n",
    "ABC", "y", "x", "c", "v", "b", "n", "m", ",", ".", "-", "\n",
    "1#", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};
static const char *const kb_upper[] = {
    "!", "\"", "\xC2\xA7", "$", "%", "&", "/", "(", ")", "=", "?", LV_SYMBOL_BACKSPACE, "\n",
    "Q", "W", "E", "R", "T", "Z", "U", "I", "O", "P", "\xC3\x9C", "\n",
    "A", "S", "D", "F", "G", "H", "J", "K", "L", "\xC3\x96", "\xC3\x84", "\n",
    "abc", "Y", "X", "C", "V", "B", "N", "M", ";", ":", "_", "\n",
    "1#", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};
static const char *const kb_spec[] = {
    "1", "2", "3", "4", "5", "6", "7", "8", "9", "0", "+", LV_SYMBOL_BACKSPACE, "\n",
    "@", "#", "&", "*", "(", ")", "'", "\"", ":", "/", "=", "\n",
    "<", ">", "[", "]", "{", "}", "\\", "|", "~", "^", "%", "\n",
    "abc", "\xE2\x82\xAC", "$", "!", "?", ";", "_", "`", ",", ".", "-", "\n",
    "ABC", LV_SYMBOL_LEFT, " ", LV_SYMBOL_RIGHT, LV_SYMBOL_OK, ""
};
#define F LV_KEYBOARD_CTRL_BUTTON_FLAGS
static const lv_buttonmatrix_ctrl_t kb_ctrl[] = {
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 6 | F,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    6 | F, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4,
    6 | F, 4 | F, 15, 4 | F, 8 | F,   // widths are 1..15: 16 and up set LV_BUTTONMATRIX_CTRL_HIDDEN (bit 4)
};
#undef F

static void entry_finish(bool ok)
{
    if (!s_entry || lv_obj_is_hidden(s_entry)) return;
    char text[160];
    strlcpy(text, lv_textarea_get_text(s_entry_ta), sizeof(text));
    trim(text);
    lv_obj_set_hidden(s_entry, true);
    ui_text_cb_t done = s_entry_done;
    s_entry_done = s_entry_typed = NULL;
    if (ok && done) done(text);
}

void ui_entry_close(void) { if (s_entry) lv_obj_set_hidden(s_entry, true); }

static void entry_btn_cb(lv_event_t *e) { entry_finish((bool)(intptr_t)lv_event_get_user_data(e)); }

static void entry_kb_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c == LV_EVENT_READY) entry_finish(true);
    else if (c == LV_EVENT_CANCEL) entry_finish(false);
}

static void entry_ta_cb(lv_event_t *e)
{
    if (s_entry_typed) {
        char text[160];
        strlcpy(text, lv_textarea_get_text(s_entry_ta), sizeof(text));
        s_entry_typed(text);
    }
}

static void hint_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    void (*pick)(int) = s_hint_pick;
    lv_obj_set_hidden(s_entry, true);
    s_entry_done = s_entry_typed = NULL;
    if (pick) pick(i);
}

static void build_entry(void)
{
    s_entry = ui_box(lv_layer_top());
    lv_obj_set_size(s_entry, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_entry, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_entry, LV_OPA_70, 0);
    lv_obj_set_clickable(s_entry, true);

    lv_obj_t *panel = ui_card(s_entry);
    lv_obj_set_size(panel, 900, 260);
    lv_obj_align(panel, LV_ALIGN_TOP_MID, 0, 24);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_CARD2), 0);
    s_entry_title = ui_label(panel, F_TITLE, C_TEXT, "");
    lv_obj_align(s_entry_title, LV_ALIGN_TOP_LEFT, 4, 0);

    s_entry_ta = lv_textarea_create(panel);
    lv_textarea_set_one_line(s_entry_ta, true);
    lv_obj_set_size(s_entry_ta, 860 - 260, 62);
    lv_obj_align(s_entry_ta, LV_ALIGN_TOP_LEFT, 0, 50);
    lv_obj_set_style_text_font(s_entry_ta, F_BODY, 0);
    lv_obj_set_style_bg_color(s_entry_ta, lv_color_hex(C_BG), 0);
    lv_obj_set_style_text_color(s_entry_ta, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_border_color(s_entry_ta, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_radius(s_entry_ta, 14, 0);
    lv_obj_set_style_pad_top(s_entry_ta, 16, 0);
    lv_obj_set_style_pad_left(s_entry_ta, 16, 0);
    lv_obj_add_event_cb(s_entry_ta, entry_ta_cb, LV_EVENT_VALUE_CHANGED, NULL);

    s_entry_go = ui_btn(panel, NULL, "OK", entry_btn_cb, (void *)1);
    lv_obj_set_size(s_entry_go, 130, 62);
    ui_on(s_entry_go, true);
    lv_obj_align(s_entry_go, LV_ALIGN_TOP_RIGHT, -122, 50);
    lv_obj_set_flex_align(s_entry_go, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_t *cancel = ui_btn(panel, NULL, "Cancel", entry_btn_cb, (void *)0);
    lv_obj_set_size(cancel, 112, 62);
    lv_obj_set_flex_align(cancel, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(cancel, LV_ALIGN_TOP_RIGHT, 0, 50);

    s_entry_hints = ui_flex(panel, LV_FLEX_FLOW_ROW_WRAP, 10);
    lv_obj_set_width(s_entry_hints, 860);
    lv_obj_align(s_entry_hints, LV_ALIGN_TOP_LEFT, 0, 132);

    s_entry_kb = lv_keyboard_create(s_entry);
    lv_obj_set_size(s_entry_kb, UI_W, 420);
    lv_obj_align(s_entry_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_keyboard_set_map(s_entry_kb, LV_KEYBOARD_MODE_TEXT_LOWER, kb_lower, kb_ctrl);
    lv_keyboard_set_map(s_entry_kb, LV_KEYBOARD_MODE_TEXT_UPPER, kb_upper, kb_ctrl);
    lv_keyboard_set_map(s_entry_kb, LV_KEYBOARD_MODE_SPECIAL, kb_spec, kb_ctrl);
    lv_keyboard_set_textarea(s_entry_kb, s_entry_ta);
    lv_obj_set_style_text_font(s_entry_kb, F_BODY, LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_entry_kb, lv_color_hex(C_RAIL), 0);
    lv_obj_set_style_bg_color(s_entry_kb, lv_color_hex(C_BTN), LV_PART_ITEMS);
    lv_obj_set_style_text_color(s_entry_kb, lv_color_hex(C_TEXT), LV_PART_ITEMS);
    lv_obj_set_style_bg_color(s_entry_kb, lv_color_hex(0x2a3550), LV_PART_ITEMS | LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(s_entry_kb, lv_color_hex(C_ACCENT), LV_PART_ITEMS | LV_STATE_PRESSED);
    lv_obj_set_style_radius(s_entry_kb, 10, LV_PART_ITEMS);
    lv_obj_set_style_border_width(s_entry_kb, 0, 0);
    lv_obj_set_style_pad_all(s_entry_kb, 10, 0);
    lv_obj_set_style_pad_gap(s_entry_kb, 8, 0);
    lv_obj_add_event_cb(s_entry_kb, entry_kb_cb, LV_EVENT_ALL, NULL);
    lv_obj_set_hidden(s_entry, true);
}

void ui_entry(const char *title, const char *value, const char *action, ui_text_cb_t done, ui_text_cb_t typed)
{
    lv_label_set_text(s_entry_title, title);
    s_entry_done = NULL;
    s_entry_typed = NULL;
    lv_textarea_set_text(s_entry_ta, value ? value : "");
    s_entry_done = done;
    s_entry_typed = typed;
    ui_text(s_entry_go, action ? action : "OK");
    lv_obj_clean(s_entry_hints);
    lv_keyboard_set_mode(s_entry_kb, LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_set_hidden(s_entry, false);
    lv_obj_move_foreground(s_entry);
    lv_obj_set_focused(s_entry_ta, true);
}

void ui_entry_hints(const char *const *items, int n, void (*pick)(int))
{
    if (!s_entry || lv_obj_is_hidden(s_entry)) return;
    lv_obj_clean(s_entry_hints);
    s_hint_pick = pick;
    for (int i = 0; i < n && i < 6; i++) {
        lv_obj_t *c = ui_chip(s_entry_hints, items[i], hint_cb, (void *)(intptr_t)i);
        lv_obj_t *l = lv_obj_get_child(c, 0);
        ui_dots(l);
        lv_obj_set_style_max_width(l, 400, 0);
    }
}

// ---- pick list ----------------------------------------------------------------------------------

static lv_obj_t *s_pick, *s_pick_title, *s_pick_list;
static void (*s_pick_cb)(int);

static void pick_close_cb(lv_event_t *e)
{
    if (lv_event_get_target_obj(e) == lv_event_get_current_target_obj(e)) lv_obj_set_hidden(s_pick, true);
}

static void pick_row_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_obj_set_hidden(s_pick, true);
    if (s_pick_cb) s_pick_cb(i);
}

static void build_pick(void)
{
    s_pick = ui_box(lv_layer_top());
    lv_obj_set_size(s_pick, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_pick, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_pick, LV_OPA_60, 0);
    lv_obj_set_clickable(s_pick, true);
    lv_obj_add_event_cb(s_pick, pick_close_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *panel = ui_card(s_pick);
    lv_obj_set_size(panel, 640, 620);
    lv_obj_center(panel);
    lv_obj_set_style_bg_color(panel, lv_color_hex(C_CARD2), 0);
    lv_obj_set_clickable(panel, true);
    s_pick_title = ui_label(panel, F_TITLE, C_TEXT, "");
    lv_obj_align(s_pick_title, LV_ALIGN_TOP_LEFT, 6, 4);
    s_pick_list = ui_scroll(panel, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_size(s_pick_list, LV_PCT(100), 530);
    lv_obj_align(s_pick_list, LV_ALIGN_TOP_LEFT, 0, 52);
    lv_obj_set_hidden(s_pick, true);
}

void ui_pick(const char *title, const char *const *labels, const char *const *metas, int n, int on, void (*pick)(int))
{
    lv_label_set_text(s_pick_title, title);
    lv_obj_clean(s_pick_list);
    s_pick_cb = pick;
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = ui_btn(s_pick_list, NULL, NULL, pick_row_cb, (void *)(intptr_t)i);
        lv_obj_set_width(b, LV_PCT(100));
        lv_obj_set_style_radius(b, 14, 0);
        lv_obj_set_flex_align(b, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_t *l = ui_label(b, F_BODY, C_TEXT, labels[i]);
        ui_dots(l);
        lv_obj_set_flex_grow(l, 1);
        if (metas && metas[i] && metas[i][0]) ui_label(b, F_SMALL, C_MUTED, metas[i]);
        if (i == on) ui_on(b, true);
    }
    lv_obj_set_hidden(s_pick, false);
    lv_obj_move_foreground(s_pick);
}

// ---- backlight, saver ---------------------------------------------------------------------------

static bool s_saver;
static int s_bl_last = -1;
static bool s_dark;            // "Screen off": backlight off until a touch
static lv_obj_t *s_dark_cover;  // takes that touch, so it only wakes the screen

void ui_backlight_apply(void)
{
    int pb = g_host.panel_bright;
    int v = g_set.screen;
    if (pb > 0 && pb <= 100 && host_online()) v = v * pb / 100;
    if (ui_alert_active()) v = 100;
    if (v < 3) v = 3;
    if (s_dark && !ui_alert_active()) v = 0;
    if (v != s_bl_last) {
        s_bl_last = v;
        display_backlight(v);
    }
}

bool ui_saver_on(void) { return s_saver; }

static void dark_end(void)
{
    if (!s_dark) return;
    s_dark = false;
    lv_obj_set_hidden(s_dark_cover, true);
    lv_display_trigger_activity(NULL);
    ui_backlight_apply();
}

static void dark_cb(lv_event_t *e) { dark_end(); }   // on release: the whole touch stays on the cover

void ui_screen_off(void)
{
    if (!s_dark_cover) {
        s_dark_cover = ui_box(lv_layer_top());
        lv_obj_set_size(s_dark_cover, UI_W, UI_H);
        lv_obj_set_style_bg_color(s_dark_cover, lv_color_hex(0x000000), 0);
        lv_obj_set_style_bg_opa(s_dark_cover, LV_OPA_COVER, 0);
        lv_obj_add_flag(s_dark_cover, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(s_dark_cover, dark_cb, LV_EVENT_RELEASED, NULL);
    }
    ui_saver(false);
    s_dark = true;
    lv_obj_set_hidden(s_dark_cover, false);
    lv_obj_move_foreground(s_dark_cover);
    ui_backlight_apply();
}

bool ui_screen_dark(void) { return s_dark; }

static bool s_saver_hold;
void ui_saver_hold(bool hold) { s_saver_hold = hold; }

void ui_saver(bool on)
{
    if (on == s_saver) return;
    s_saver = on;
    if (on) ui_walls_close();
    saver_show(on);
    if (!on) lv_display_trigger_activity(NULL);
}

// ---- another wall -------------------------------------------------------------------------------

// verpixeld sends the address of the wall that controls this panel. A new one is another wall: what the pages know
// belongs to the former one. The visible page loads a moment later, after answers that were still on their way.
static void wall_check(void)
{
    static char base[200];
    static int wait;
    if (wait && --wait == 0) {
        if (k_pages[s_page]->show) k_pages[s_page]->show();
        ui_walls_changed();
    }
    const char *now = api_base();
    if (!now[0] || !strcmp(now, base)) return;
    bool first = !base[0];
    strlcpy(base, now, sizeof(base));
    if (first) return;
    ESP_LOGI(TAG, "another wall: %s", base);
    lv_obj_set_hidden(s_pick, true);   // a choice or an entry was for the former wall
    s_entry_done = s_entry_typed = NULL;
    ui_entry_close();
    uint32_t gen = s_queue.gen + 1;
    memset(&s_queue, 0, sizeof(s_queue));
    s_queue.gen = gen;
    s_vol_busy_until = 0;
    for (int i = 0; i < P_COUNT; i++)
        if (s_built[i] && k_pages[i]->wall) k_pages[i]->wall();
    wait = 6;   // x 125 ms
}

// ---- timer --------------------------------------------------------------------------------------

static void tick_cb(lv_timer_t *t)
{
    static uint32_t n;
    n++;
    g_ticks++;
    g_where = "tick: wifi";
    if (s_wifi_changed) {
        s_wifi_changed = false;
        ui_more_wifi_changed();
    }
    g_where = "tick: walls";
    wall_check();
    if (n % 8 == 4) ui_walls_tick();
    uint32_t ver = g_host.version;
    if (ver != s_host_ver) {
        s_host_ver = ver;
        // verpixeld starts playing something (not only a camera's sound): the panel's own radio makes way
        static int last_state = -1;
        int st = g_host.state;
        if (lradio_state() != LR_OFF && st == PS_PLAYING && last_state >= 0 && last_state != PS_PLAYING) {
            if (lradio_active()) ui_toast("verpixeld plays: panel radio off");
            lradio_stop();
        }
        last_state = st;
        g_where = "tick: host pages";
        for (int i = 0; i < P_COUNT; i++)
            if (s_built[i] && k_pages[i]->host) k_pages[i]->host();
        g_where = "tick: backlight";
        ui_backlight_apply();
    }
    static uint32_t lr_gen, q_gen;
    if (lradio_gen() != lr_gen || s_queue.gen != q_gen) {
        lr_gen = lradio_gen();
        q_gen = s_queue.gen;
        for (int i = 0; i < P_COUNT; i++)
            if (s_built[i] && k_pages[i]->host) k_pages[i]->host();
    }
    if (n % 2 == 0) {   // 4 per second
        g_where = "tick: page";
        if (s_saver) saver_tick();
        else if (s_page >= 0 && k_pages[s_page]->tick) k_pages[s_page]->tick();
        g_where = "tick: mini";
        if (!lv_obj_is_hidden(s_mini)) update_mini();
    }
    if (n % 8 == 0) {   // once a second
        g_where = "tick: top";
        update_top();
        g_where = "tick: backlight2";
        ui_backlight_apply();
        uint32_t idle = lv_display_get_inactive_time(NULL);
        if (s_dark && ui_alert_active()) dark_end();   // the doorbell: the screen comes on
        if (!s_saver && !s_dark && !s_saver_hold && !ui_alert_active() && g_set.saver_seconds > 0 && idle > (uint32_t)g_set.saver_seconds * 1000 &&
            lv_obj_is_hidden(s_entry) && lv_obj_is_hidden(s_pick))
            ui_saver(true);
    }
    g_where = "tick: alert";
    ui_alert_tick();
    g_where = "tick: polls";
    if (n % 24 == 5) {   // every 3 s
        if (api_ready()) {
            if (esp_timer_get_time() > s_vol_busy_until) api_get("/api/media/status?lite=true", vol_cb, NULL);
            ui_queue_refresh();
        } else {
            s_vol.remote = false;
        }
    }
    static int64_t wx_at = -1;
    int64_t now = esp_timer_get_time();
    if (api_ready() && g_set.weather_place[0] && (wx_at < 0 || now - wx_at > 600000000LL || (!s_wx.valid && now - wx_at > 30000000))) {
        wx_at = now;
        ui_weather_refresh();
    }
    g_where = "lvgl";
}

void ui_wifi_state_changed(wifi_state_t st) { s_wifi_changed = true; }

void ui_init(void)
{
    lvgl_port_lock(0);
    theme_init();
    s_vol.vol = g_set.volume;
    build_rail();
    build_top();
    for (int i = 0; i < P_COUNT; i++) {
        s_roots[i] = ui_box(lv_screen_active());
        lv_obj_set_pos(s_roots[i], RAIL_W, TOP_H);
        lv_obj_set_size(s_roots[i], PAGE_W, PAGE_H);
        lv_obj_set_hidden(s_roots[i], true);
    }
    build_mini();

    s_toast = ui_box(lv_layer_top());
    lv_obj_set_size(s_toast, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(s_toast, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_opa(s_toast, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_toast, 2, 0);
    lv_obj_set_style_pad_hor(s_toast, 28, 0);
    lv_obj_set_style_pad_ver(s_toast, 14, 0);
    lv_obj_align(s_toast, LV_ALIGN_BOTTOM_MID, RAIL_W / 2, -MINI_H - 20);
    s_toast_lbl = ui_label(s_toast, F_BODY, C_TEXT, "");
    lv_obj_set_style_max_width(s_toast_lbl, 900, 0);
    lv_label_set_long_mode(s_toast_lbl, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(s_toast, true);
    s_toast_timer = lv_timer_create(toast_hide, 2600, NULL);
    lv_timer_pause(s_toast_timer);

    build_entry();
    build_pick();
    saver_build();
    ui_alert_build();
    ui_goto(P_PLAY);
    update_top();
    lv_timer_create(tick_cb, 125, NULL);
    lvgl_port_unlock();
    ESP_LOGI(TAG, "UI ready");
}
