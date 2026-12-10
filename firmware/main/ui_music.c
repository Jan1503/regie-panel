// MUSIC: YouTube Music search through verpixeld (/api/music/search), the shared queue (/api/music/queue; the
// reTerminal and every panel see the same one) and the songs heard or remembered on the radio (/api/songs;
// a tap searches for one).
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"

#define LEFT_W  (PAGE_W - 2 * PAD - 420)
#define RIGHT_W 400
#define THUMB_W 128
#define THUMB_H 72

enum { M_RESULTS, M_HEARD, M_SAVED };

static lv_obj_t *s_search, *s_search_lbl, *s_search_x, *s_kind[2], *s_tabs[3], *s_list, *s_qnow, *s_qlist, *s_qvideo, *s_qhead;
static int s_view = M_RESULTS;
static bool s_videos;
static char s_query[120];
static cJSON *s_results, *s_songs;
static int s_try;
static uint32_t s_req, s_qgen = UINT32_MAX;

static void render(void);

// ---- queue --------------------------------------------------------------------------------------

static void q_done_cb(int st, char *body, size_t len, void *ctx)
{
    char *play = ctx;   // for "play now": what to send to /api/music/play when verpixeld has no queue yet
    if (st == 404 && play) {
        api_post("/api/music/play", play, NULL, NULL);
    } else if (st == 404) {
        ui_toast_err("verpixeld has no queue yet (update it); tap a song to play it");
    } else if (st != 200) {
        ui_toast_err("The queue did not change");
    }
    free(play);
    ui_queue_refresh();
}

typedef struct {
    char *body, *play;
} queued_t;

static void video_then_add_cb(int st, char *body, size_t len, void *ctx)
{
    queued_t *q = ctx;
    api_post("/api/music/queue", q->body, q_done_cb, q->play);
    free(q->body);
    free(q);
}

static void add(const cJSON *r, const char *where)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "url", jstr(r, "url"));
    cJSON_AddStringToObject(o, "id", jstr(r, "id"));
    cJSON_AddStringToObject(o, "title", jstr(r, "title"));
    cJSON_AddStringToObject(o, "artist", jstr(r, "artist"));
    cJSON_AddStringToObject(o, "duration", jstr(r, "duration"));
    cJSON_AddStringToObject(o, "where", where);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    char *play = NULL;
    // a video result (also when the search fell back to the other kind) plays as video
    bool vid = !strcmp(jstr(r, "type"), "video");
    if (!strcmp(where, "now")) {
        ui_host_takes_over();
        cJSON *p = cJSON_CreateObject();
        cJSON_AddStringToObject(p, "url", jstr(r, "url"));
        cJSON_AddStringToObject(p, "title", jstr(r, "title"));
        cJSON_AddStringToObject(p, "artist", jstr(r, "artist"));
        cJSON_AddBoolToObject(p, "preferVideo", vid);
        cJSON_AddBoolToObject(p, "audioOnly", !vid);
        play = cJSON_PrintUnformatted(p);
        cJSON_Delete(p);
    }
    // a video played now: the queue's Wall switch goes on first, so it starts on the wall (songs leave the
    // switch as it is: with Wall on they play as video too)
    if (play && vid && !ui_queue()->video) {
        queued_t *q = malloc(sizeof(*q));
        if (q) {
            q->body = body;
            q->play = play;
            api_post("/api/music/queue/video?on=true", NULL, video_then_add_cb, q);
            ui_on(s_qvideo, true);
            body = NULL;
        }
    }
    if (body) api_post("/api/music/queue", body, q_done_cb, play);
    free(body);
    const char *t = jstr(r, "title");
    bool busy = host_online() && g_host.state == PS_PLAYING && !ui_queue()->cur_title[0];
    if (!strcmp(where, "now")) ui_toast("Playing %s", t);
    else if (busy) ui_toast("%s queued; Next on PLAY starts the queue now", t);
    else ui_toast(!strcmp(where, "next") ? "%s plays next" : "%s queued", t);
}

static void q_rm_cb(lv_event_t *e)
{
    char path[48];
    snprintf(path, sizeof(path), "/api/music/queue/%d", (int)(intptr_t)lv_event_get_user_data(e));
    api_delete(path, q_done_cb, NULL);
}

static void q_op_cb(lv_event_t *e)
{
    const char *op = lv_event_get_user_data(e);
    if (!strcmp(op, "video")) {
        bool on = !ui_queue()->video;
        api_post(on ? "/api/music/queue/video?on=true" : "/api/music/queue/video?on=false", NULL, q_done_cb, NULL);
        ui_on(s_qvideo, on);
        ui_toast(on ? "Songs play as video on the wall" : "Songs play as sound only");
        return;
    }
    char path[48];
    snprintf(path, sizeof(path), "/api/music/queue/%s", op);
    api_post(path, NULL, q_done_cb, NULL);
}

static void render_queue(void)
{
    const ui_queue_t *q = ui_queue();
    if (q->gen == s_qgen) return;
    s_qgen = q->gen;
    ui_on(s_qvideo, q->valid && q->video);
    if (q->cur_title[0]) lv_label_set_text_fmt(s_qnow, "%s%s%s", q->cur_title, q->cur_artist[0] ? "  \xC2\xB7  " : "",
                                               q->cur_artist);
    else lv_label_set_text(s_qnow, q->valid ? "Nothing from the queue plays." : "The queue needs verpixeld.");
    lv_label_set_text(s_qhead, q->waiting ? "QUEUED \xC2\xB7 Next on PLAY starts it" : "UP NEXT");
    lv_obj_clean(s_qlist);
    if (!q->n) ui_empty(s_qlist, "Empty. Add songs with + or play one next.");
    for (int i = 0; i < q->n; i++) {
        lv_obj_t *row = ui_box(s_qlist);
        lv_obj_set_size(row, LV_PCT(100), 56);
        lv_obj_t *t = ui_label(row, F_BODY, C_TEXT, q->items[i].title);
        lv_obj_set_width(t, RIGHT_W - 100);
        ui_dots(t);
        lv_obj_align(t, LV_ALIGN_TOP_LEFT, 0, 2);
        lv_obj_t *a = ui_label(row, F_SMALL, C_MUTED, q->items[i].artist);
        lv_obj_set_width(a, RIGHT_W - 100);
        ui_dots(a);
        lv_obj_align(a, LV_ALIGN_TOP_LEFT, 0, 30);
        lv_obj_t *x = ui_icon_btn(row, LV_SYMBOL_CLOSE, 44, q_rm_cb, (void *)(intptr_t)i);
        lv_obj_align(x, LV_ALIGN_RIGHT_MID, 0, 0);
    }
}

// ---- search -------------------------------------------------------------------------------------

static void ask(bool videos);

static void search_cb(int st, char *body, size_t len, void *ctx)
{
    if ((uint32_t)(intptr_t)ctx != s_req) return;
    cJSON *o = api_json(body);
    const char *fail = st != 200 ? "search failed" : jfail(o);
    cJSON *res = jget(o, "results");
    int n = cJSON_GetArraySize(res);
    // YouTube Music sometimes fails or answers empty: the other kind, then once more
    if ((fail || !n) && s_try < 2) {
        s_try++;
        cJSON_Delete(o);
        ask(s_try == 1 ? !s_videos : s_videos);
        return;
    }
    cJSON_Delete(s_results);
    s_results = (n && !fail) ? cJSON_DetachItemFromObject(o, "results") : cJSON_CreateArray();
    if (fail && !n) ui_toast_err("%s", fail);
    cJSON_Delete(o);
    render();
}

static void ask(bool videos)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "query", s_query);
    cJSON_AddNumberToObject(o, "maxResults", 24);
    cJSON_AddBoolToObject(o, "preferVideo", videos);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    api_post("/api/music/search", body, search_cb, (void *)(intptr_t)s_req);
    free(body);
}

static void set_view(int v)
{
    s_view = v;
    for (int i = 0; i < 3; i++) ui_on(s_tabs[i], i == v);
}

#define SEARCH_HINT "Search songs, artists, albums"

// An empty query clears the search: the field shows its hint again and the results go.
static void search(const char *q)
{
    strlcpy(s_query, q, sizeof(s_query));
    lv_label_set_text(s_search_lbl, q[0] ? q : SEARCH_HINT);
    lv_obj_set_style_text_color(s_search_lbl, lv_color_hex(q[0] ? C_TEXT : C_MUTED), 0);
    lv_obj_set_hidden(s_search_x, !q[0]);
    set_view(M_RESULTS);
    s_req++;   // a search still running is no longer wanted
    if (!q[0]) {
        cJSON_Delete(s_results);
        s_results = cJSON_CreateArray();
        render();
        return;
    }
    s_try = 0;
    lv_obj_clean(s_list);
    ui_empty(s_list, "Searching\xE2\x80\xA6");
    ask(s_videos);
}

static void search_cb_btn(lv_event_t *e)
{
    if (!api_ready()) {
        ui_toast_err("Music needs verpixeld's address (MORE \xE2\x86\x92 Servers)");
        return;
    }
    ui_entry("Search music", s_query, "Search", search, NULL);
}

static void clear_cb(lv_event_t *e) { search(""); }

static void kind_cb(lv_event_t *e)
{
    s_videos = (bool)(intptr_t)lv_event_get_user_data(e);
    ui_on(s_kind[0], !s_videos);
    ui_on(s_kind[1], s_videos);
    if (s_query[0]) search(s_query);
}

// ---- songs heard / remembered ---------------------------------------------------------------------

static void songs_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON_Delete(s_songs);
    s_songs = api_json(body);
    if (st != 200) ui_toast_err("The song list did not load");
    render();
}

static void tab_cb(lv_event_t *e)
{
    set_view((int)(intptr_t)lv_event_get_user_data(e));
    if (s_view != M_RESULTS) {
        lv_obj_clean(s_list);
        ui_empty(s_list, "Loading\xE2\x80\xA6");
        api_get("/api/songs", songs_cb, NULL);
    } else {
        render();
    }
}

static void find_cb(lv_event_t *e)
{
    cJSON *arr = jget(s_songs, s_view == M_SAVED ? "saved" : "history");
    cJSON *s = cJSON_GetArrayItem(arr, (int)(intptr_t)lv_event_get_user_data(e));
    if (s) {
        char q[200];
        const char *a = jstr(s, "artist");
        snprintf(q, sizeof(q), "%s%s%s", a, a[0] ? " " : "", jstr(s, "title"));
        search(q);
    }
}

// ---- results --------------------------------------------------------------------------------------

static void res_cb(lv_event_t *e)
{
    intptr_t v = (intptr_t)lv_event_get_user_data(e);
    cJSON *r = cJSON_GetArrayItem(s_results, (int)(v >> 2));
    if (!r) return;
    static const char *const where[] = { "now", "next", "last" };
    add(r, where[v & 3]);
}

static void render(void)
{
    lv_obj_clean(s_list);
    if (!api_ready()) {
        ui_empty(s_list, "Music needs verpixeld's address (MORE \xE2\x86\x92 Servers).");
        return;
    }
    if (s_view == M_RESULTS) {
        int n = cJSON_GetArraySize(s_results);
        if (!n) {
            ui_empty(s_list, s_query[0] ? "Nothing found." : "Search for a song, an artist or an album.");
            return;
        }
        for (int i = 0; i < n; i++) {
            cJSON *r = cJSON_GetArrayItem(s_results, i);
            lv_obj_t *row = lv_button_create(s_list);
            lv_obj_remove_style_all(row);
            lv_obj_set_size(row, LV_PCT(100), THUMB_H + 20);
            lv_obj_set_style_bg_color(row, lv_color_hex(C_CARD), 0);
            lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(row, lv_color_hex(C_BTN), LV_STATE_PRESSED);
            lv_obj_set_style_radius(row, 14, 0);
            lv_obj_add_event_cb(row, res_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(i << 2 | 0));
            lv_obj_t *pic = ui_pic(row, THUMB_W, THUMB_H, NULL);
            lv_obj_align(pic, LV_ALIGN_LEFT_MID, 10, 0);
            lv_obj_set_style_radius(pic, 10, 0);
            const char *id = jstr(r, "id");
            if (id[0]) {
                char src[120];
                snprintf(src, sizeof(src), "https://i.ytimg.com/vi/%s/mqdefault.jpg", id);
                img_set(ui_pic_img(pic), src, THUMB_W, THUMB_H, IMG_COVER);
            }
            const char *dur = jstr(r, "duration");
            int tx = THUMB_W + 26, tw = LEFT_W - tx - 3 * 62 - 20;
            lv_obj_t *t = ui_label(row, F_BODYB, C_TEXT, jstr(r, "title"));
            lv_obj_set_width(t, tw);
            ui_dots(t);
            lv_obj_align(t, LV_ALIGN_TOP_LEFT, tx, 16);
            char meta[160];
            const char *ar = jstr(r, "artist"), *al = jstr(r, "album");
            snprintf(meta, sizeof(meta), "%s%s%s%s%s", ar, al[0] && ar[0] ? " \xC2\xB7 " : "", al,
                     dur[0] ? "  \xC2\xB7  " : "", dur);
            lv_obj_t *m = ui_label(row, F_SMALL, C_MUTED, meta);
            lv_obj_set_width(m, tw);
            ui_dots(m);
            lv_obj_align(m, LV_ALIGN_TOP_LEFT, tx, 50);
            lv_obj_t *btns = ui_flex(row, LV_FLEX_FLOW_ROW, 8);
            lv_obj_align(btns, LV_ALIGN_RIGHT_MID, -10, 0);
            lv_obj_t *b = ui_icon_btn(btns, LV_SYMBOL_PLAY, 54, res_cb, (void *)(intptr_t)(i << 2 | 0));
            ui_gradient(b);
            ui_img_btn(btns, icon(IC_QUEUE, 26), 54, res_cb, (void *)(intptr_t)(i << 2 | 1));
            ui_icon_btn(btns, LV_SYMBOL_PLUS, 54, res_cb, (void *)(intptr_t)(i << 2 | 2));
        }
        return;
    }
    cJSON *arr = jget(s_songs, s_view == M_SAVED ? "saved" : "history");
    int n = cJSON_GetArraySize(arr);
    if (!n) {
        ui_empty(s_list, "Nothing yet. \"Remember\" on PLAY or RADIO keeps a song here.");
        return;
    }
    char station[96] = "\x01";
    for (int i = 0; i < n && i < 150; i++) {
        cJSON *s = cJSON_GetArrayItem(arr, i);
        // the station once above its songs; stations that stuff their name: the first part is enough
        char src[96];
        strlcpy(src, jstr(s, "source"), sizeof(src));
        char *cut = strstr(src, "||");
        if (cut) *cut = 0;
        size_t k = strlen(src);
        while (k && src[k - 1] == ' ') src[--k] = 0;
        if (strcmp(src, station)) {
            strlcpy(station, src, sizeof(station));
            if (src[0]) ui_section(s_list, src);
        }
        const char *a = jstr(s, "artist");
        char title[200];
        snprintf(title, sizeof(title), "%s%s%s", a, a[0] ? " \xE2\x80\x93 " : "", jstr(s, "title"));
        ui_row_btn(s_list, LV_SYMBOL_KEYBOARD, title, NULL, find_cb, (void *)(intptr_t)i);
    }
}

// ---- build --------------------------------------------------------------------------------------

static void build(lv_obj_t *root)
{
    s_results = cJSON_CreateArray();
    lv_obj_t *top = ui_box(root);
    lv_obj_set_size(top, LEFT_W, 60);
    lv_obj_set_pos(top, PAD + 4, 0);
    s_search = ui_btn(top, LV_SYMBOL_KEYBOARD, NULL, search_cb_btn, NULL);
    lv_obj_set_size(s_search, LEFT_W - 210, 56);
    lv_obj_set_flex_align(s_search, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_bg_color(s_search, lv_color_hex(C_CARD), 0);
    lv_obj_set_style_border_width(s_search, 1, 0);
    lv_obj_set_style_border_color(s_search, lv_color_hex(C_LINE), 0);
    s_search_lbl = ui_label(s_search, F_BODY, C_MUTED, SEARCH_HINT);
    ui_dots(s_search_lbl);
    lv_obj_set_flex_grow(s_search_lbl, 1);
    s_search_x = ui_icon_btn(s_search, LV_SYMBOL_CLOSE, 44, clear_cb, NULL);   // clears the search; its click stays its own
    lv_obj_set_flex_align(s_search_x, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_hidden(s_search_x, true);
    lv_obj_t *kinds = ui_flex(top, LV_FLEX_FLOW_ROW, 8);
    lv_obj_align(kinds, LV_ALIGN_RIGHT_MID, 0, 0);
    s_kind[0] = ui_chip(kinds, "Songs", kind_cb, (void *)0);
    s_kind[1] = ui_chip(kinds, "Videos", kind_cb, (void *)1);
    ui_on(s_kind[0], true);

    lv_obj_t *tabs = ui_flex(root, LV_FLEX_FLOW_ROW, 8);
    lv_obj_set_pos(tabs, PAD + 4, 72);
    static const char *const names[3] = { "Results", "Heard on the radio", "Remembered" };
    for (int i = 0; i < 3; i++) s_tabs[i] = ui_chip(tabs, names[i], tab_cb, (void *)(intptr_t)i);
    ui_on(s_tabs[0], true);

    s_list = ui_scroll(root, LV_FLEX_FLOW_COLUMN, 10);
    lv_obj_set_size(s_list, LEFT_W, PAGE_H - 132);
    lv_obj_set_pos(s_list, PAD + 4, 128);
    lv_obj_set_style_pad_bottom(s_list, 20, 0);
    ui_empty(s_list, "Search for a song, an artist or an album.");

    // the queue
    lv_obj_t *q = ui_card(root);
    lv_obj_set_size(q, RIGHT_W, PAGE_H - 8);
    lv_obj_align(q, LV_ALIGN_TOP_RIGHT, -PAD, 0);
    lv_obj_t *qt = ui_label(q, F_TITLE, C_TEXT, "Queue");
    lv_obj_align(qt, LV_ALIGN_TOP_LEFT, 0, 0);
    ui_section(q, "NOW");
    lv_obj_t *nl = lv_obj_get_child(q, -1);
    lv_obj_align(nl, LV_ALIGN_TOP_LEFT, 0, 40);
    s_qnow = ui_label(q, F_BODY, C_TEXT, "");
    lv_obj_set_width(s_qnow, RIGHT_W - 34);
    ui_dots(s_qnow);
    lv_obj_align(s_qnow, LV_ALIGN_TOP_LEFT, 0, 72);
    s_qhead = ui_label(q, F_SMALL, C_ACCENT, "UP NEXT");
    lv_obj_align(s_qhead, LV_ALIGN_TOP_LEFT, 0, 116);
    s_qlist = ui_scroll(q, LV_FLEX_FLOW_COLUMN, 6);
    lv_obj_set_size(s_qlist, RIGHT_W - 32, PAGE_H - 8 - 146 - 86);
    lv_obj_align(s_qlist, LV_ALIGN_TOP_LEFT, 0, 144);
    lv_obj_t *ops = ui_flex(q, LV_FLEX_FLOW_ROW, 8);
    lv_obj_align(ops, LV_ALIGN_BOTTOM_LEFT, 0, 0);
    ui_btn(ops, LV_SYMBOL_NEXT, "Skip", q_op_cb, "skip");
    ui_btn(ops, LV_SYMBOL_TRASH, "Clear", q_op_cb, "clear");
    s_qvideo = ui_chip(ops, LV_SYMBOL_VIDEO " Wall", q_op_cb, "video");
}

static void show(void)
{
    ui_queue_refresh();
    s_qgen = UINT32_MAX;
    render_queue();
    if (s_view == M_RESULTS && !cJSON_GetArraySize(s_results)) render();
}

static void tick(void) { render_queue(); }

const page_def_t PAGE_MUSIC = {
    .name = "Music", .sym = LV_SYMBOL_AUDIO, .build = build, .show = show, .tick = tick,
};
