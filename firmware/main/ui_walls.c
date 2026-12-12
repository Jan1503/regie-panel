// The wall this panel controls: its name in the top bar (only with several walls) and a window with a picture of
// each wall to choose another one. verpixeld decides who controls the panel (POST /api/panels/{address}/wall);
// afterwards it sends that wall's address, and the pages load again (ui.c, wall_check).
#include <stdio.h>
#include <string.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "net.h"
#include "settings.h"

#define WALLS_MAX 8
#define TILE_W    596
#define PIC_H     298
#define FRAME     3      // round the chosen wall; always there, or the picture would move

typedef struct { char id[40], name[48]; lv_obj_t *tile; } wall_t;

static wall_t s_walls[WALLS_MAX];
static int s_n;
static bool s_me;                                        // this panel is in verpixeld's list
static char s_host[64], s_wall[40], s_shows[40], s_sound[40];   // its address there, its wall, ids of the walls it hears and sees
static lv_obj_t *s_chip, *s_name, *s_snd, *s_win, *s_hint, *s_grid;

static const char *name_of(const char *id)
{
    for (int i = 0; i < s_n; i++) if (!strcmp(s_walls[i].id, id)) return s_walls[i].name;
    return id;
}

static bool is_me(const cJSON *p)
{
    const char *host = jstr(p, "host"), *w = wifi_ip(), *e = net_ip();
    return (w[0] && !strcmp(host, w)) || (e[0] && !strcmp(host, e));
}

static void pick_cb(lv_event_t *e);

// The wall's own web address: every wall answers under /wall/<id> on the same computer.
static bool picture_url(const char *id, char *url, size_t cap)
{
    char base[200], esc[80];
    strlcpy(base, api_base(), sizeof(base));
    char *p = strstr(base, "://");
    if (!p) return false;
    p = strchr(p + 3, '/');
    if (p) *p = 0;
    snprintf(url, cap, "%s/wall/%s/api/preview/frame", base, api_esc(id, esc, sizeof(esc)));
    return true;
}

static void pictures(void)
{
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *img = s_walls[i].tile ? ui_pic_img(lv_obj_get_child(s_walls[i].tile, 0)) : NULL;
        char url[320];
        if (img && !img_busy(img) && picture_url(s_walls[i].id, url, sizeof(url)))
            img_set(img, url, TILE_W, PIC_H, IMG_DIRECT | IMG_FRESH);
    }
}

static void render(void)
{
    bool show = s_me && s_n > 1;
    lv_obj_set_hidden(s_chip, !show);
    if (!show) {
        ui_walls_close();
        return;
    }
    bool other = s_sound[0] && strcmp(s_sound, s_shows);
    lv_label_set_text(s_name, name_of(s_shows));
    lv_obj_set_hidden(s_snd, !other);
    if (other) lv_label_set_text_fmt(s_snd, LV_SYMBOL_VOLUME_MAX " %s", name_of(s_sound));

    if (strcmp(s_shows, s_wall))
        lv_label_set_text_fmt(s_hint, "%s does not run. %s stands in until it is back.", name_of(s_wall), name_of(s_shows));
    else if (!s_sound[0]) lv_label_set_text(s_hint, "This panel plays no sound.");
    else if (other)
        lv_label_set_text_fmt(s_hint, "This panel plays the sound of %s. Play and volume here are for %s.",
                              name_of(s_sound), name_of(s_shows));
    else lv_label_set_text(s_hint, "The sound stays where it is when the panel shows another wall.");
    for (int i = 0; i < s_n; i++)
        if (s_walls[i].tile) ui_on(s_walls[i].tile, !strcmp(s_walls[i].id, s_wall));
}

static void build_tiles(void)
{
    lv_obj_clean(s_grid);
    for (int i = 0; i < s_n; i++) {
        lv_obj_t *t = ui_tile(s_grid, TILE_W, PIC_H, s_walls[i].name, NULL, NULL, 0, icon(IC_WALL, 64), NULL, pick_cb,
                              (void *)(intptr_t)i);
        lv_obj_set_size(t, TILE_W + 2 * FRAME, PIC_H + 42 + 2 * FRAME);
        lv_obj_set_style_border_width(t, FRAME, 0);
        lv_obj_set_style_bg_color(lv_obj_get_child(t, 0), lv_color_hex(0x000000), 0);
        s_walls[i].tile = t;
    }
}

static void take(const cJSON *o)
{
    wall_t w[WALLS_MAX] = { 0 };
    int n = 0;
    cJSON *it;
    cJSON_ArrayForEach(it, jget(o, "walls")) {
        if (n == WALLS_MAX) break;
        strlcpy(w[n].id, jstr(it, "id"), sizeof(w[n].id));
        strlcpy(w[n].name, jstr(it, "name"), sizeof(w[n].name));
        if (!w[n].name[0]) strlcpy(w[n].name, w[n].id, sizeof(w[n].name));
        n++;
    }
    bool same = n == s_n;
    for (int i = 0; same && i < n; i++) same = !strcmp(w[i].id, s_walls[i].id) && !strcmp(w[i].name, s_walls[i].name);
    if (!same) {
        memcpy(s_walls, w, sizeof(s_walls));
        s_n = n;
        build_tiles();
    }
    cJSON *me = NULL;
    cJSON_ArrayForEach(it, jget(o, "data")) if (is_me(it)) { me = it; break; }
    if (!me) cJSON_ArrayForEach(it, jget(o, "data")) if (!strcasecmp(jstr(it, "name"), settings_name())) { me = it; break; }
    s_me = me != NULL;
    strlcpy(s_host, jstr(me, "host"), sizeof(s_host));
    strlcpy(s_wall, jstr(me, "wall"), sizeof(s_wall));
    strlcpy(s_shows, jstr(me, "shows"), sizeof(s_shows));
    if (!s_shows[0]) strlcpy(s_shows, s_wall, sizeof(s_shows));
    strlcpy(s_sound, jstr(me, "soundWall"), sizeof(s_sound));
    render();
}

static void list_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = st == 200 ? api_json(body) : NULL;
    // an older verpixeld has one wall and no "walls": the chip stays away
    if (cJSON_IsArray(jget(o, "walls"))) take(o);
    cJSON_Delete(o);
}

static void load(void) { if (api_ready()) api_get("/api/panels", list_cb, NULL); }

static void set_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) {
        ui_toast_err("%s", fail ? fail : "The wall was not changed");
        render();
    } else {
        take(o);
        // The window stays over the pages until the wall's address is here and they load again.
        lv_label_set_text_fmt(s_hint, "Changing to %s\xE2\x80\xA6", name_of(s_wall));
    }
    cJSON_Delete(o);
}

static void pick_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i >= s_n || !s_me) return;
    if (!strcmp(s_walls[i].id, s_wall)) {
        ui_walls_close();
        return;
    }
    char host[120], id[80], path[260];
    snprintf(path, sizeof(path), "/api/panels/%s/wall?id=%s", api_esc(s_host, host, sizeof(host)),
             api_esc(s_walls[i].id, id, sizeof(id)));
    api_post(path, NULL, set_cb, NULL);
}

static void open_cb(lv_event_t *e)
{
    render();
    lv_obj_set_hidden(s_win, false);
    lv_obj_move_foreground(s_win);
    load();
    pictures();
}

static void close_cb(lv_event_t *e) { ui_walls_close(); }

void ui_walls_close(void) { if (s_win) lv_obj_set_hidden(s_win, true); }

void ui_walls_changed(void)
{
    ui_walls_close();
    load();
}

void ui_walls_tick(void)
{
    static uint32_t n;
    bool open = !lv_obj_is_hidden(s_win);
    if (n++ % (open ? 4 : 10) == 2) load();
    if (open && n % 2 == 0) pictures();
}

void ui_walls_build(lv_obj_t *bar)
{
    s_chip = ui_btn(bar, NULL, NULL, open_cb, NULL);
    s_name = ui_label(s_chip, F_BODY, C_TEXT, "");
    s_snd = ui_label(s_chip, F_SMALL, C_WARN, "");
    lv_obj_t *const labels[2] = { s_name, s_snd };
    for (int i = 0; i < 2; i++) {
        ui_dots(labels[i]);
        lv_obj_set_style_max_width(labels[i], 220, 0);
    }
    lv_obj_set_hidden(s_chip, true);

    s_win = ui_box(lv_layer_top());
    lv_obj_set_size(s_win, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_win, lv_color_hex(C_BG), 0);
    lv_obj_set_style_bg_opa(s_win, LV_OPA_COVER, 0);
    lv_obj_set_clickable(s_win, true);
    lv_obj_t *t = ui_label(s_win, F_TITLE, C_TEXT, "Walls");
    lv_obj_set_pos(t, 30, 20);
    s_hint = ui_label(s_win, F_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_hint, 150, 27);
    lv_obj_set_width(s_hint, UI_W - 260);
    ui_dots(s_hint);
    lv_obj_t *x = ui_icon_btn(s_win, LV_SYMBOL_CLOSE, 56, close_cb, NULL);
    lv_obj_align(x, LV_ALIGN_TOP_RIGHT, -20, 10);
    s_grid = ui_grid(s_win, UI_W - 2 * 30 + 8, UI_H - 84);
    lv_obj_set_pos(s_grid, 30, 84);
    lv_obj_set_hidden(s_win, true);
}
