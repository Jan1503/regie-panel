// See wallpic.h.
#include <string.h>
#include <stdlib.h>
#include "wallpic.h"
#include "host.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "display.h"

// The newest JPEG decoded into v->dec; false when there is none newer.
static bool take_decode(wallpic_t *v)
{
    if (host_jpeg_serial() == v->serial) return false;
    size_t need = host_jpeg_bytes();
    if (!need) return false;
    if (need > v->cap) {
        size_t cap = need + need / 2 + 4096;
        uint8_t *nb = heap_caps_realloc(v->buf, cap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!nb) return false;
        v->buf = nb;
        v->cap = cap;
    }
    int jw, jh;
    uint32_t serial = v->serial;
    size_t n = host_jpeg_take(v->buf, v->cap, &jw, &jh, &serial);
    if (!n) return false;
    v->serial = serial;
    return jpg_decode(v->buf, n, &v->dec) == ESP_OK;
}

bool wallpic_blit(wallpic_t *v, int sw, int sh)
{
    if (!take_decode(v)) return false;
    int w = v->dec.w, h = v->dec.h;
    // fit inside, keep the shape
    int dw = sw, dh = (int)((int64_t)h * sw / w);
    if (dh > sh) {
        dh = sh;
        dw = (int)((int64_t)w * sh / h);
    }
    if (dw != v->bw || dh != v->bh) {
        display_clear();
        v->bw = dw;
        v->bh = dh;
    }
    if (display_blit(v->dec.px, w, h, v->dec.stride, (sw - dw) / 2, (sh - dh) / 2, dw, dh) != ESP_OK) return false;
    v->at_us = esp_timer_get_time();
    return true;
}

// img is fully on the screen, inside its parent, and nothing on the top layer (dialogs, toasts, saver) is shown
static bool direct_ok(lv_obj_t *img)
{
    if (!lv_obj_is_visible(img)) return false;
    // nothing shown on the top layer but what img itself belongs to
    lv_obj_t *top = lv_layer_top(), *own = img;
    while (lv_obj_get_parent(own) && lv_obj_get_parent(own) != top) own = lv_obj_get_parent(own);
    if (lv_obj_get_screen(img) != top && lv_obj_get_screen(img) != lv_screen_active()) return false;
    for (uint32_t i = 0; i < lv_obj_get_child_count(top); i++) {
        lv_obj_t *c = lv_obj_get_child(top, i);
        if (c != own && !lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) return false;
    }
    lv_area_t a, p;
    lv_obj_get_coords(img, &a);
    // nothing on the screen itself lies over img either (e.g. the canvas editor, a full-screen overlay): a
    // later sibling of one of img's ancestors that is shown and overlaps it. img's own later siblings are
    // left out of the blit (holes), so start one level up.
    for (lv_obj_t *o = lv_obj_get_parent(img); o && lv_obj_get_parent(o); o = lv_obj_get_parent(o)) {
        lv_obj_t *par = lv_obj_get_parent(o);
        uint32_t n = lv_obj_get_child_count(par);
        for (uint32_t i = lv_obj_get_index(o) + 1; i < n; i++) {
            lv_obj_t *c = lv_obj_get_child(par, i);
            lv_area_t ca;
            if (lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
            lv_obj_get_coords(c, &ca);
            if (ca.x1 <= a.x2 && ca.x2 >= a.x1 && ca.y1 <= a.y2 && ca.y2 >= a.y1) return false;
        }
    }
    lv_obj_get_coords(lv_obj_get_parent(img), &p);
    lv_display_t *d = lv_obj_get_display(img);
    return a.x1 >= 0 && a.y1 >= 0 && a.x2 < lv_display_get_horizontal_resolution(d) && a.y2 < lv_display_get_vertical_resolution(d)
           && a.x1 >= p.x1 && a.y1 >= p.y1 && a.x2 <= p.x2 && a.y2 <= p.y2;
}

// What LVGL draws over img: its later siblings and its round corners. The direct blit leaves those spots out,
// else they flicker (the blit wipes them, LVGL paints them again a few ms later).
#define HOLES 12
static bool cut(lv_area_t *r, const lv_area_t *a, const lv_area_t *b)
{
    r->x1 = LV_MAX(a->x1, b->x1);
    r->y1 = LV_MAX(a->y1, b->y1);
    r->x2 = LV_MIN(a->x2, b->x2);
    r->y2 = LV_MIN(a->y2, b->y2);
    return r->x1 <= r->x2 && r->y1 <= r->y2;
}
static int holes(lv_obj_t *img, const lv_area_t *a, lv_area_t *h)
{
    int n = 0;
    lv_obj_t *par = lv_obj_get_parent(img);
    bool after = false;
    for (uint32_t i = 0; par && i < lv_obj_get_child_count(par) && n < HOLES - 4; i++) {
        lv_obj_t *c = lv_obj_get_child(par, i);
        if (c == img) { after = true; continue; }
        if (!after || lv_obj_has_flag(c, LV_OBJ_FLAG_HIDDEN)) continue;
        lv_area_t r;
        lv_obj_get_coords(c, &r);
        lv_area_increase(&r, 3, 3);   // anti-aliased edges, shadows
        if (cut(&h[n], &r, a)) n++;
    }
    int32_t rad = lv_obj_get_style_radius(img, 0);
    if (rad > 0) {
        rad += 2;
        lv_area_t k[4] = {
            { a->x1, a->y1, a->x1 + rad, a->y1 + rad }, { a->x2 - rad, a->y1, a->x2, a->y1 + rad },
            { a->x1, a->y2 - rad, a->x1 + rad, a->y2 }, { a->x2 - rad, a->y2 - rad, a->x2, a->y2 },
        };
        for (int i = 0; i < 4; i++)
            if (cut(&h[n], &k[i], a)) n++;
    }
    return n;
}

// out (shown 1:1 at a) into the frame buffer, all but the holes: in bands of rows, each cut where holes are.
static esp_err_t blit_around(const jpg_img_t *out, const lv_area_t *a, const lv_area_t *h, int n)
{
    if (!n) return display_blit(out->px, out->w, out->h, out->stride, a->x1, a->y1, out->w, out->h);
    int32_t ys[2 * HOLES + 2];
    int ny = 0;
    ys[ny++] = a->y1;
    ys[ny++] = a->y2 + 1;
    for (int i = 0; i < n; i++) {
        ys[ny++] = h[i].y1;
        ys[ny++] = h[i].y2 + 1;
    }
    for (int i = 1; i < ny; i++)   // sort
        for (int j = i; j > 0 && ys[j - 1] > ys[j]; j--) { int32_t t = ys[j]; ys[j] = ys[j - 1]; ys[j - 1] = t; }
    for (int b = 0; b + 1 < ny; b++) {
        int32_t y1 = ys[b], y2 = ys[b + 1] - 1;
        if (y2 < y1) continue;
        // the holes in this band, by x
        int32_t hx1[HOLES], hx2[HOLES];
        int m = 0;
        for (int i = 0; i < n; i++)
            if (h[i].y1 <= y1 && h[i].y2 >= y2) { hx1[m] = h[i].x1; hx2[m] = h[i].x2; m++; }
        for (int i = 1; i < m; i++)
            for (int j = i; j > 0 && hx1[j - 1] > hx1[j]; j--) {
                int32_t t = hx1[j]; hx1[j] = hx1[j - 1]; hx1[j - 1] = t;
                t = hx2[j]; hx2[j] = hx2[j - 1]; hx2[j - 1] = t;
            }
        int32_t x = a->x1;
        for (int i = 0; i <= m; i++) {
            int32_t x2 = i < m ? hx1[i] - 1 : a->x2;
            if (x2 >= x) {
                esp_err_t e = display_blit_part(out->px, out->stride, out->h, x - a->x1, y1 - a->y1, x2 - x + 1, y2 - y1 + 1, x, y1);
                if (e != ESP_OK) return e;
            }
            if (i < m && hx2[i] + 1 > x) x = hx2[i] + 1;
        }
    }
    return ESP_OK;
}

static int show_live(wallpic_t *v, lv_obj_t *img, int w, int h);

int wallpic_live(wallpic_t *v, lv_obj_t *img, int w, int h)
{
    if (!take_decode(v)) return 0;
    return show_live(v, img, w, h);
}

int wallpic_live_jpeg(wallpic_t *v, lv_obj_t *img, const uint8_t *jpg, size_t n, int w, int h)
{
    if (jpg_decode(jpg, n, &v->dec) != ESP_OK) return 0;
    return show_live(v, img, w, h);
}

static int show_live(wallpic_t *v, lv_obj_t *img, int w, int h)
{
    if (jpg_scale(&v->dec, &v->out, w, h, false) != ESP_OK) return 0;
    return wallpic_show(v, img, &v->out);
}

int wallpic_show(wallpic_t *v, lv_obj_t *img, const jpg_img_t *out)
{
    // same size as what LVGL shows: only the pixels change, they can go straight to the panel
    bool same = lv_image_get_src(img) == &v->dsc && v->dsc.header.w == out->w && v->dsc.header.h == out->h
                && v->dsc.header.stride == out->stride * 2;
    v->dsc.data = (const uint8_t *)out->px;   // LVGL's own redraws use the newest picture as well
    v->at_us = esp_timer_get_time();
    if (same && direct_ok(img)) {
        lv_area_t a;
        lv_obj_get_coords(img, &a);
        lv_area_t h[HOLES];
        if (blit_around(out, &a, h, holes(img, &a, h)) == ESP_OK) return 2;
    }
    memset(&v->dsc, 0, sizeof(v->dsc));
    v->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    v->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    v->dsc.header.w = out->w;
    v->dsc.header.h = out->h;
    v->dsc.header.stride = out->stride * 2;
    v->dsc.data = (const uint8_t *)out->px;
    v->dsc.data_size = (uint32_t)out->stride * 2 * out->h;
    lv_image_set_src(img, &v->dsc);
    lv_obj_invalidate(img);
    return 1;
}

bool wallpic_update(wallpic_t *v, lv_obj_t *img, int w, int h, bool cover)
{
    if (!take_decode(v)) return false;
    if (jpg_scale(&v->dec, &v->out, w, h, cover) != ESP_OK) return false;
    memset(&v->dsc, 0, sizeof(v->dsc));
    v->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
    v->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
    v->dsc.header.w = v->out.w;
    v->dsc.header.h = v->out.h;
    v->dsc.header.stride = v->out.stride * 2;
    v->dsc.data = (const uint8_t *)v->out.px;
    v->dsc.data_size = (uint32_t)v->out.stride * 2 * v->out.h;
    lv_image_set_src(img, &v->dsc);
    lv_obj_invalidate(img);
    v->at_us = esp_timer_get_time();
    return true;
}

bool wallpic_fresh(const wallpic_t *v, int max_age_ms)
{
    return v->at_us && esp_timer_get_time() - v->at_us < (int64_t)max_age_ms * 1000;
}

void wallpic_free(wallpic_t *v)
{
    jpg_free(&v->dec);
    jpg_free(&v->out);
    free(v->buf);
    memset(v, 0, sizeof(*v));
}
