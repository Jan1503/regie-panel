// LIBRARY: the media share through verpixeld (/api/media/browse). Folders as tiles with their picture
// (Jellyfin's folder.jpg, /api/media/cover), films play on the wall with sound to the panels, music plays as
// sound only. Up, a path you can tap back through, and a filter for long folders.
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <ctype.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"

#define TILE_W    206
#define PIC_H     206
#define MAX_TILES 240
#define MAX_ROWS  400

static ui_ticker_t s_ticker;
static lv_obj_t *s_path, *s_up, *s_filter, *s_grid;
static cJSON *s_data;
static char s_cur[400], s_parent[400], s_filter_txt[60];
static bool s_has_parent, s_loaded;
static uint32_t s_req;

// Jellyfin and Kodi add ids to folder names ("Heat (1995) [tmdbid-949]"); the tiles show the name only.
static void nice_name(const char *in, char *out, size_t cap)
{
    static const char *const ids[] = { "tmdbid", "imdbid", "tvdbid", "tvmazeid", "tmdb", "imdb", "tvdb" };
    size_t o = 0;
    for (const char *p = in; *p && o + 1 < cap;) {
        if (*p == '[' || *p == '{') {
            char close = *p == '[' ? ']' : '}';
            const char *e = strchr(p, close);
            bool id = false;
            for (size_t i = 0; e && i < sizeof(ids) / sizeof(ids[0]); i++) {
                size_t n = strlen(ids[i]);
                if (!strncasecmp(p + 1, ids[i], n) && (p[1 + n] == '-' || p[1 + n] == '=')) id = true;
            }
            if (id) {
                while (o && out[o - 1] == ' ') o--;
                p = e + 1;
                continue;
            }
        }
        out[o++] = *p++;
    }
    while (o && out[o - 1] == ' ') o--;
    out[o] = 0;
}

static bool contains(const char *hay, const char *needle)
{
    if (!needle[0]) return true;
    size_t n = strlen(needle);
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return true;
    return false;
}

// "Films/Heat (1995)/x.mkv" -> each part escaped, the slashes kept
static void path_esc(const char *p, char *out, size_t cap)
{
    size_t o = 0;
    while (*p && o + 4 < cap) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        char part[300], esc[600];
        if (n >= sizeof(part)) n = sizeof(part) - 1;
        memcpy(part, p, n);
        part[n] = 0;
        api_esc(part, esc, sizeof(esc));
        o += snprintf(out + o, cap - o, "%s%s", esc, e ? "/" : "");
        if (o >= cap) { out[cap - 1] = 0; return; }
        p = e ? e + 1 : p + n;
    }
    out[o < cap ? o : cap - 1] = 0;
}

static void open_path(const char *path);

static void dir_cb(lv_event_t *e)
{
    cJSON *d = cJSON_GetArrayItem(jget(s_data, "directories"), (int)(intptr_t)lv_event_get_user_data(e));
    if (d) open_path(jstr(d, "path"));
}

static void played_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "did not start");
    cJSON_Delete(o);
}

static void file_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    bool video = i < 10000;
    cJSON *f = cJSON_GetArrayItem(jget(s_data, video ? "videos" : "audioFiles"), video ? i : i - 10000);
    if (!f) return;
    char esc[900], path[1000];
    path_esc(jstr(f, "path"), esc, sizeof(esc));
    snprintf(path, sizeof(path), video ? "/api/media/play/%s?loop=false" : "/api/media/audio/play/%s?loop=false", esc);
    ui_host_takes_over();
    api_post(path, NULL, played_cb, NULL);
    ui_toast("Playing %s%s", jstr(f, "name"), video ? " on the wall" : "");
}

static void render(void)
{
    ui_ticker_reset(&s_ticker);
    lv_obj_clean(s_grid);
    char crumbs[480];
    snprintf(crumbs, sizeof(crumbs), "Media%s", s_cur[0] ? "" : "");
    for (const char *p = s_cur; *p;) {
        const char *e = strchr(p, '/');
        size_t n = e ? (size_t)(e - p) : strlen(p);
        size_t o = strlen(crumbs);
        snprintf(crumbs + o, sizeof(crumbs) - o, "  \xE2\x80\xBA  %.*s", (int)n, p);
        p = e ? e + 1 : p + n;
    }
    lv_label_set_text(s_path, crumbs);
    lv_obj_set_state(s_up, LV_STATE_DISABLED, !s_has_parent);
    if (s_filter_txt[0]) {
        char t[90];
        snprintf(t, sizeof(t), LV_SYMBOL_LIST " \xE2\x80\x9C%s\xE2\x80\x9D", s_filter_txt);
        ui_text(s_filter, t);
    } else {
        ui_text(s_filter, LV_SYMBOL_LIST " Filter");
    }
    ui_on(s_filter, s_filter_txt[0] != 0);

    int tiles = 0, rows = 0, i = 0;
    cJSON *d;
    cJSON_ArrayForEach(d, jget(s_data, "directories")) {
        char name[200];
        nice_name(jstr(d, "name"), name, sizeof(name));
        if (contains(name, s_filter_txt) && tiles < MAX_TILES) {
            char esc[700], src[760];
            snprintf(src, sizeof(src), "/api/media/cover?path=%s", api_esc(jstr(d, "path"), esc, sizeof(esc)));
            ui_tile(s_grid, TILE_W, PIC_H, name, NULL, src, IMG_COVER, NULL, LV_SYMBOL_DIRECTORY, dir_cb,
                    (void *)(intptr_t)i);
            tiles++;
        }
        i++;
    }
    static const char *const kinds[2] = { "videos", "audioFiles" };
    for (int k = 0; k < 2; k++) {
        i = 0;
        cJSON *f;
        cJSON_ArrayForEach(f, jget(s_data, kinds[k])) {
            const char *name = jstr(f, "name");
            if (contains(name, s_filter_txt) && rows < MAX_ROWS) {
                lv_obj_t *r = ui_row_btn(s_grid, k ? LV_SYMBOL_AUDIO : LV_SYMBOL_VIDEO, name,
                                         k ? "sound" : "on the wall", file_cb, (void *)(intptr_t)(k * 10000 + i));
                lv_obj_t *pl = ui_label(r, &lv_font_montserrat_24, C_ACCENT, LV_SYMBOL_PLAY);
                (void)pl;
                rows++;
            }
            i++;
        }
    }
    if (!tiles && !rows)
        ui_empty(s_grid, s_filter_txt[0] ? "Nothing here matches the filter." : "Empty folder.");
    lv_obj_scroll_to_y(s_grid, 0, LV_ANIM_OFF);
}

static void browse_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(uintptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    if (st != 200 || !o) {
        cJSON_Delete(o);
        ui_ticker_reset(&s_ticker);
        lv_obj_clean(s_grid);
        ui_empty(s_grid, st < 0 ? "verpixeld does not answer." : "The media share could not be read.");
        return;
    }
    const char *cur = jstr(o, "currentPath");
    if (strcmp(cur, s_cur)) s_filter_txt[0] = 0;
    strlcpy(s_cur, cur, sizeof(s_cur));
    cJSON *par = jget(o, "parentPath");
    s_has_parent = cJSON_IsString(par);
    strlcpy(s_parent, s_has_parent ? par->valuestring : "", sizeof(s_parent));
    cJSON_Delete(s_data);
    s_data = o;
    s_loaded = true;
    const char *fail = jfail(o);
    if (fail) ui_toast_err("%s", fail);
    render();
}

static void open_path(const char *path)
{
    ui_ticker_reset(&s_ticker);
    lv_obj_clean(s_grid);
    if (!api_ready()) {
        ui_empty(s_grid, "verpixeld has not sent its address yet (MORE \xE2\x80\xBA Servers).");
        return;
    }
    ui_empty(s_grid, "Loading\xE2\x80\xA6");
    char esc[700], p[760];
    if (path && path[0]) snprintf(p, sizeof(p), "/api/media/browse?path=%s", api_esc(path, esc, sizeof(esc)));
    else strcpy(p, "/api/media/browse");
    api_get(p, browse_cb, (void *)(uintptr_t)++s_req);
}

static void up_cb(lv_event_t *e)
{
    if (!s_has_parent) return;
    char p[400];
    strlcpy(p, s_parent, sizeof(p));
    open_path(p);
}

static void home_cb(lv_event_t *e) { open_path(""); }

static void reload_cb(lv_event_t *e)
{
    char p[400];
    strlcpy(p, s_cur, sizeof(p));
    open_path(p);
}

static void filter_done(const char *t)
{
    strlcpy(s_filter_txt, t ? t : "", sizeof(s_filter_txt));
    if (s_data) render();
}

static void filter_cb(lv_event_t *e) { ui_entry("Filter this folder", s_filter_txt, "Filter", filter_done, NULL); }

// Film and folder names that do not fit run, one tile after the other.
static void ticker_cb(lv_timer_t *t)
{
    if (ui_page() == P_LIBRARY) ui_ticker_step(&s_ticker);
    else ui_ticker_reset(&s_ticker);
}

static void build(lv_obj_t *root)
{
    lv_obj_t *bar = ui_flex(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_pos(bar, PAD + 4, 0);
    lv_obj_set_flex_align(bar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    ui_icon_btn(bar, LV_SYMBOL_HOME, 48, home_cb, NULL);
    s_up = ui_icon_btn(bar, LV_SYMBOL_UP, 48, up_cb, NULL);
    s_path = ui_label(bar, F_BODYB, C_TEXT, "Media");
    lv_obj_set_width(s_path, PAGE_W - 2 * PAD - 120 - 300);
    lv_label_set_long_mode(s_path, LV_LABEL_LONG_MODE_DOTS);   // one line
    lv_obj_set_height(s_path, lv_font_get_line_height(F_BODYB));
    lv_obj_t *right = ui_flex(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_align(right, LV_ALIGN_TOP_RIGHT, -PAD, 0);
    lv_obj_set_flex_align(right, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_filter = ui_chip(right, LV_SYMBOL_LIST " Filter", filter_cb, NULL);
    ui_icon_btn(right, LV_SYMBOL_REFRESH, 48, reload_cb, NULL);
    s_grid = ui_grid(root, PAGE_W - 2 * PAD, PAGE_H - 64);
    s_ticker.grid = s_grid;
    lv_timer_create(ticker_cb, 6000, NULL);
    lv_obj_set_pos(s_grid, PAD + 4, 64);
}

static void show(void)
{
    if (!s_loaded) open_path("");
}

const page_def_t PAGE_LIBRARY = { .name = "Library", .sym = LV_SYMBOL_DIRECTORY, .build = build, .show = show };
