#include <string.h>
#include "host.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#define M_PLAY  0x594C5056u  // VPLY
#define M_SET   0x54455356u  // VSET
#define M_LIST  0x54534C56u  // VLST
#define M_LISTX 0x58534C56u  // VLSX
#define M_TIT   0x54495456u  // VTIT
#define M_CLK   0x4B4C4356u  // VCLK
#define M_FIT   0x54494656u  // VFIT
#define M_API   0x49504156u  // VAPI
#define M_VOL   0x4C4F5656u  // VVOL
#define M_COV   0x564F4356u  // VCOV
#define M_JPG   0x47504A56u  // VJPG
#define M_ALR   0x524C4156u  // VALR

#define JPG_CHUNK  1400
#define JPG_HEADER 16
#define JPG_MAX    (1024 * 1024)

host_t g_host;
static SemaphoreHandle_t s_mx;
static host_volume_cb_t s_vol_cb;

// cover assembly
static uint8_t *s_cov_build;
static uint64_t s_cov_got;
static int s_cov_count;

// JPEG assembly: build buffer and the last complete picture
static SemaphoreHandle_t s_jmx;
static uint8_t *s_jbuild, *s_jdone;
static int s_jframe = -1, s_jtotal, s_jcount;
static uint8_t s_jgot[32];   // 256 bits
static int s_jgot_n;
static size_t s_jdone_len;
static int s_jw, s_jh;
static uint32_t s_jserial;

static inline uint16_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }
static inline uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }

void host_init(void)
{
    s_mx = xSemaphoreCreateRecursiveMutex();
    s_jmx = xSemaphoreCreateMutex();
    for (int i = 0; i < 3; i++) {
        g_host.lists[i].names = heap_caps_calloc(HOST_LIST_MAX, HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
        g_host.lists[i].longs = heap_caps_calloc(HOST_LIST_MAX, HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
        g_host.lists[i].active = g_host.lists[i].def = -1;
    }
    g_host.cover = heap_caps_calloc(HOST_COVER * HOST_COVER, 2, MALLOC_CAP_SPIRAM);
    s_cov_build = heap_caps_calloc(HOST_COVER * HOST_COVER, 2, MALLOC_CAP_SPIRAM);
    s_jbuild = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    s_jdone = heap_caps_malloc(JPG_MAX, MALLOC_CAP_SPIRAM);
    g_host.alarm_minute = -1;
    g_host.panel_bright = -1;
}

void host_lock(void) { xSemaphoreTakeRecursive(s_mx, portMAX_DELAY); }
void host_unlock(void) { xSemaphoreGiveRecursive(s_mx); }
void host_on_volume(host_volume_cb_t cb) { s_vol_cb = cb; }

static uint32_t expected_pos_locked(int64_t now)
{
    if (g_host.state != PS_PLAYING || !g_host.play_at_us) return g_host.pos_ms;
    uint64_t pos = g_host.pos_ms + (now - g_host.play_at_us) / 1000;
    if (g_host.dur_ms && pos > g_host.dur_ms) pos = g_host.dur_ms;
    return (uint32_t)pos;
}

uint32_t host_position_ms(void)
{
    host_lock();
    uint32_t p = expected_pos_locked(esp_timer_get_time());
    host_unlock();
    return p;
}

bool host_online(void) { return g_host.ctl_at_us && esp_timer_get_time() - g_host.ctl_at_us < 5000000; }

bool host_time(int *h, int *m, int *s)
{
    host_lock();
    bool ok = g_host.clk_at_us != 0;
    if (ok) {
        int64_t secs = g_host.clk_h * 3600 + g_host.clk_m * 60 + g_host.clk_s +
                       (esp_timer_get_time() - g_host.clk_at_us) / 1000000;
        secs %= 86400;
        *h = secs / 3600;
        *m = secs / 60 % 60;
        *s = secs % 60;
    }
    host_unlock();
    return ok;
}

static void text(char *dst, size_t cap, const uint8_t *src, size_t len)
{
    size_t n = len < cap - 1 ? len : cap - 1;
    memcpy(dst, src, n);
    dst[n] = 0;
    while (n && (dst[n - 1] == 0 || dst[n - 1] == ' ')) dst[--n] = 0;
}

static void apply_list(const uint8_t *d, size_t len, bool is_long)
{
    int id = d[4];
    if (id < 1 || id > 3) return;
    int gen = d[5], total = d[6], first = d[7], count = d[8];
    int active = d[9] == 0xFF ? -1 : d[9];
    int def = id == 3 && d[10] < total ? d[10] : -1;
    if (total > HOST_LIST_MAX || first + count > total) return;
    const int nb = is_long ? 96 : 28;
    host_list_t *l = &g_host.lists[id - 1];
    bool changed = false;
    if (l->gen != gen || l->total != total) {
        l->gen = gen;
        l->total = total;
        l->short_got = l->long_got = 0;
        changed = true;
    }
    char (*names)[HOST_NAME_BYTES] = is_long ? l->longs : l->names;
    uint64_t *got = is_long ? &l->long_got : &l->short_got;
    for (int i = 0; i < count; i++) {
        size_t at = 12 + (size_t)i * nb;
        if (at + nb > len) break;
        char tmp[HOST_NAME_BYTES];
        size_t n = 0;
        while (n < (size_t)nb && d[at + n]) n++;
        if (n > sizeof(tmp) - 1) n = sizeof(tmp) - 1;
        memcpy(tmp, d + at, n);
        tmp[n] = 0;
        int k = first + i;
        if (!(*got >> k & 1) || strcmp(names[k], tmp)) {
            strcpy(names[k], tmp);
            changed = true;
        }
        *got |= 1ULL << k;
    }
    if (l->active != active || l->def != def) {
        l->active = active;
        l->def = def;
        changed = true;
    }
    if (changed) g_host.version++;
}

static void apply_cover(const uint8_t *d, size_t len)
{
    int index = d[4], count = d[5];
    if (count == 0) {
        s_cov_got = 0;
        s_cov_count = 0;
        if (g_host.has_cover) {
            g_host.has_cover = false;
            g_host.cover_gen++;
            g_host.version++;
        }
        return;
    }
    if (count > 64) return;
    if (count != s_cov_count || (index == 0 && __builtin_popcountll(s_cov_got) == count)) {
        s_cov_got = 0;
        s_cov_count = count;
    }
    const size_t total = HOST_COVER * HOST_COVER * 2;
    size_t off = (size_t)index * 960;
    if (off >= total) return;
    size_t n = len - 8;
    if (n > total - off) n = total - off;
    memcpy(s_cov_build + off, d + 8, n);
    s_cov_got |= 1ULL << index;
    if (__builtin_popcountll(s_cov_got) != count) return;
    // The host packs RGB565 big-endian; store it the way LVGL wants it.
    uint16_t px[HOST_COVER];
    bool same = g_host.has_cover;
    for (int y = 0; y < HOST_COVER; y++) {
        for (int x = 0; x < HOST_COVER; x++) {
            const uint8_t *p = s_cov_build + (y * HOST_COVER + x) * 2;
            px[x] = p[0] << 8 | p[1];
        }
        uint16_t *row = g_host.cover + y * HOST_COVER;
        if (same && memcmp(row, px, sizeof(px))) same = false;
        memcpy(row, px, sizeof(px));
    }
    if (!same) {
        g_host.has_cover = true;
        g_host.cover_gen++;
        g_host.version++;
    }
}

bool host_apply(const uint8_t *d, size_t len)
{
    if (len < 5) return false;
    const uint32_t magic = u32(d);
    const int64_t now = esp_timer_get_time();
    bool ok = true;
    host_lock();
    switch (magic) {
    case M_ALR:
        if (len < 10) break;
        {
            uint32_t id = u32(d + 4);
            int kind = d[8] <= 2 ? d[8] : 0, flags = d[9];
            char text[sizeof(g_host.alert_text)];
            size_t n = len - 10 < sizeof(text) - 1 ? len - 10 : sizeof(text) - 1;
            memcpy(text, d + 10, n);
            text[n] = 0;
            if (id != g_host.alert_id || kind != g_host.alert_kind || flags != g_host.alert_flags ||
                strcmp(text, g_host.alert_text)) {
                g_host.alert_id = id;
                g_host.alert_kind = kind;
                g_host.alert_flags = flags;
                strlcpy(g_host.alert_text, text, sizeof(g_host.alert_text));
                g_host.version++;
            }
            g_host.alert_at_us = now;
        }
        break;
    case M_PLAY:
        if (len < 16) break;
        {
            int state = d[4], flags = d[5];
            uint32_t pos = u32(d + 8), dur = u32(d + 12);
            int64_t diff = (int64_t)pos - expected_pos_locked(now);
            bool changed = state != g_host.state || flags != g_host.play_flags || dur != g_host.dur_ms ||
                           diff > 1500 || diff < -1500;
            g_host.state = state;
            g_host.play_flags = flags;
            g_host.pos_ms = pos;
            g_host.dur_ms = dur;
            g_host.play_at_us = now;
            g_host.ctl_at_us = now;
            if (changed) g_host.version++;
        }
        break;
    case M_SET:
        if (len < 10) break;
        {
            int flags = d[4], bright = d[5], sleep = u16(d + 6), sync = (int16_t)u16(d + 8);
            int alarm = len >= 12 ? u16(d + 10) : 0xFFFF;
            int days = len >= 13 ? d[12] & 0x7F : 0;
            int panel = len >= 14 && d[13] != 0xFF ? (d[13] < 1 ? 1 : d[13] > 100 ? 100 : d[13]) : -1;
            int am = alarm < 1440 ? alarm : -1;
            if (flags != g_host.flags || bright != g_host.wall_bright || sleep != g_host.sleep_min ||
                sync != g_host.sync_ms || am != g_host.alarm_minute || days != g_host.alarm_days ||
                panel != g_host.panel_bright)
                g_host.version++;
            g_host.flags = flags;
            g_host.wall_bright = bright;
            g_host.sleep_min = sleep;
            g_host.sync_ms = sync;
            g_host.alarm_minute = am;
            g_host.alarm_days = days;
            g_host.panel_bright = panel;
        }
        break;
    case M_LIST:
        if (len >= 12) apply_list(d, len, false);
        break;
    case M_LISTX:
        if (len >= 12) apply_list(d, len, true);
        break;
    case M_TIT: {
        char t[sizeof(g_host.title)];
        text(t, sizeof(t), d + 4, len - 4);
        if (strcmp(t, g_host.title)) {
            strcpy(g_host.title, t);
            g_host.version++;
        }
        break;
    }
    case M_CLK:
        if (len < 7) break;
        g_host.clk_h = d[4];
        g_host.clk_m = d[5];
        g_host.clk_s = d[6];
        g_host.clk_at_us = now;
        break;
    case M_FIT:
        if ((d[4] != 0) != g_host.fill) {
            g_host.fill = d[4] != 0;
            g_host.version++;
        }
        break;
    case M_API: {
        char u[sizeof(g_host.api)];
        text(u, sizeof(u), d + 4, len - 4);
        if ((!strncmp(u, "http://", 7) || !strncmp(u, "https://", 8)) && strcmp(u, g_host.api)) {
            strcpy(g_host.api, u);
            g_host.version++;
        }
        break;
    }
    case M_VOL:
        if (len >= 6 && s_vol_cb) s_vol_cb(d[4] > 100 ? 100 : d[4], d[5] != 0);
        break;
    case M_COV:
        if (len >= 8) apply_cover(d, len);
        break;
    default:
        ok = false;
    }
    host_unlock();
    return ok;
}

void host_jpeg_chunk(const uint8_t *d, size_t len)
{
    if (len <= JPG_HEADER || u32(d) != M_JPG) return;
    int frame = d[4], index = d[5], count = d[6];
    int w = u16(d + 8), h = u16(d + 10);
    int total = (int)u32(d + 12);
    if (count == 0 || total <= 0 || total > JPG_MAX || w < 1 || w > 4096 || h < 1 || h > 4096) return;
    if (frame != s_jframe || total != s_jtotal) {
        s_jframe = frame;
        s_jtotal = total;
        s_jcount = count;
        memset(s_jgot, 0, sizeof(s_jgot));
        s_jgot_n = 0;
    }
    int off = index * JPG_CHUNK;
    if (off >= total) return;
    int n = (int)len - JPG_HEADER;
    if (n > total - off) n = total - off;
    memcpy(s_jbuild + off, d + JPG_HEADER, n);
    if (!(s_jgot[index >> 3] & 1 << (index & 7))) {
        s_jgot[index >> 3] |= 1 << (index & 7);
        s_jgot_n++;
    }
    if (s_jgot_n < s_jcount) return;
    xSemaphoreTake(s_jmx, portMAX_DELAY);
    uint8_t *t = s_jdone;
    s_jdone = s_jbuild;
    s_jbuild = t;
    s_jdone_len = total;
    s_jw = w;
    s_jh = h;
    s_jserial++;
    xSemaphoreGive(s_jmx);
    s_jframe = -1;
    g_host.pictures++;
    g_host.picture_at_us = esp_timer_get_time();
}

size_t host_jpeg_take(uint8_t *buf, size_t cap, int *w, int *h, uint32_t *serial)
{
    size_t n = 0;
    xSemaphoreTake(s_jmx, portMAX_DELAY);
    if (s_jdone_len && s_jserial != *serial && s_jdone_len <= cap) {
        memcpy(buf, s_jdone, s_jdone_len);
        n = s_jdone_len;
        *w = s_jw;
        *h = s_jh;
        *serial = s_jserial;
    }
    xSemaphoreGive(s_jmx);
    return n;
}

uint32_t host_jpeg_serial(void) { return s_jserial; }
size_t host_jpeg_bytes(void) { return s_jdone_len; }

int host_list_copy(int id, char (*names)[HOST_NAME_BYTES], int max, int *active, int *def, uint8_t *gen)
{
    if (id < 1 || id > 3) return 0;
    host_lock();
    host_list_t *l = &g_host.lists[id - 1];
    uint64_t all = l->total >= 64 ? ~0ULL : (1ULL << l->total) - 1;
    int n = 0;
    if (l->total > 0) {
        char (*src)[HOST_NAME_BYTES] = (l->long_got & all) == all ? l->longs
                                     : (l->short_got & all) == all ? l->names : NULL;
        if (src) {
            n = l->total < max ? l->total : max;
            memcpy(names, src, (size_t)n * HOST_NAME_BYTES);
        }
    }
    if (active) *active = l->active;
    if (def) *def = l->def;
    if (gen) *gen = l->gen;
    host_unlock();
    return n;
}
