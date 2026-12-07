#pragma once
// The wall's picture (VJPG from verpixeld) in an lv_image: decoded by the hardware, scaled by the PPA to the
// size asked for. Used by WALL (small) and the screensaver (whole screen). LVGL lock held.
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"
#include "jpg.h"

typedef struct {
    jpg_img_t dec, out;
    lv_image_dsc_t dsc;
    uint8_t *buf;
    size_t cap;
    uint32_t serial;
    int64_t at_us;      // when the last picture came
    int bw, bh;         // size of the last wallpic_blit (other size: black bars are cleared first)
} wallpic_t;

// Shows a newer picture in img when there is one (fits w x h, or fills it with cover). True when it changed.
bool wallpic_update(wallpic_t *v, lv_obj_t *img, int w, int h, bool cover);
// The fast way for the whole screen: the newest picture straight into the frame buffer, fitted into
// UI_W x UI_H (black bars stay LVGL's). True when a new picture went out.
bool wallpic_blit(wallpic_t *v, int screen_w, int screen_h);
// Like wallpic_update, but a picture of the same size goes straight into the frame buffer at img's place when
// nothing covers it (LVGL's image keeps pointing at the same pixels, so a later redraw shows the same).
// 0: nothing new, 1: new picture through LVGL, 2: new picture written directly (redraw what lies on top of it).
int wallpic_live(wallpic_t *v, lv_obj_t *img, int w, int h);
// The same for a JPEG from somewhere else (a camera).
int wallpic_live_jpeg(wallpic_t *v, lv_obj_t *img, const uint8_t *jpg, size_t n, int w, int h);
// An already decoded and scaled picture (it must stay as it is while LVGL may draw it).
int wallpic_show(wallpic_t *v, lv_obj_t *img, const jpg_img_t *out);
bool wallpic_fresh(const wallpic_t *v, int max_age_ms);   // a picture came lately
void wallpic_free(wallpic_t *v);
