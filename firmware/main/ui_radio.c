// RADIO: stations as tiles with their logos. Sources on the left: my stations, top, Germany, genres,
// countries, recently played, search. Through verpixeld's radio API when it is known, else straight from
// radio-browser.info, with the last copy of "my stations" kept on the panel. A station plays on verpixeld
// (the wall and every panel) or on this panel alone; without verpixeld always here. The star saves a
// station, edit mode moves and removes them. "On air" shows the song and remembers it.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"
#include "lradio.h"
#include "store.h"
#include "esp_heap_caps.h"

#define TILE_W  212
#define PIC_H   118
#define MAX_ST  80
#define NAV_W   212
#define RB      "https://de1.api.radio-browser.info/json"

enum { V_MINE, V_TOP, V_DE, V_GENRES, V_COUNTRIES, V_RECENT, V_SEARCH, V_COUNT };
static const char *const k_views[V_COUNT] = { "My stations", "Top", "Germany", "Genres", "Countries", "Recent", "Search" };

static lv_obj_t *s_nav[V_COUNT], *s_head, *s_grid, *s_edit, *s_mode_vp, *s_mode_panel, *s_air, *s_air_lbl, *s_air_save;
static int s_view = V_MINE;
static bool s_editing, s_on_panel;
static cJSON *s_list;          // the stations shown (verpixeld's shape)
static cJSON *s_mine;          // my stations (for the stars)
static cJSON *s_chips;         // genres or countries
static char s_query[80], s_now_url[300], s_air_title[160];
static uint32_t s_req;         // drops answers of an older request
static lv_timer_t *s_ticker;   // runs the name of one tile at a time (see ticker_cb)
static ui_ticker_t s_ticker_st;

static const char *st_url(const cJSON *s) { const char *u = jstr(s, "url"); return u; }

// radio-browser's names to verpixeld's
static cJSON *norm_rb(const cJSON *src)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "name", jstr(src, "name"));
    const char *u = jstr(src, "url_resolved");
    cJSON_AddStringToObject(o, "url", u[0] ? u : jstr(src, "url"));
    cJSON_AddStringToObject(o, "favicon", jstr(src, "favicon"));
    cJSON_AddStringToObject(o, "homepage", jstr(src, "homepage"));
    cJSON_AddStringToObject(o, "country", jstr(src, "country"));
    cJSON_AddStringToObject(o, "countryCode", jstr(src, "countrycode"));
    cJSON_AddStringToObject(o, "codec", jstr(src, "codec"));
    cJSON_AddNumberToObject(o, "bitrate", jnum(src, "bitrate", 0));
    cJSON_AddStringToObject(o, "tags", jstr(src, "tags"));
    cJSON_AddStringToObject(o, "stationUuid", jstr(src, "stationuuid"));
    return o;
}

static bool in_mine(const cJSON *s)
{
    const cJSON *m;
    const char *u = st_url(s), *id = jstr(s, "stationUuid");
    cJSON_ArrayForEach(m, s_mine) {
        if (!strcmp(st_url(m), u)) return true;
        if (id[0] && !strcmp(jstr(m, "stationUuid"), id)) return true;
    }
    return false;
}

// ---- playing ------------------------------------------------------------------------------------

static void render(void);

// ctx: the station's url (malloc'd), marked as playing at once instead of at the next /now poll.
static void played_cb(int st, char *body, size_t len, void *ctx)
{
    char *url = ctx;
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) {
        ui_toast_err("%s", fail ? fail : "The station did not start");
    } else if (url && strcmp(url, s_now_url)) {
        strlcpy(s_now_url, url, sizeof(s_now_url));
        render();
    }
    cJSON_Delete(o);
    free(url);
}

static void play(const cJSON *s)
{
    const char *name = jstr(s, "name");
    if (s_on_panel || !api_ready()) {
        if (host_online() && !s_on_panel) ui_toast("verpixeld's API is not known: playing on this panel");
        lradio_play(name, st_url(s), jstr(s, "favicon"));
        ui_toast("%s on this panel", name);
        return;
    }
    ui_host_takes_over();
    const char *id = jstr(s, "id");
    if (s_view == V_MINE && id[0]) {
        char e[64], path[120];
        snprintf(path, sizeof(path), "/api/radio/stations/%s/play", api_esc(id, e, sizeof(e)));
        api_post(path, NULL, played_cb, strdup(st_url(s)));
    } else {
        char *body = cJSON_PrintUnformatted(s);
        api_post("/api/radio/play", body, played_cb, strdup(st_url(s)));
        free(body);
    }
    ui_toast("Playing %s", name);
}

// ---- rendering ----------------------------------------------------------------------------------

static void tile_cb(lv_event_t *e)
{
    cJSON *s = cJSON_GetArrayItem(s_list, (int)(intptr_t)lv_event_get_user_data(e));
    if (s) play(s);
}

static void mine_cb(int st, char *body, size_t len, void *ctx);

static void saved_cb(int st, char *body, size_t len, void *ctx)
{
    if (st == 200) ui_toast("Saved to My stations");
    else ui_toast_err("Not saved");
    api_get("/api/radio/stations", mine_cb, (void *)(intptr_t)-1);
}

static void save_local_mine(void)
{
    char *txt = cJSON_PrintUnformatted(s_mine);
    if (txt) {
        store_write("stations.json", txt, strlen(txt));
        free(txt);
    }
}

static void star_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    cJSON *s = cJSON_GetArrayItem(s_list, (int)(intptr_t)lv_event_get_user_data(e));
    if (!s || in_mine(s)) return;
    if (api_ready()) {
        char *body = cJSON_PrintUnformatted(s);
        api_post("/api/radio/stations", body, saved_cb, NULL);
        free(body);
    } else {
        cJSON_AddItemToArray(s_mine, cJSON_Duplicate(s, true));
        save_local_mine();
        ui_toast("Saved on this panel");
    }
    lv_obj_t *img = lv_obj_get_child(lv_event_get_target_obj(e), 0);
    lv_image_set_src(img, icon(IC_STAR, 26));
}

static void reload(void);

static void edited_cb(int st, char *body, size_t len, void *ctx)
{
    if (st != 200) ui_toast_err("Not changed");
    reload();
}

static void edit_op_cb(lv_event_t *e)
{
    lv_event_stop_bubbling(e);
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    int i = (int)(v >> 2), op = (int)(v & 3);   // 0 delete, 1 left, 2 right
    cJSON *s = cJSON_GetArrayItem(s_list, i);
    if (!s) return;
    char e2[64], path[140];
    api_esc(jstr(s, "id"), e2, sizeof(e2));
    if (op == 0) {
        snprintf(path, sizeof(path), "/api/radio/stations/%s", e2);
        api_delete(path, edited_cb, NULL);
    } else {
        snprintf(path, sizeof(path), "/api/radio/stations/%s/move?delta=%d", e2, op == 1 ? -1 : 1);
        api_post(path, NULL, edited_cb, NULL);
    }
}

static lv_obj_t *small_btn(lv_obj_t *p, const char *sym, intptr_t ud, uint32_t color)
{
    lv_obj_t *b = ui_icon_btn(p, sym, 44, edit_op_cb, (void *)ud);
    lv_obj_set_style_bg_color(b, lv_color_hex(color), 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_90, 0);
    return b;
}

// The logo through verpixeld: the favicon when it is a real picture, else what the station's website offers,
// else a drawn cover (verpixeld's StationCover), so no tile stays empty.
static void logo_src(const cJSON *s, char *out, size_t cap)
{
    char n[200], f[400], h[260], t[160];
    strlcpy(t, jstr(s, "name"), 60);
    api_esc(t, n, sizeof(n));
    const char *fav = jstr(s, "favicon"), *home = jstr(s, "homepage");
    api_esc(strlen(fav) < 128 ? fav : "", f, sizeof(f));
    api_esc(strlen(home) < 80 ? home : "", h, sizeof(h));
    snprintf(out, cap, "@station?name=%s&favicon=%s&home=%s", n, f, h);
}

// Names that do not fit run, one tile after the other (ui_ticker_step).
static void ticker_cb(lv_timer_t *t)
{
    if (ui_page() == P_RADIO) ui_ticker_step(&s_ticker_st);
    else ui_ticker_reset(&s_ticker_st);
}

static void render(void)
{
    ui_ticker_reset(&s_ticker_st);   // its tile goes now
    lv_obj_clean(s_grid);
    int n = cJSON_GetArraySize(s_list);
    if (!n) {
        ui_empty(s_grid, s_view == V_MINE ? "No stations yet. Find some under Top, Genres or Search and tap the star."
                                          : "Nothing found.");
        return;
    }
    char now[300];
    strlcpy(now, lradio_active() ? lradio_url() : s_now_url, sizeof(now));
    for (int i = 0; i < n && i < MAX_ST; i++) {
        cJSON *s = cJSON_GetArrayItem(s_list, i);
        char meta[80];
        const char *cc = jstr(s, "countryCode"), *ctry = jstr(s, "country"), *codec = jstr(s, "codec");
        int br = (int)jnum(s, "bitrate", 0);
        snprintf(meta, sizeof(meta), "%s%s%s%s%s", cc[0] ? cc : ctry, codec[0] ? " \xC2\xB7 " : "", codec,
                 br ? " \xC2\xB7 " : "", "");
        if (br) snprintf(meta + strlen(meta), sizeof(meta) - strlen(meta), "%d kbit/s", br);
        char logo[700];
        if (api_ready()) logo_src(s, logo, sizeof(logo));
        lv_obj_t *t = ui_tile(s_grid, TILE_W, PIC_H, jstr(s, "name"), meta, api_ready() ? logo : NULL, 0,
                              icon(IC_RADIO, 56), NULL, tile_cb, (void *)(intptr_t)i);
        if (now[0] && !strcmp(st_url(s), now)) ui_on(t, true);
        if (s_editing && s_view == V_MINE) {
            lv_obj_t *row = ui_flex(t, LV_FLEX_FLOW_ROW, 6);
            lv_obj_align(row, LV_ALIGN_TOP_RIGHT, -6, 6);
            small_btn(row, LV_SYMBOL_LEFT, (intptr_t)i << 2 | 1, C_BTN);
            small_btn(row, LV_SYMBOL_RIGHT, (intptr_t)i << 2 | 2, C_BTN);
            small_btn(row, LV_SYMBOL_TRASH, (intptr_t)i << 2 | 0, C_BAD);
        } else if (s_view != V_MINE) {
            bool have = in_mine(s);
            lv_obj_t *b = lv_button_create(t);
            lv_obj_remove_style_all(b);
            lv_obj_set_size(b, 48, 48);
            lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_color(b, lv_color_hex(0x000000), 0);
            lv_obj_set_style_bg_opa(b, LV_OPA_50, 0);
            lv_obj_align(b, LV_ALIGN_TOP_RIGHT, -6, 6);
            lv_obj_t *im = lv_image_create(b);
            lv_image_set_src(im, icon(have ? IC_STAR : IC_STAR_O, 26));
            lv_obj_set_style_image_recolor(im, lv_color_hex(have ? C_WARN : C_TEXT), 0);
            lv_obj_set_style_image_recolor_opa(im, LV_OPA_COVER, 0);
            lv_obj_center(im);
            lv_obj_add_event_cb(b, star_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        }
    }
}

static void set_list(cJSON *arr, const char *head)
{
    cJSON_Delete(s_list);
    s_list = arr ? arr : cJSON_CreateArray();
    lv_label_set_text(s_head, head);
    render();
}

static void mine_cb(int st, char *body, size_t len, void *ctx)
{
    intptr_t req = (intptr_t)ctx;
    cJSON *o = api_json(body);
    cJSON *arr = jget(o, "stations");
    if (st == 200 && cJSON_IsArray(arr)) {
        cJSON_Delete(s_mine);
        s_mine = cJSON_DetachItemFromObject(o, "stations");
        save_local_mine();
    }
    cJSON_Delete(o);
    if (req >= 0 && (uint32_t)req == s_req && s_view == V_MINE) {
        char h[64];
        snprintf(h, sizeof(h), "My stations \xC2\xB7 %d", cJSON_GetArraySize(s_mine));
        set_list(cJSON_Duplicate(s_mine, true), h);
    } else if (s_view != V_MINE) {
        render();   // stars
    }
}

typedef struct { uint32_t req; bool rb; char head[80]; } ctx_t;
static ctx_t s_ctx;

static void list_cb(int st, char *body, size_t len, void *ctx)
{
    ctx_t *c = ctx;
    if (c->req != s_req) return;
    cJSON *o = api_json(body);
    cJSON *arr = NULL;
    if (c->rb && cJSON_IsArray(o)) {
        arr = cJSON_CreateArray();
        cJSON *it;
        cJSON_ArrayForEach(it, o) {
            if (cJSON_GetArraySize(arr) >= MAX_ST) break;
            cJSON_AddItemToArray(arr, norm_rb(it));
        }
    } else if (cJSON_IsArray(jget(o, "stations"))) {
        arr = cJSON_DetachItemFromObject(o, "stations");
    }
    if (st != 200 && !arr) ui_toast_err("The radio list did not load");
    cJSON_Delete(o);
    set_list(arr, c->head);
}

static void fetch(const char *vp_path, const char *rb_path, const char *head)
{
    s_ctx.req = ++s_req;
    strlcpy(s_ctx.head, head, sizeof(s_ctx.head));
    lv_obj_clean(s_grid);
    ui_empty(s_grid, "Loading\xE2\x80\xA6");
    lv_label_set_text(s_head, head);
    if (api_ready()) {
        s_ctx.rb = false;
        api_get(vp_path, list_cb, &s_ctx);
    } else if (rb_path) {
        s_ctx.rb = true;
        char url[400];
        snprintf(url, sizeof(url), RB "%s", rb_path);
        api_get(url, list_cb, &s_ctx);
    } else {
        set_list(NULL, head);
    }
}

// ---- chips (genres, countries) --------------------------------------------------------------------

static void chip_cb(lv_event_t *e)
{
    cJSON *c = cJSON_GetArrayItem(s_chips, (int)(intptr_t)lv_event_get_user_data(e));
    if (!c) return;
    char vp[200], rb[300], esc[120], head[100];
    if (s_view == V_GENRES) {
        api_esc(jstr(c, "name"), esc, sizeof(esc));
        snprintf(vp, sizeof(vp), "/api/radio/search?tag=%s&order=votes&limit=60", esc);
        snprintf(rb, sizeof(rb), "/stations/search?tag=%s&order=votes&reverse=true&hidebroken=true&limit=60", esc);
        snprintf(head, sizeof(head), "Genre: %s", jstr(c, "name"));
    } else {
        const char *code = jstr(c, "code");
        if (!code[0]) code = jstr(c, "iso_3166_1");
        api_esc(code, esc, sizeof(esc));
        snprintf(vp, sizeof(vp), "/api/radio/search?country=%s&order=votes&limit=60", esc);
        snprintf(rb, sizeof(rb), "/stations/search?countrycode=%s&order=votes&reverse=true&hidebroken=true&limit=60", esc);
        snprintf(head, sizeof(head), "%s", jstr(c, "name"));
    }
    fetch(vp, rb, head);
}

static int cmp_chip(const void *a, const void *b)
{
    return strcasecmp(jstr(*(cJSON *const *)a, "name"), jstr(*(cJSON *const *)b, "name"));
}

static void chips_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(intptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    cJSON *arr = cJSON_IsArray(o) ? o : jget(o, s_view == V_GENRES ? "tags" : "countries");
    // the busiest first, then alphabetically
    int n = cJSON_GetArraySize(arr);
    cJSON **items = heap_caps_malloc(sizeof(cJSON *) * (n ? n : 1), MALLOC_CAP_SPIRAM);
    int k = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, arr) {
        if (k >= (s_view == V_GENRES ? 80 : 60)) break;
        items[k++] = it;
    }
    qsort(items, k, sizeof(cJSON *), cmp_chip);
    cJSON_Delete(s_chips);
    s_chips = cJSON_CreateArray();
    lv_obj_clean(s_grid);
    lv_obj_t *wrap = ui_flex(s_grid, LV_FLEX_FLOW_ROW_WRAP, 10);
    lv_obj_set_width(wrap, LV_PCT(100));
    for (int i = 0; i < k; i++) {
        cJSON_AddItemToArray(s_chips, cJSON_Duplicate(items[i], true));
        double cnt = jnum(items[i], "count", jnum(items[i], "stationcount", 0));
        char lbl[80];
        if (cnt > 0) snprintf(lbl, sizeof(lbl), "%s  %d", jstr(items[i], "name"), (int)cnt);
        else strlcpy(lbl, jstr(items[i], "name"), sizeof(lbl));
        ui_chip(wrap, lbl, chip_cb, (void *)(intptr_t)i);
    }
    if (!k) ui_empty(s_grid, "Nothing came.");
    free(items);
    cJSON_Delete(o);
}

// ---- views --------------------------------------------------------------------------------------

static void search_done(const char *q)
{
    if (!q[0]) return;
    strlcpy(s_query, q, sizeof(s_query));
    char esc[200], vp[300], rb[300], head[120];
    api_esc(q, esc, sizeof(esc));
    snprintf(vp, sizeof(vp), "/api/radio/search?name=%s&order=votes&limit=60", esc);
    snprintf(rb, sizeof(rb), "/stations/search?name=%s&order=votes&reverse=true&hidebroken=true&limit=60", esc);
    snprintf(head, sizeof(head), "\xE2\x80\x9C%s\xE2\x80\x9D", q);
    fetch(vp, rb, head);
}

static void show_view(int v)
{
    s_view = v;
    for (int i = 0; i < V_COUNT; i++) ui_on(s_nav[i], i == v);
    lv_obj_set_hidden(s_edit, v != V_MINE || !api_ready());
    if (v != V_MINE && s_editing) {
        s_editing = false;
        ui_on(s_edit, false);
    }
    switch (v) {
    case V_MINE:
        if (api_ready()) {
            s_req++;
            lv_label_set_text(s_head, "My stations");
            api_get("/api/radio/stations", mine_cb, (void *)(intptr_t)s_req);
        } else {
            char h[80];
            snprintf(h, sizeof(h), "My stations \xC2\xB7 %d (copy on this panel)", cJSON_GetArraySize(s_mine));
            set_list(cJSON_Duplicate(s_mine, true), h);
        }
        break;
    case V_TOP:
        fetch("/api/radio/search?order=votes&limit=60", "/stations/search?order=votes&reverse=true&hidebroken=true&limit=60",
              "Top worldwide");
        break;
    case V_DE:
        fetch("/api/radio/search?country=DE&order=votes&limit=60",
              "/stations/search?countrycode=DE&order=votes&reverse=true&hidebroken=true&limit=60", "Germany");
        break;
    case V_RECENT:
        fetch("/api/radio/recent", NULL, "Recently played");
        break;
    case V_GENRES:
    case V_COUNTRIES: {
        s_req++;
        lv_label_set_text(s_head, v == V_GENRES ? "Genres" : "Countries");
        lv_obj_clean(s_grid);
        ui_empty(s_grid, "Loading\xE2\x80\xA6");
        if (api_ready()) api_get(v == V_GENRES ? "/api/radio/tags" : "/api/radio/countries", chips_cb, (void *)(intptr_t)s_req);
        else api_get(v == V_GENRES ? RB "/tags?order=stationcount&reverse=true&limit=80&hidebroken=true"
                                   : RB "/countries?order=stationcount&reverse=true&limit=60",
                     chips_cb, (void *)(intptr_t)s_req);
        break;
    }
    case V_SEARCH:
        ui_entry("Search stations", s_query, "Search", search_done, NULL);
        break;
    }
}

static void reload(void) { show_view(s_view); }

static void nav_cb(lv_event_t *e) { show_view((int)(intptr_t)lv_event_get_user_data(e)); }

static void edit_cb(lv_event_t *e)
{
    s_editing = !s_editing;
    ui_on(s_edit, s_editing);
    render();
}

static void mode_cb(lv_event_t *e)
{
    s_on_panel = (bool)(intptr_t)lv_event_get_user_data(e);
    ui_on(s_mode_vp, !s_on_panel);
    ui_on(s_mode_panel, s_on_panel);
}

// ---- on air -------------------------------------------------------------------------------------

static void now_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *url = jstr(jget(o, "station"), "url");
    const char *t = jstr(o, "streamTitle");
    bool changed = strcmp(url, s_now_url) != 0;
    strlcpy(s_now_url, url, sizeof(s_now_url));
    strlcpy(s_air_title, t, sizeof(s_air_title));
    cJSON_Delete(o);
    if (changed) render();
}

static void air_save_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "Nothing to remember");
    else ui_toast("Remembered: %s", jstr(jget(o, "song"), "title"));
    cJSON_Delete(o);
}

static void air_remember_cb(lv_event_t *e) { api_post("/api/songs/save", NULL, air_save_cb, NULL); }

static void update_air(void)
{
    char t[200];
    bool show = false;
    if (lradio_active()) {
        char st[64], logo[4], title[120], err[4];
        lradio_info(st, sizeof(st), logo, sizeof(logo), title, sizeof(title), err, sizeof(err));
        snprintf(t, sizeof(t), "%s%s%s", st, title[0] ? "  \xC2\xB7  " : "", title);
        show = true;
        lv_obj_set_hidden(s_air_save, true);
    } else if (host_online() && (g_host.flags & HF_RADIO) && g_host.state != PS_STOPPED) {
        strlcpy(t, s_air_title[0] ? s_air_title : g_host.title, sizeof(t));
        show = true;
        lv_obj_set_hidden(s_air_save, !api_ready());
    }
    lv_obj_set_hidden(s_air, !show);
    if (show && strcmp(lv_label_get_text(s_air_lbl), t)) lv_label_set_text(s_air_lbl, t);
}

static void tick(void)
{
    static int n;
    if (++n % 20 == 1 && api_ready() && (g_host.flags & HF_RADIO)) api_get("/api/radio/now", now_cb, NULL);
    update_air();
}

// ---- build --------------------------------------------------------------------------------------

static void build(lv_obj_t *root)
{
    s_list = cJSON_CreateArray();
    char *txt = store_read("stations.json", NULL);
    s_mine = txt ? cJSON_Parse(txt) : NULL;
    free(txt);
    if (!cJSON_IsArray(s_mine)) {
        cJSON_Delete(s_mine);
        s_mine = cJSON_CreateArray();
    }

    lv_obj_t *nav = ui_flex(root, LV_FLEX_FLOW_COLUMN, 8);
    lv_obj_set_pos(nav, PAD + 4, 0);
    lv_obj_set_width(nav, NAV_W - 20);
    for (int i = 0; i < V_COUNT; i++) {
        static const char *const syms[V_COUNT] = { LV_SYMBOL_HOME, LV_SYMBOL_UP, LV_SYMBOL_GPS, LV_SYMBOL_AUDIO,
                                                   LV_SYMBOL_GPS, LV_SYMBOL_REFRESH, LV_SYMBOL_KEYBOARD };
        s_nav[i] = ui_btn(nav, syms[i], k_views[i], nav_cb, (void *)(intptr_t)i);
        lv_obj_set_width(s_nav[i], LV_PCT(100));
        lv_obj_set_flex_align(s_nav[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_radius(s_nav[i], 14, 0);
    }
    ui_section(nav, "PLAY ON");
    lv_obj_t *mode = ui_flex(nav, LV_FLEX_FLOW_ROW, 6);
    s_mode_vp = ui_chip(mode, "verpixeld", mode_cb, (void *)0);
    s_mode_panel = ui_chip(mode, "Panel", mode_cb, (void *)1);
    lv_obj_set_width(mode, LV_PCT(100));   // the two share the nav's width (side by side "Panel" was cut off)
    lv_obj_t *const chips[2] = { s_mode_vp, s_mode_panel };
    for (int i = 0; i < 2; i++) {
        lv_obj_set_flex_grow(chips[i], 1);
        lv_obj_set_style_pad_hor(chips[i], 6, 0);
    }
    ui_on(s_mode_vp, true);

    const int x = PAD + NAV_W, w = PAGE_W - x - PAD;
    s_head = ui_label(root, F_TITLE, C_TEXT, "");
    lv_obj_set_pos(s_head, x, 4);
    lv_obj_set_width(s_head, w - 160);
    ui_dots(s_head);
    s_edit = ui_chip(root, LV_SYMBOL_EDIT " Edit", edit_cb, NULL);
    lv_obj_align(s_edit, LV_ALIGN_TOP_RIGHT, -PAD, 0);

    s_air = ui_card(root);
    lv_obj_set_size(s_air, w, 58);
    lv_obj_set_pos(s_air, x, 48);
    lv_obj_set_style_pad_all(s_air, 8, 0);
    lv_obj_set_style_pad_left(s_air, 16, 0);
    lv_obj_t *on = ui_label(s_air, F_SMALL, C_ACCENT, "ON AIR");
    lv_obj_align(on, LV_ALIGN_LEFT_MID, 0, 0);
    s_air_lbl = ui_label(s_air, F_BODY, C_TEXT, "");
    ui_marquee(s_air_lbl, w - 300);
    lv_obj_align(s_air_lbl, LV_ALIGN_LEFT_MID, 84, 0);
    s_air_save = ui_chip(s_air, LV_SYMBOL_PLUS " Remember", air_remember_cb, NULL);
    lv_obj_align(s_air_save, LV_ALIGN_RIGHT_MID, 0, 0);
    lv_obj_set_hidden(s_air, true);

    s_grid = ui_grid(root, w + 8, PAGE_H - 118);
    lv_obj_set_pos(s_grid, x, 118);
    s_ticker_st.grid = s_grid;
    s_ticker = lv_timer_create(ticker_cb, 7000, NULL);
}

static void show(void) { show_view(s_view); }

static void host_changed(void) { if (ui_page() == P_RADIO) update_air(); }

static void wall_changed(void) { s_now_url[0] = s_air_title[0] = 0; }

const page_def_t PAGE_RADIO = {
    .name = "Radio", .ic = IC_RADIO, .build = build, .show = show, .tick = tick, .host = host_changed, .wall = wall_changed,
};
