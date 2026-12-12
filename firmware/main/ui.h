#pragma once
// The panel's touch UI (1280x800): a navigation rail on the left, a status strip on top, the mini player at the
// bottom, the pages in between, the screensaver over everything. Pages live in ui_*.c and register through
// page_def_t. All functions here: LVGL lock held (UI events, timers, api callbacks).
#include <stdbool.h>
#include <stddef.h>
#include "lvgl.h"
#include "wifi.h"
#include "ui_theme.h"
#include "icons.h"

void ui_init(void);                            // after display_init/touch_init
void ui_wifi_state_changed(wifi_state_t st);   // callback for wifi_init (any task)

typedef struct {
    const char *name;
    const char *sym;          // LVGL symbol for the rail, or NULL to use ic
    icon_id_t ic;
    bool full;                // no mini player (the page has its own controls)
    void (*build)(lv_obj_t *root);
    void (*show)(void);       // became visible
    void (*hide)(void);       // another page came
    void (*tick)(void);       // 4 times a second while visible
    void (*host)(void);       // verpixeld's panel data changed (any page)
    void (*wall)(void);       // the panel controls another wall now: drop what belongs to the former one. show()
                              // follows for the visible page; pages that load in show() need nothing here
} page_def_t;

enum { P_PLAY, P_HOME, P_FAVS, P_RADIO, P_MUSIC, P_LIBRARY, P_WALL, P_STUDIO, P_CAMS, P_MORE, P_COUNT };
extern const page_def_t PAGE_PLAY, PAGE_HOME, PAGE_FAVS, PAGE_RADIO, PAGE_MUSIC, PAGE_LIBRARY, PAGE_WALL, PAGE_STUDIO,
    PAGE_CAMS, PAGE_MORE;

void ui_goto(int page);
int ui_page(void);
bool ui_visible(int page);

// Messages and dialogs
void ui_toast(const char *fmt, ...);
void ui_toast_err(const char *fmt, ...);
typedef void (*ui_text_cb_t)(const char *text);
// One-line entry with the keyboard (umlauts). typed: on every change (may be NULL).
void ui_entry(const char *title, const char *value, const char *action, ui_text_cb_t done, ui_text_cb_t typed);
void ui_entry_hints(const char *const *items, int n, void (*pick)(int i));   // chips under the field
void ui_entry_close(void);
// A list to choose from; on: the marked row (-1 none).
void ui_pick(const char *title, const char *const *labels, const char *const *metas, int n, int on, void (*pick)(int i));

// Panel keys to verpixeld; a toast when verpixeld is not known yet.
void ui_key(int key, int arg);
void ui_key_gen(int key, int arg, int gen);
// Play/pause, stop, next from the mini player and PLAY: the panel's own radio while it plays, the music queue's
// skip when there is one, else verpixeld.
void ui_transport(int key);
// The user starts something on verpixeld (station, song, favorite, file): the panel's own radio makes way now,
// not only when verpixeld's state changes (which it does not when something else already plays).
void ui_host_takes_over(void);

// The volume that is heard: verpixeld's (every panel with sound follows it) when its API is known, else this
// panel's own. local: local radio plays (its volume is the panel's).
typedef struct { int vol; bool muted; bool remote; } ui_vol_t;
void ui_volume(ui_vol_t *v);
void ui_volume_set(int v);
void ui_mute_toggle(void);

// Shared music queue (verpixeld /api/music/queue), polled while the API is known.
#define UI_QUEUE_MAX 30
typedef struct {
    bool valid, waiting, video;
    char cur_title[100], cur_artist[64];
    int n;
    struct { char title[100], artist[64]; } items[UI_QUEUE_MAX];
    uint32_t gen;
} ui_queue_t;
const ui_queue_t *ui_queue(void);
void ui_queue_refresh(void);                       // poll now (after a change)

// Weather (verpixeld /api/weather for the place in settings)
typedef struct {
    bool valid;
    float temp;
    int code;
    bool day;
    float wind;
    struct { char date[12]; float max, min; int code, rain; } days[3];
    char place[48];
} ui_weather_t;
const ui_weather_t *ui_weather(void);
void ui_weather_refresh(void);

// What plays, for every view: verpixeld's title or the local radio.
typedef struct {
    bool playing;          // verpixeld playing or paused, or local radio
    bool paused;
    bool local;            // the panel's own radio
    bool radio;
    char title[100];       // song
    char sub[120];         // artist · station
    char artist[64], station[64];
    uint32_t pos_ms, dur_ms;
    bool can_seek, has_prev, has_next;
} ui_now_t;
void ui_now(ui_now_t *n);
// Splits verpixeld's panel title "Artist - Title · Station".
void ui_split_title(const char *text, char *title, size_t tcap, char *artist, size_t acap, char *station, size_t scap);
void ui_fmt_time(char *out, size_t cap, uint32_t ms);

// Screensaver
void ui_saver(bool on);
void ui_screen_off(void);            // backlight off until the next touch (which does nothing else)
bool ui_screen_dark(void);
bool ui_saver_on(void);
void ui_saver_hold(bool hold);       // a live view (camera) keeps the screensaver away
void ui_backlight_apply(void);

// screen saver module (ui_saver.c)
void saver_build(void);
void saver_show(bool on);
void saver_tick(void);

void ui_more_wifi_changed(void);

// Which wall this panel controls (ui_walls.c)
void ui_walls_build(lv_obj_t *bar);  // the chip in the top bar, and the window to choose
void ui_walls_tick(void);            // once a second
void ui_walls_changed(void);         // another wall's address came: closes the window, asks again
void ui_walls_close(void);

// Doorbell and smoke alarm over everything (ui_alert.c), from verpixeld's VALR.
void ui_alert_build(void);
void ui_alert_tick(void);            // 8 times a second
bool ui_alert_active(void);          // full brightness, no screensaver     // ui_more.c: Wi-Fi state or scan results changed
