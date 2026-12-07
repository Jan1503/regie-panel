// The screensaver over everything, in three looks (MORE > Screen):
//   wall    the wall's picture over the whole screen (the clock small in a corner)
//   music   the cover, title and station big, the spectrum under it (verpixeld plays sound only, a radio,
//           or the panel's own radio)
//   clock   the time huge, the date, the weather now and the next days, what plays in one line
// "auto" picks music for sound, the wall when its picture comes, else the clock; "clock" and "wall" stay.
// The clock moves a little every minute against burn-in. A tap ends it, and the touch that ends it does
// nothing else: the screen keeps swallowing touches for a moment after it went (see memory: wake tap).
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "ui.h"
#include "host.h"
#include "img.h"
#include "lradio.h"
#include "audio.h"
#include "spectrum.h"
#include "settings.h"
#include "wallpic.h"
#include "display.h"
#include "esp_timer.h"
#include "esp_log.h"

#define COVER   460
#define SPEC_H  150

enum { V_NONE, V_WALL, V_MUSIC, V_CLOCK };

static lv_obj_t *s_root, *s_wall, *s_wall_img, *s_wall_clock;
static lv_obj_t *s_music, *s_cover, *s_m_badge, *s_m_title, *s_m_sub, *s_m_clock;
static lv_obj_t *s_clock, *s_c_time, *s_c_date, *s_c_wx, *s_c_wx_icon, *s_c_temp, *s_c_wx_txt, *s_c_days[3];
static lv_obj_t *s_c_now;
static lv_obj_t *s_spec;
static lv_timer_t *s_spec_timer, *s_shield_timer, *s_wall_timer;
static wallpic_t s_pic;
static int s_view = V_NONE;
static char s_pic_key[200];
static uint32_t s_wx_seen;
static bool s_shield;

// ---- helpers ------------------------------------------------------------------------------------

static void clock_text(char *out, size_t cap)
{
    int h, m, s;
    if (host_time(&h, &m, &s)) {
        snprintf(out, cap, "%02d:%02d", h, m);
        return;
    }
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year > 120) snprintf(out, cap, "%02d:%02d", tm.tm_hour, tm.tm_min);
    else strlcpy(out, "--:--", cap);
}

static void date_text(char *out, size_t cap)
{
    static const char *const wd[7] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
    static const char *const mo[12] = { "January", "February", "March", "April", "May", "June", "July", "August",
                                        "September", "October", "November", "December" };
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year > 120) snprintf(out, cap, "%s, %d %s", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon]);
    else out[0] = 0;
}

static lv_obj_t *layer(void)
{
    lv_obj_t *o = ui_box(s_root);
    lv_obj_set_size(o, UI_W, UI_H);
    lv_obj_remove_flag(o, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_hidden(o, true);
    return o;
}

// ---- spectrum -----------------------------------------------------------------------------------

static void spec_cb(lv_timer_t *t)
{
    if (lv_obj_is_hidden(s_spec)) return;
    uint8_t lv[SPEC_BANDS];
    spectrum_get(lv);
    ui_spectrum_set(s_spec, lv);
}

static void build_spec(void)
{
    s_spec = ui_spectrum(s_root, UI_W - 160, SPEC_H, 8, 4, 6, 0, LV_OPA_70, false);
    lv_obj_remove_flag(s_spec, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_align(s_spec, LV_ALIGN_BOTTOM_MID, 0, -30);
    lv_obj_set_hidden(s_spec, true);
}

// ---- views --------------------------------------------------------------------------------------

static void build_wall(void)
{
    s_wall = layer();
    s_wall_img = lv_image_create(s_wall);
    lv_obj_center(s_wall_img);
    s_wall_clock = ui_label(s_wall, F_TITLE, C_TEXT, "");
    lv_obj_set_style_text_opa(s_wall_clock, LV_OPA_70, 0);
    lv_obj_align(s_wall_clock, LV_ALIGN_TOP_RIGHT, -28, 20);
}

static void build_music(void)
{
    s_music = layer();
    lv_obj_t *f = ui_pic(s_music, COVER, COVER, NULL);
    lv_obj_set_style_radius(f, 28, 0);
    lv_obj_set_style_shadow_width(f, 60, 0);
    lv_obj_set_style_shadow_color(f, lv_color_hex(C_ACCENT2), 0);
    lv_obj_set_style_shadow_opa(f, LV_OPA_40, 0);
    lv_obj_set_pos(f, 90, 70);
    lv_obj_t *note = ui_label(f, &lv_font_montserrat_48, C_LINE, LV_SYMBOL_AUDIO);
    lv_obj_center(note);
    lv_obj_move_background(note);
    s_cover = f;
    const int x = 90 + COVER + 60, w = UI_W - x - 70;
    s_m_badge = ui_label(s_music, F_SMALL, C_TEXT, "");
    ui_gradient(s_m_badge);
    lv_obj_set_style_radius(s_m_badge, 8, 0);
    lv_obj_set_style_pad_hor(s_m_badge, 12, 0);
    lv_obj_set_style_pad_ver(s_m_badge, 4, 0);
    lv_obj_set_pos(s_m_badge, x, 130);
    s_m_title = ui_label(s_music, F_H1, C_TEXT, "");
    lv_obj_set_width(s_m_title, w);
    lv_label_set_long_mode(s_m_title, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_max_height(s_m_title, 160, 0);
    lv_obj_set_pos(s_m_title, x, 180);
    s_m_sub = ui_label(s_music, F_TITLE, C_MUTED, "");
    lv_obj_set_width(s_m_sub, w);
    lv_label_set_long_mode(s_m_sub, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align_to(s_m_sub, s_m_title, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 18);
    s_m_clock = ui_label(s_music, F_BIG, C_TEXT, "");
    lv_obj_set_style_text_opa(s_m_clock, LV_OPA_60, 0);
    lv_obj_set_pos(s_m_clock, x, 420);
}

static void build_clock(void)
{
    s_clock = layer();
    s_c_time = ui_label(s_clock, F_CLOCK, C_TEXT, "--:--");
    lv_obj_align(s_c_time, LV_ALIGN_TOP_MID, 0, 60);
    s_c_date = ui_label(s_clock, F_TITLE, C_MUTED, "");
    lv_obj_align_to(s_c_date, s_c_time, LV_ALIGN_OUT_BOTTOM_MID, 0, 0);

    s_c_wx = ui_flex(s_clock, LV_FLEX_FLOW_ROW, 28);
    lv_obj_set_flex_align(s_c_wx, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_align(s_c_wx, LV_ALIGN_TOP_MID, 0, 400);
    s_c_wx_icon = lv_image_create(s_c_wx);
    lv_obj_t *now = ui_flex(s_c_wx, LV_FLEX_FLOW_COLUMN, 0);
    s_c_temp = ui_label(now, F_BIG, C_TEXT, "");
    s_c_wx_txt = ui_label(now, F_BODY, C_MUTED, "");
    lv_obj_t *sep = ui_box(s_c_wx);
    lv_obj_set_size(sep, 2, 110);
    lv_obj_set_style_bg_color(sep, lv_color_hex(C_LINE), 0);
    lv_obj_set_style_bg_opa(sep, LV_OPA_COVER, 0);
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = ui_flex(s_c_wx, LV_FLEX_FLOW_COLUMN, 4);
        lv_obj_set_flex_align(d, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_width(d, 130);
        ui_label(d, F_BODYB, C_MUTED, "");
        lv_image_create(d);
        ui_label(d, F_BODY, C_TEXT, "");
        s_c_days[i] = d;
    }
    lv_obj_set_hidden(s_c_wx, true);

    s_c_now = ui_label(s_clock, F_TITLE, C_TEXT, "");
    lv_obj_set_width(s_c_now, UI_W - 200);
    lv_obj_set_style_text_align(s_c_now, LV_TEXT_ALIGN_CENTER, 0);
    lv_label_set_long_mode(s_c_now, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_align(s_c_now, LV_ALIGN_BOTTOM_MID, 0, -50);
}

static void update_weather(void)
{
    const ui_weather_t *w = ui_weather();
    bool show = w->valid && g_set.weather_place[0];
    lv_obj_set_hidden(s_c_wx, !show);
    if (!show) return;
    lv_image_set_src(s_c_wx_icon, icon(icon_weather(w->code, w->day), 128));
    lv_label_set_text_fmt(s_c_temp, "%d\xC2\xB0", (int)(w->temp + (w->temp < 0 ? -0.5f : 0.5f)));
    lv_label_set_text_fmt(s_c_wx_txt, "%s \xC2\xB7 %s", weather_text(w->code), w->place[0] ? w->place : g_set.weather_place);
    static const char *const wd[7] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    for (int i = 0; i < 3; i++) {
        lv_obj_t *d = s_c_days[i];
        int y, mo, da;
        const char *name = i == 0 ? "Today" : "";
        char nb[8];
        if (i && sscanf(w->days[i].date, "%d-%d-%d", &y, &mo, &da) == 3) {
            struct tm tm = { .tm_year = y - 1900, .tm_mon = mo - 1, .tm_mday = da, .tm_hour = 12 };
            mktime(&tm);
            strlcpy(nb, wd[tm.tm_wday % 7], sizeof(nb));
            name = nb;
        }
        lv_label_set_text(lv_obj_get_child(d, 0), name);
        lv_image_set_src(lv_obj_get_child(d, 1), icon(icon_weather(w->days[i].code, true), 56));
        lv_label_set_text_fmt(lv_obj_get_child(d, 2), "%d\xC2\xB0 / %d\xC2\xB0", (int)(w->days[i].max + 0.5f),
                              (int)(w->days[i].min + (w->days[i].min < 0 ? -0.5f : 0.5f)));
    }
}

// ---- choosing and updating ----------------------------------------------------------------------

static bool sound_only(const ui_now_t *n)
{
    if (!n->playing) return false;
    if (n->local || n->radio) return true;
    host_lock();
    int flags = g_host.flags;
    host_unlock();
    return flags & HF_AUDIO_ONLY;
}

static int choose(const ui_now_t *n)
{
    const char *m = g_set.saver_mode;
    bool wall = wallpic_fresh(&s_pic, 4000) || host_jpeg_bytes() > 0;
    if (!strcmp(m, "clock")) return V_CLOCK;
    if (!strcmp(m, "wall")) return wall ? V_WALL : V_CLOCK;
    if (sound_only(n)) return V_MUSIC;
    if (wall && host_online()) {
        host_lock();
        bool on = g_host.flags & HF_WALL_ON;
        host_unlock();
        if (on) return V_WALL;
    }
    return V_CLOCK;
}

static void update_music(const ui_now_t *n)
{
    lv_label_set_text(s_m_badge, n->local ? "PANEL RADIO" : n->radio ? "RADIO" : "MUSIC");
    lv_label_set_text(s_m_title, n->title[0] ? n->title : n->station);
    lv_label_set_text(s_m_sub, n->sub);
    lv_obj_align_to(s_m_sub, s_m_title, LV_ALIGN_OUT_BOTTOM_LEFT, 0, 18);
    char key[200];
    snprintf(key, sizeof(key), "%d|%s|%s", n->local, n->local ? "" : n->title, n->station);
    if (strcmp(key, s_pic_key)) {
        strlcpy(s_pic_key, key, sizeof(s_pic_key));
        lv_obj_t *img = ui_pic_img(s_cover);
        if (n->local) {
            char st[4], logo[300], tt[4], err[4];
            lradio_info(st, sizeof(st), logo, sizeof(logo), tt, sizeof(tt), err, sizeof(err));
            img_set(img, logo[0] ? logo : NULL, COVER, COVER, 0);
        } else {
            uint32_t h = 2166136261u;
            for (const char *p = key; *p; p++) h = (h ^ (uint8_t)*p) * 16777619u;
            char src[40];
            snprintf(src, sizeof(src), "@current?%08lx", (unsigned long)h);
            img_set(img, src, COVER, COVER, IMG_COVER);
        }
    }
}

static void place_clock(void)
{
    // a few pixels further every minute, against burn-in
    static const int16_t dx[8] = { 0, 24, 40, 24, 0, -24, -40, -24 }, dy[8] = { 0, 10, 20, 30, 20, 10, 0, -10 };
    int k = (int)(esp_timer_get_time() / 60000000) % 8;
    lv_obj_align(s_c_time, LV_ALIGN_TOP_MID, dx[k], 50 + dy[k]);
    lv_obj_align_to(s_c_date, s_c_time, LV_ALIGN_OUT_BOTTOM_MID, 0, -6);
    lv_obj_align(s_c_wx, LV_ALIGN_TOP_MID, dx[k] / 2, 410 + dy[k]);
}

static void update(void)
{
    ui_now_t n;
    ui_now(&n);
    int v = choose(&n);
    if (v != s_view) {
        host_lock();
        int fl = g_host.flags;
        host_unlock();
        ESP_LOGI("saver", "view %d (mode %s, jpeg %u bytes, online %d, flags 0x%x, sound only %d)", v, g_set.saver_mode,
                 (unsigned)host_jpeg_bytes(), host_online(), fl, sound_only(&n));
        s_view = v;
        lv_obj_set_hidden(s_wall, v != V_WALL);
        lv_obj_set_hidden(s_music, v != V_MUSIC);
        lv_obj_set_hidden(s_clock, v != V_CLOCK);
        s_pic_key[0] = 0;
        s_pic.serial = 0;   // show the newest wall picture at once
        s_pic.bw = s_pic.bh = 0;
        // wall: the pictures go straight into the frame buffer, LVGL stays out of it (no clock, no spectrum)
        display_hold(v == V_WALL);
        lv_timer_set_period(s_wall_timer, 20);
        if (v == V_WALL) lv_timer_resume(s_wall_timer);
        else lv_timer_pause(s_wall_timer);
    }
    char t[16];
    clock_text(t, sizeof(t));
    audio_stats_t a;
    audio_stats(&a);
    bool sound = (n.playing && !n.paused) && (a.live || n.local);
    lv_obj_set_hidden(s_spec, !(g_set.saver_spectrum && sound && v == V_MUSIC));
    switch (v) {
    case V_WALL:
        break;
    case V_MUSIC:
        update_music(&n);
        lv_label_set_text(s_m_clock, t);
        break;
    case V_CLOCK: {
        lv_label_set_text(s_c_time, t);
        char d[48];
        date_text(d, sizeof(d));
        lv_label_set_text(s_c_date, d);
        const ui_weather_t *w = ui_weather();
        uint32_t wk = (uint32_t)(w->temp * 10) ^ (uint32_t)w->code << 16 ^ (uint32_t)w->valid << 30;
        if (wk != s_wx_seen || lv_obj_is_hidden(s_c_wx) == (w->valid && g_set.weather_place[0])) {
            s_wx_seen = wk;
            update_weather();
        }
        if (n.playing) {
            char line[260];
            snprintf(line, sizeof(line), "%s %s%s%s", n.paused ? LV_SYMBOL_PAUSE : LV_SYMBOL_PLAY,
                     n.title[0] ? n.title : n.station, n.sub[0] ? "  \xC2\xB7  " : "", n.sub);
            lv_label_set_text(s_c_now, line);
        } else {
            lv_label_set_text(s_c_now, "");
        }
        place_clock();
        break;
    }
    }
}

// ---- touch --------------------------------------------------------------------------------------

static void wall_cb(lv_timer_t *t)
{
    static int n;
    static int64_t t0, busy;
    if (s_view != V_WALL) return;
    int64_t a = esp_timer_get_time();
    if (wallpic_blit(&s_pic, UI_W, UI_H)) {
        n++;
        busy += esp_timer_get_time() - a;
    }
    if (a - t0 > 10000000) {
        if (t0 && n) ESP_LOGI("saver", "wall %.1f fps, %lld ms per picture", n * 1e6 / (a - t0), busy / n / 1000);
        t0 = a;
        n = 0;
        busy = 0;
    }
}

static void shield_end(lv_timer_t *t)
{
    lv_timer_pause(t);
    s_shield = false;
    if (!ui_saver_on()) lv_obj_set_hidden(s_root, true);
}

// The touch that wakes the screen ends on the saver (it was pressed there), and touches right after it
// still land on the empty saver: nothing under it gets them.
static void touch_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_RELEASED || s_shield) return;
    ui_saver(false);
}

// ---- interface ----------------------------------------------------------------------------------

void saver_build(void)
{
    s_root = ui_box(lv_layer_top());
    lv_obj_set_size(s_root, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_root, lv_color_hex(0x000000), 0);
    lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
    lv_obj_add_flag(s_root, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_event_cb(s_root, touch_cb, LV_EVENT_ALL, NULL);
    build_wall();
    build_music();
    build_clock();
    build_spec();
    lv_obj_set_hidden(s_root, true);
    s_spec_timer = lv_timer_create(spec_cb, 40, NULL);
    lv_timer_pause(s_spec_timer);
    s_wall_timer = lv_timer_create(wall_cb, 20, NULL);
    lv_timer_pause(s_wall_timer);
    lv_obj_set_hidden(s_wall_img, true);
    lv_obj_set_hidden(s_wall_clock, true);
    s_shield_timer = lv_timer_create(shield_end, 700, NULL);
    lv_timer_pause(s_shield_timer);
}

void saver_show(bool on)
{
    if (on) {
        lv_timer_pause(s_shield_timer);
        s_shield = false;
        lv_obj_set_style_bg_opa(s_root, LV_OPA_COVER, 0);
        for (uint32_t i = 0; i < lv_obj_get_child_count(s_root); i++) lv_obj_set_hidden(lv_obj_get_child(s_root, i), true);
        s_view = V_NONE;
        lv_obj_set_hidden(s_root, false);
        lv_obj_move_foreground(s_root);
        update();
        lv_timer_resume(s_spec_timer);
    } else {
        lv_timer_pause(s_spec_timer);
        lv_timer_pause(s_wall_timer);
        display_hold(false);
        // an empty, see-through shield for a moment, then gone
        for (uint32_t i = 0; i < lv_obj_get_child_count(s_root); i++) lv_obj_set_hidden(lv_obj_get_child(s_root, i), true);
        lv_obj_set_style_bg_opa(s_root, LV_OPA_TRANSP, 0);
        s_view = V_NONE;
        s_shield = true;
        lv_timer_reset(s_shield_timer);
        lv_timer_resume(s_shield_timer);
    }
}

void saver_tick(void) { update(); }
