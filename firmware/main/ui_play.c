// PLAY: what plays, big. The cover (verpixeld's own picture of it; the 80x80 PixTone cover until that is
// there), a live spectrum of what this panel plays, title and artist, seekable progress, transport, volume,
// Remember, the film's audio track and what the shared queue plays next. A tap on the cover starts the
// screensaver.
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"
#include "lradio.h"
#include "spectrum.h"

#define COVER 404
#define COL2_X (PAD + COVER + 36)
#define COL2_W (PAGE_W - COL2_X - PAD - 8)

static lv_obj_t *s_cover, *s_small, *s_badge, *s_state, *s_title, *s_sub, *s_seek, *s_pos, *s_dur;
static lv_obj_t *s_shuffle, *s_prev, *s_play, *s_next, *s_repeat, *s_stop, *s_mute, *s_vol, *s_vol_lbl;
static lv_obj_t *s_save, *s_track, *s_video, *s_sleep, *s_next_box, *s_next_list, *s_next_head;
static lv_obj_t *s_spec;
static lv_timer_t *s_spec_timer;
static lv_image_dsc_t s_small_dsc;
static uint32_t s_cover_gen = UINT32_MAX;
static char s_pic_key[160], s_track_key[160];
static uint32_t s_queue_gen = UINT32_MAX;

typedef struct { int index; char label[80]; } track_t;
static track_t s_tracks[12];
static int s_ntracks, s_track_sel;

#define SPEC_H 210
#define SPEC_Y (20 + COVER + 34)

// ---- actions ------------------------------------------------------------------------------------

static void key_cb(lv_event_t *e)
{
    ui_transport((int)(intptr_t)lv_event_get_user_data(e));
}

static void cover_cb(lv_event_t *e) { ui_saver(true); }

static void seek_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) != LV_EVENT_RELEASED) return;
    ui_key(KEY_SEEK, lv_slider_get_value(s_seek));
}

static void vol_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    if (c != LV_EVENT_VALUE_CHANGED && c != LV_EVENT_RELEASED) return;
    int v = lv_slider_get_value(s_vol);
    lv_label_set_text_fmt(s_vol_lbl, "%d", v);
    ui_volume_set(v);
}

static void mute_cb(lv_event_t *e) { ui_mute_toggle(); }

static void saved_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "Nothing to remember");
    else {
        const char *t = jstr(jget(o, "song"), "title");
        ui_toast("Remembered: %s", t[0] ? t : "this song");
    }
    cJSON_Delete(o);
}

static void save_cb(lv_event_t *e)
{
    if (api_ready()) api_post("/api/songs/save", NULL, saved_cb, NULL);
    else {
        ui_key(KEY_SAVETITLE, 0);
        ui_toast("Remembered (MUSIC \xE2\x86\x92 Remembered)");
    }
}

static void track_set_cb(int st, char *body, size_t len, void *ctx)
{
    if (st == 200) ui_toast("Audio: %s", s_tracks[(int)(intptr_t)ctx].label);
    else ui_toast_err("Audio track not changed");
}

static void track_pick(int i)
{
    char path[64];
    snprintf(path, sizeof(path), "/api/media/audio-track?index=%d", s_tracks[i].index);
    s_track_sel = s_tracks[i].index;
    api_post(path, NULL, track_set_cb, (void *)(intptr_t)i);
}

static void track_cb(lv_event_t *e)
{
    const char *labels[12];
    int on = -1;
    for (int i = 0; i < s_ntracks; i++) {
        labels[i] = s_tracks[i].label;
        if (s_tracks[i].index == s_track_sel) on = i;
    }
    ui_pick("Audio track", labels, NULL, s_ntracks, on, track_pick);
}

static void video_cb(lv_event_t *e)
{
    bool on = !ui_queue()->video;
    api_post(on ? "/api/music/queue/video?on=true" : "/api/music/queue/video?on=false", NULL, NULL, NULL);
    ui_on(s_video, on);
    ui_toast(on ? "Songs play as video on the wall" : "Songs play as sound only");
    ui_queue_refresh();
}

static void sleep_cb(lv_event_t *e) { ui_key(KEY_SLEEP, 0); }

static void tracks_cb(int st, char *body, size_t len, void *ctx)
{
    s_ntracks = 0;
    cJSON *o = api_json(body), *t;
    s_track_sel = (int)jnum(o, "selected", 0);
    cJSON_ArrayForEach(t, jget(o, "tracks")) {
        if (s_ntracks == 12) break;
        track_t *tr = &s_tracks[s_ntracks++];
        tr->index = (int)jnum(t, "index", s_ntracks - 1);
        const char *l = jstr(t, "label");
        if (l[0]) strlcpy(tr->label, l, sizeof(tr->label));
        else snprintf(tr->label, sizeof(tr->label), "%s %s", jstr(t, "language"), jstr(t, "codec"));
    }
    cJSON_Delete(o);
    lv_obj_set_hidden(s_track, s_ntracks < 2);
    for (int i = 0; i < s_ntracks; i++)
        if (s_tracks[i].index == s_track_sel) {
            char b[100];
            snprintf(b, sizeof(b), "Audio: %s", s_tracks[i].label);
            ui_text(s_track, b);
        }
}

// ---- build --------------------------------------------------------------------------------------

static lv_obj_t *transport(lv_obj_t *p, const char *sym, int size, int key)
{
    return ui_icon_btn(p, sym, size, key_cb, (void *)(intptr_t)key);
}

static void build(lv_obj_t *root)
{
    // cover with the small PixTone cover under verpixeld's big picture
    s_cover = ui_pic(root, COVER, COVER, NULL);
    lv_obj_set_pos(s_cover, PAD + 4, 20);
    lv_obj_set_style_radius(s_cover, 24, 0);
    lv_obj_set_style_shadow_width(s_cover, 40, 0);
    lv_obj_set_style_shadow_color(s_cover, lv_color_hex(C_ACCENT2), 0);
    lv_obj_set_style_shadow_opa(s_cover, LV_OPA_30, 0);
    lv_obj_t *ph = lv_label_create(s_cover);
    lv_obj_set_style_text_font(ph, &lv_font_montserrat_48, 0);
    lv_obj_set_style_text_color(ph, lv_color_hex(C_LINE), 0);
    lv_label_set_text(ph, LV_SYMBOL_AUDIO);
    lv_obj_center(ph);
    lv_obj_move_background(ph);
    s_small = lv_image_create(s_cover);
    lv_obj_set_size(s_small, COVER, COVER);
    lv_image_set_inner_align(s_small, LV_IMAGE_ALIGN_STRETCH);
    lv_obj_center(s_small);
    lv_obj_move_to_index(s_small, 1);
    lv_obj_set_clickable(s_cover, true);
    lv_obj_add_event_cb(s_cover, cover_cb, LV_EVENT_CLICKED, NULL);

    // spectrum: bars with falling caps, drawn by one object
    s_spec = ui_spectrum(root, COVER, SPEC_H, 4, 3, 4, 10, LV_OPA_COVER, true);
    lv_obj_set_pos(s_spec, PAD + 4, SPEC_Y);

    // right column
    lv_obj_t *col = ui_box(root);
    lv_obj_set_size(col, COL2_W, PAGE_H_FULL - 20);
    lv_obj_set_pos(col, COL2_X, 20);

    lv_obj_t *row = ui_flex(col, LV_FLEX_FLOW_ROW, 12);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_badge = ui_label(row, F_SMALL, C_TEXT, "");
    lv_obj_set_style_bg_opa(s_badge, LV_OPA_COVER, 0);
    ui_gradient(s_badge);
    lv_obj_set_style_radius(s_badge, 8, 0);
    lv_obj_set_style_pad_hor(s_badge, 12, 0);
    lv_obj_set_style_pad_ver(s_badge, 4, 0);
    s_state = ui_label(row, F_SMALL, C_MUTED, "");

    // one line that runs through slowly when the title is longer (LVGL only animates it then), in the
    // middle of the space two lines used to take
    s_title = ui_label(col, F_H1, C_TEXT, "");
    ui_marquee(s_title, COL2_W);
    lv_obj_set_pos(s_title, 0, 44 + (104 - lv_font_get_line_height(F_H1)) / 2);
    s_sub = ui_label(col, F_BODY, C_MUTED, "");
    ui_marquee(s_sub, COL2_W);
    lv_obj_set_pos(s_sub, 0, 156);

    // the knob reaches 13 px past the track's ends: keep that inside the column, which clips
    s_seek = ui_slider(col, COL2_W - 28, 0, 1000, seek_cb, NULL);
    lv_obj_set_pos(s_seek, 14, 214);
    s_pos = ui_label(col, F_SMALL, C_MUTED, "0:00");
    lv_obj_set_pos(s_pos, 0, 236);
    s_dur = ui_label(col, F_SMALL, C_MUTED, "");
    lv_obj_align(s_dur, LV_ALIGN_TOP_RIGHT, 0, 236);

    lv_obj_t *tr = ui_flex(col, LV_FLEX_FLOW_ROW, 18);
    lv_obj_set_flex_align(tr, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_width(tr, COL2_W);
    lv_obj_set_pos(tr, 0, 282);
    s_shuffle = transport(tr, LV_SYMBOL_SHUFFLE, 64, KEY_SHUFFLE);
    s_prev = transport(tr, LV_SYMBOL_PREV, 84, KEY_PREV);
    s_play = transport(tr, LV_SYMBOL_PLAY, 116, KEY_PLAYPAUSE);
    ui_gradient(s_play);
    lv_obj_set_style_shadow_width(s_play, 30, 0);
    lv_obj_set_style_shadow_color(s_play, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_shadow_opa(s_play, LV_OPA_40, 0);
    s_next = transport(tr, LV_SYMBOL_NEXT, 84, KEY_NEXT);
    s_repeat = transport(tr, LV_SYMBOL_LOOP, 64, KEY_REPEAT);
    s_stop = transport(tr, LV_SYMBOL_STOP, 64, KEY_STOP);

    lv_obj_t *vr = ui_box(col);
    lv_obj_set_size(vr, COL2_W, 60);
    lv_obj_set_pos(vr, 0, 420);
    s_mute = ui_icon_btn(vr, LV_SYMBOL_VOLUME_MAX, 56, mute_cb, NULL);
    lv_obj_align(s_mute, LV_ALIGN_LEFT_MID, 0, 0);
    s_vol = ui_slider(vr, COL2_W - 150, 0, 100, vol_cb, NULL);
    lv_obj_align(s_vol, LV_ALIGN_LEFT_MID, 84, 0);
    s_vol_lbl = ui_label(vr, F_BODYB, C_TEXT, "");
    lv_obj_align(s_vol_lbl, LV_ALIGN_RIGHT_MID, 0, 0);

    // a film's audio track can make the row wider than the column: it scrolls sideways then
    lv_obj_t *chips = ui_scroll(col, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_size(chips, COL2_W, LV_SIZE_CONTENT);
    lv_obj_set_scrollbar_mode(chips, LV_SCROLLBAR_MODE_OFF);
    lv_obj_set_pos(chips, 0, 494);
    s_save = ui_chip(chips, LV_SYMBOL_PLUS " Remember", save_cb, NULL);
    s_track = ui_chip(chips, "Audio", track_cb, NULL);
    lv_obj_t *tl = lv_obj_get_child_by_name(s_track, "txt");
    lv_obj_set_style_max_width(tl, 260, 0);
    ui_dots(tl);
    s_video = ui_chip(chips, LV_SYMBOL_VIDEO " Video on wall", video_cb, NULL);
    s_sleep = ui_chip(chips, "Sleep off", sleep_cb, NULL);
    lv_obj_set_hidden(s_track, true);

    s_next_box = ui_card(col);
    lv_obj_set_size(s_next_box, COL2_W, PAGE_H_FULL - 20 - 556 - 16);
    lv_obj_set_pos(s_next_box, 0, 556);
    lv_obj_set_style_pad_all(s_next_box, 14, 0);
    s_next_head = ui_label(s_next_box, F_SMALL, C_ACCENT, "UP NEXT");
    s_next_list = ui_label(s_next_box, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_next_list, COL2_W - 30);
    lv_label_set_long_mode(s_next_list, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_height(s_next_list, 64);
    lv_obj_set_pos(s_next_list, 0, 28);
}

// ---- updates ------------------------------------------------------------------------------------

static void set_text(lv_obj_t *l, const char *t)
{
    if (strcmp(lv_label_get_text(l), t)) lv_label_set_text(l, t);
}

static void update_queue(void)
{
    const ui_queue_t *q = ui_queue();
    if (q->gen == s_queue_gen) return;
    s_queue_gen = q->gen;
    ui_on(s_video, q->valid && q->video);
    lv_obj_set_hidden(s_video, !q->valid);
    if (!q->valid || !q->n) {
        set_text(s_next_head, "UP NEXT");
        set_text(s_next_list, q->valid ? "The queue is empty. Add songs on MUSIC." : "The queue needs verpixeld.");
        lv_obj_set_style_text_color(s_next_list, lv_color_hex(C_MUTED), 0);
        return;
    }
    char buf[400];
    size_t o = 0;
    for (int i = 0; i < q->n && i < 3 && o < sizeof(buf) - 10; i++)
        o += snprintf(buf + o, sizeof(buf) - o, "%s%s%s%s", i ? "\n" : "", q->items[i].title,
                      q->items[i].artist[0] ? "  \xC2\xB7  " : "", q->items[i].artist);
    set_text(s_next_head, q->waiting ? "QUEUED  \xC2\xB7  next starts it" : "UP NEXT");
    set_text(s_next_list, buf);
    lv_obj_set_style_text_color(s_next_list, lv_color_hex(C_TEXT), 0);
}

static void update(void)
{
    ui_now_t n;
    ui_now(&n);
    set_text(s_title, n.playing ? n.title : "Nothing playing");
    set_text(s_sub, n.playing ? n.sub : (host_online() ? "Pick something on FAVS, RADIO, MUSIC or LIBRARY."
                                                        : "Waiting for verpixeld \xE2\x80\x94 RADIO plays on this panel meanwhile."));
    host_lock();
    int flags = g_host.flags, sleep = g_host.sleep_min;
    host_unlock();
    const char *badge = !n.playing ? "IDLE" : n.local ? "PANEL RADIO" : n.radio ? "RADIO"
                        : (flags & HF_AUDIO_ONLY) ? "MUSIC" : "WALL";
    set_text(s_badge, badge);
    set_text(s_state, n.paused ? "Paused" : n.local && lradio_state() == LR_CONNECTING ? "Connecting" : "");

    bool seek = n.can_seek && n.dur_ms > 0;
    lv_obj_set_disabled(s_seek, !seek);
    if (!lv_obj_has_state(s_seek, LV_STATE_PRESSED))
        lv_slider_set_value(s_seek, n.dur_ms ? (int)((uint64_t)n.pos_ms * 1000 / n.dur_ms) : 0, LV_ANIM_OFF);
    char t[24];
    ui_fmt_time(t, sizeof(t), n.playing ? n.pos_ms : 0);
    set_text(s_pos, t);
    if (n.dur_ms) ui_fmt_time(t, sizeof(t), n.dur_ms);
    else strcpy(t, n.playing ? "LIVE" : "");
    set_text(s_dur, t);

    lv_label_set_text(lv_obj_get_child(s_play, 0), n.playing && !n.paused ? (n.local ? LV_SYMBOL_STOP : LV_SYMBOL_PAUSE)
                                                                           : LV_SYMBOL_PLAY);
    const ui_queue_t *q = ui_queue();
    lv_obj_set_disabled(s_prev, !n.has_prev);
    lv_obj_set_disabled(s_next, !n.has_next && !(q->valid && q->n));
    lv_obj_set_disabled(s_shuffle, n.local);
    lv_obj_set_disabled(s_repeat, n.local);
    ui_on(s_shuffle, !n.local && (flags & HF_SHUFFLE));
    ui_on(s_repeat, !n.local && (flags & HF_REPEAT));
    char sl[24];
    if (sleep > 0) snprintf(sl, sizeof(sl), "Sleep %d min", sleep);
    else strcpy(sl, "Sleep off");
    ui_text(s_sleep, sl);
    ui_on(s_sleep, sleep > 0);
    lv_obj_set_hidden(s_sleep, n.local);
    lv_obj_set_hidden(s_save, n.local);

    ui_vol_t v;
    ui_volume(&v);
    if (!lv_obj_has_state(s_vol, LV_STATE_PRESSED)) {
        lv_slider_set_value(s_vol, v.vol, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_vol_lbl, "%d", v.vol);
    }
    lv_label_set_text(lv_obj_get_child(s_mute, 0), v.muted ? LV_SYMBOL_MUTE : LV_SYMBOL_VOLUME_MAX);

    // the small cover from PixTone (80x80) under the big one
    host_lock();
    uint32_t cg = g_host.cover_gen;
    bool has = g_host.has_cover;
    host_unlock();
    if (cg != s_cover_gen) {
        s_cover_gen = cg;
        if (has && n.playing && !n.local) {
            memset(&s_small_dsc, 0, sizeof(s_small_dsc));
            s_small_dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
            s_small_dsc.header.cf = LV_COLOR_FORMAT_RGB565;
            s_small_dsc.header.w = HOST_COVER;
            s_small_dsc.header.h = HOST_COVER;
            s_small_dsc.header.stride = HOST_COVER * 2;
            s_small_dsc.data = (const uint8_t *)g_host.cover;
            s_small_dsc.data_size = HOST_COVER * HOST_COVER * 2;
            lv_image_set_src(s_small, NULL);
            lv_image_set_src(s_small, &s_small_dsc);
        } else {
            lv_image_set_src(s_small, NULL);
        }
    }
    if (!n.playing || n.local) lv_obj_set_hidden(s_small, true);
    else lv_obj_set_hidden(s_small, false);

    // verpixeld's picture of what plays; for the panel radio the station's logo through verpixeld
    char key[160];
    snprintf(key, sizeof(key), "%d|%d|%s|%s", n.playing, n.local, n.local ? "" : n.title, n.station);
    if (strcmp(key, s_pic_key)) {
        strlcpy(s_pic_key, key, sizeof(s_pic_key));
        lv_obj_t *img = ui_pic_img(s_cover);
        if (!n.playing) img_set(img, NULL, 0, 0, 0);
        else if (n.local) {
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
    // a film's audio tracks, once per title
    char tkey[160];
    snprintf(tkey, sizeof(tkey), "%d|%s", n.playing && !n.local && !n.radio, n.title);
    if (strcmp(tkey, s_track_key)) {
        strlcpy(s_track_key, tkey, sizeof(s_track_key));
        s_ntracks = 0;
        lv_obj_set_hidden(s_track, true);
        if (n.playing && !n.local && !n.radio && api_ready()) api_get("/api/media/audio-tracks-current", tracks_cb, NULL);
    }
    update_queue();
}

static void spec_cb(lv_timer_t *t)
{
    if (!ui_visible(P_PLAY)) return;
    uint8_t lv[SPEC_BANDS];
    spectrum_get(lv);
    ui_spectrum_set(s_spec, lv);
}

static void show(void)
{
    update();
    if (!s_spec_timer) s_spec_timer = lv_timer_create(spec_cb, 40, NULL);
    lv_timer_resume(s_spec_timer);
}

static void hide(void)
{
    if (s_spec_timer) lv_timer_pause(s_spec_timer);
}

static void tick(void) { update(); }
static void host_changed(void) { if (ui_page() == P_PLAY) update(); }

static void wall_changed(void)
{
    s_pic_key[0] = s_track_key[0] = 0;   // ask again, also for the same title
    s_ntracks = 0;
}

const page_def_t PAGE_PLAY = {
    .name = "Play", .sym = LV_SYMBOL_PLAY, .full = true,
    .build = build, .show = show, .hide = hide, .tick = tick, .host = host_changed, .wall = wall_changed,
};
