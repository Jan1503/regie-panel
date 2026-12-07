#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lvgl.h"

esp_err_t display_init(void);          // panel + LVGL (landscape 1280x800); take lvgl_port_lock() before touching widgets
esp_err_t display_backlight(int percent);
lv_display_t *display_lv(void);
bool display_flipped(void);            // landscape turned by 180 degrees (saved in NVS "ui"/"flip")
void display_set_flipped(bool flipped);  // call with the LVGL lock held
void display_touch_map(uint16_t *x, uint16_t *y);  // panel (portrait) touch -> UI (landscape) coordinates
const uint16_t *display_fb(int which);
// While held, LVGL's flushes are dropped and the frame buffer belongs to display_blit (screen cleared to black on
// hold, LVGL repaints everything on release). LVGL lock held.
void display_hold(bool on);
esp_err_t display_clear(void);
// Scales an RGB565 picture (w x h, stride pixels per row) to dw x dh at dx,dy of the landscape UI and writes it
// straight into the panel's frame buffer (PPA, turned like the UI). LVGL lock held; LVGL does not know about it.
esp_err_t display_blit(const uint16_t *px, int w, int h, int stride, int dx, int dy, int dw, int dh);  // the panel's portrait RGB565 frame buffer (dev console)
// Unscaled: the block bw x bh at bx,by of a picture (stride x ph pixels) to dx,dy of the UI.
esp_err_t display_blit_part(const uint16_t *px, int stride, int ph, int bx, int by, int bw, int bh, int dx, int dy);
