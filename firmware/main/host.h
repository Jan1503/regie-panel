#pragma once
// What verpixeld told the panel over PixTone (port of HostData.cs): play state, settings, lists, title,
// clock, cover, API address and the JPEG wall picture. Fed by proto.c, read by the UI. Thread-safe: read
// through host_lock()/host_unlock() or the copy helpers.
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define HOST_LIST_MAX   64
#define HOST_NAME_BYTES 96
#define HOST_COVER      80

enum { PS_STOPPED = 0, PS_PLAYING = 1, PS_PAUSED = 2 };
enum { PF_CAN_SEEK = 1, PF_HAS_PREV = 2, PF_HAS_NEXT = 4 };                   // VPLY flags
enum { HF_SHUFFLE = 1, HF_REPEAT = 2, HF_WALL_ON = 4, HF_RADIO = 8, HF_AUDIO_ONLY = 16, HF_VISUALIZER = 32,
       HF_ALARM = 64 };                                                       // VSET flags
enum { ALERT_NONE = 0, ALERT_RING = 1, ALERT_SMOKE = 2 };
enum { ALERT_F_CAMERA = 1, ALERT_F_OPEN = 2, ALERT_F_QUIET = 0x80 };   // quiet: no sound, for tests; bits 2-3 cameras
enum { LIST_FAVS = 1, LIST_RADIO = 2, LIST_LAYOUTS = 3 };

enum {   // VKEY keys (PixToneProtocol.PanelKey)
    KEY_PLAYPAUSE = 1, KEY_STOP, KEY_PREV, KEY_NEXT, KEY_SEEK, KEY_SHUFFLE, KEY_REPEAT, KEY_SLEEP, KEY_SYNC,
    KEY_BRIGHTNESS, KEY_WALLPOWER, KEY_SELECT, KEY_VISUALIZER, KEY_ALARM, KEY_ALARMTIME, KEY_SAVETITLE
};

typedef struct {
    uint8_t gen;
    int total, active, def;
    char (*names)[HOST_NAME_BYTES];     // short names (VLST), PSRAM
    char (*longs)[HOST_NAME_BYTES];     // long names (VLSX)
    uint64_t short_got, long_got;       // bit per entry
} host_list_t;

typedef struct {
    uint32_t version;          // bumped on every change the UI shows
    // VPLY
    int state, play_flags;
    uint32_t pos_ms, dur_ms;
    int64_t play_at_us;
    int64_t ctl_at_us;         // last VPLY (verpixeld online)
    // VSET
    int flags, wall_bright, sleep_min, sync_ms, alarm_minute, alarm_days, panel_bright;
    // VTIT, VAPI, VCLK, VFIT
    char title[100];
    char api[204];
    int clk_h, clk_m, clk_s;
    int64_t clk_at_us;
    bool fill;
    host_list_t lists[3];
    // VCOV: 80x80 RGB565 (little endian after host.c swapped it)
    uint16_t *cover;
    bool has_cover;
    uint32_t cover_gen;
    // VALR: the doorbell or a smoke alarm (kind), resent about once a second while it lasts
    uint32_t alert_id;
    int alert_kind, alert_flags;   // kind ALERT_*, flags ALERT_F_*
    char alert_text[100];
    int64_t alert_at_us;           // last VALR (none for a while: verpixeld is gone, the alert with it)
    // VJPG
    uint32_t pictures;
    int64_t picture_at_us;
} host_t;

extern host_t g_host;

void host_init(void);
void host_lock(void);
void host_unlock(void);

// One control datagram from port 7779 (not PTON). Returns false for anything else.
bool host_apply(const uint8_t *d, size_t len);
// One VJPG datagram from port 7780.
void host_jpeg_chunk(const uint8_t *d, size_t len);

// The newest complete wall JPEG: copies it to buf (if it fits) and returns its size, or 0. *serial lets the
// caller skip a picture it already has.
size_t host_jpeg_take(uint8_t *buf, size_t cap, int *w, int *h, uint32_t *serial);
uint32_t host_jpeg_serial(void);
size_t host_jpeg_bytes(void);

uint32_t host_position_ms(void);     // counting on from the last VPLY while playing
bool host_online(void);              // VPLY within 5 s
bool host_time(int *h, int *m, int *s);  // verpixeld's local time, counting on from the last VCLK

// Copy of one list's names (long ones when complete, else short); returns the count. names: n x 96 bytes.
int host_list_copy(int id, char (*names)[HOST_NAME_BYTES], int max, int *active, int *def, uint8_t *gen);

// Volume requests from VVOL (applied in RAM only)
typedef void (*host_volume_cb_t)(int vol, bool mute);
void host_on_volume(host_volume_cb_t cb);
