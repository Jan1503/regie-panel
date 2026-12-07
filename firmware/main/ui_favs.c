// FAVS: verpixeld's favorites as tiles with their pictures (/api/favorites), the one that plays marked.
// Without verpixeld's API the names PixTone sends (list 1) are buttons.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "host.h"
#include "esp_heap_caps.h"

#define MAX_FAVS 120
#define TILE_W   266
#define PIC_H    150

typedef struct { char id[48], name[96], type[24]; } fav_t;

static lv_obj_t *s_root, *s_grid, *s_head;
static fav_t *s_favs;
static int s_n;
static lv_obj_t *s_tiles[MAX_FAVS];
static uint8_t s_list_gen = 0xFF;
static int s_list_active = -2;

static int cmp_name(const void *a, const void *b) { return strcasecmp(((const fav_t *)a)->name, ((const fav_t *)b)->name); }

static void played_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) ui_toast_err("%s", fail ? fail : "did not start");
    else ui_toast("Playing %s", s_favs[(int)(intptr_t)ctx].name);
    cJSON_Delete(o);
}

static void tile_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    char id[100], path[160];
    snprintf(path, sizeof(path), "/api/favorites/%s/play", api_esc(s_favs[i].id, id, sizeof(id)));
    ui_host_takes_over();
    api_post(path, NULL, played_cb, (void *)(intptr_t)i);
}

static void list_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    ui_host_takes_over();
    ui_key_gen(KEY_SELECT, (LIST_FAVS << 12) | i, g_host.lists[LIST_FAVS - 1].gen);
}

static void mark_active(void)
{
    int active = -1, def;
    uint8_t gen;
    char (*all)[HOST_NAME_BYTES] = heap_caps_malloc(HOST_LIST_MAX * HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!all) return;
    int n = host_list_copy(LIST_FAVS, all, HOST_LIST_MAX, &active, &def, &gen);
    const char *act = active >= 0 && active < n ? all[active] : NULL;
    for (int i = 0; i < s_n; i++)
        if (s_tiles[i]) ui_on(s_tiles[i], act && act[0] && !strncmp(s_favs[i].name, act, strlen(act)));
    free(all);
}

static void render_names(void)
{
    lv_obj_clean(s_grid);
    memset(s_tiles, 0, sizeof(s_tiles));
    char (*all)[HOST_NAME_BYTES] = heap_caps_malloc(HOST_LIST_MAX * HOST_NAME_BYTES, MALLOC_CAP_SPIRAM);
    if (!all) return;
    int active = -1, def;
    uint8_t gen;
    int n = host_list_copy(LIST_FAVS, all, HOST_LIST_MAX, &active, &def, &gen);
    lv_label_set_text_fmt(s_head, "%d favorites (names from PixTone; pictures need verpixeld's address)", n);
    if (!n) ui_empty(s_grid, host_online() ? "No favorites yet. Add them in verpixeld (the star in the player)."
                                            : "Waiting for verpixeld\xE2\x80\xA6");
    for (int i = 0; i < n; i++) {
        lv_obj_t *b = ui_row_btn(s_grid, LV_SYMBOL_PLAY, all[i], NULL, list_cb, (void *)(intptr_t)i);
        ui_on(b, i == active);
    }
    free(all);
}

static void favs_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body), *f;
    if (st != 200 || !o) {
        cJSON_Delete(o);
        render_names();
        return;
    }
    s_n = 0;
    cJSON_ArrayForEach(f, jget(o, "favorites")) {
        if (s_n == MAX_FAVS) break;
        fav_t *v = &s_favs[s_n++];
        cJSON *id = jget(f, "id");
        if (cJSON_IsNumber(id)) snprintf(v->id, sizeof(v->id), "%d", id->valueint);
        else strlcpy(v->id, jstr(f, "id"), sizeof(v->id));
        strlcpy(v->name, jstr(f, "name"), sizeof(v->name));
        strlcpy(v->type, jstr(f, "type"), sizeof(v->type));
    }
    qsort(s_favs, s_n, sizeof(fav_t), cmp_name);
    // pictures: the API gives them by id (data URIs are big); fetch the list again for them below
    lv_obj_clean(s_grid);
    memset(s_tiles, 0, sizeof(s_tiles));
    lv_label_set_text_fmt(s_head, "%d favorites", s_n);
    if (!s_n) ui_empty(s_grid, "No favorites yet. Add them in verpixeld (the star in the player).");
    cJSON *arr = jget(o, "favorites");
    for (int i = 0; i < s_n; i++) {
        const char *thumb = "";
        cJSON_ArrayForEach(f, arr) {
            cJSON *id = jget(f, "id");
            char ids[48];
            if (cJSON_IsNumber(id)) snprintf(ids, sizeof(ids), "%d", id->valueint);
            else strlcpy(ids, jstr(f, "id"), sizeof(ids));
            if (!strcmp(ids, s_favs[i].id)) { thumb = jstr(f, "thumbnail"); break; }
        }
        bool radio = !strcasecmp(s_favs[i].type, "Radio");
        s_tiles[i] = ui_tile(s_grid, TILE_W, PIC_H, s_favs[i].name, s_favs[i].type, thumb, radio ? 0 : IMG_COVER,
                             radio ? icon(IC_RADIO, 64) : NULL, radio ? NULL : LV_SYMBOL_VIDEO, tile_cb,
                             (void *)(intptr_t)i);
    }
    cJSON_Delete(o);
    mark_active();
}

static void load(void)
{
    if (!api_ready()) {
        render_names();
        return;
    }
    api_get("/api/favorites", favs_cb, NULL);
}

static void refresh_cb(lv_event_t *e) { load(); }

static void build(lv_obj_t *root)
{
    s_root = root;
    s_favs = heap_caps_calloc(MAX_FAVS, sizeof(fav_t), MALLOC_CAP_SPIRAM);
    s_head = ui_label(root, F_SMALL, C_MUTED, "");
    lv_obj_set_pos(s_head, PAD + 4, 6);
    lv_obj_t *r = ui_icon_btn(root, LV_SYMBOL_REFRESH, 48, refresh_cb, NULL);
    lv_obj_align(r, LV_ALIGN_TOP_RIGHT, -PAD, -6);
    s_grid = ui_grid(root, PAGE_W - 2 * PAD, PAGE_H - 52);
    lv_obj_set_pos(s_grid, PAD + 4, 52);
    ui_empty(s_grid, "Loading\xE2\x80\xA6");
}

static void show(void) { load(); }

static void host_changed(void)
{
    host_lock();
    uint8_t gen = g_host.lists[LIST_FAVS - 1].gen;
    int act = g_host.lists[LIST_FAVS - 1].active;
    host_unlock();
    if (gen == s_list_gen && act == s_list_active) return;
    bool changed_list = gen != s_list_gen;
    s_list_gen = gen;
    s_list_active = act;
    if (ui_page() != P_FAVS) return;
    if (changed_list) load();
    else if (api_ready()) mark_active();
    else render_names();
}

const page_def_t PAGE_FAVS = {
    .name = "Favs", .ic = IC_STAR, .build = build, .show = show, .host = host_changed,
};
