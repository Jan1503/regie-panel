#pragma once
// The P4's hardware JPEG decoder (baseline JPEG) and the PPA for scaling; shared by the picture cache, the
// wall picture and the cameras. Thread-safe (one decode at a time).
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"

typedef struct {
    uint16_t *px;      // RGB565, little endian (what LVGL draws); 128-byte aligned, PSRAM
    int w, h;          // the picture
    int stride;        // pixels per row in px (the decoder pads to whole blocks)
    size_t cap;        // bytes in px
} jpg_img_t;

esp_err_t jpg_init(void);
// Decodes into out (its buffer is reused when big enough, else replaced).
esp_err_t jpg_decode(const uint8_t *data, size_t len, jpg_img_t *out);
// Scales src into dst at exactly w x h ("cover": cut to fill) or within w x h keeping the shape. dst's buffer
// is reused when big enough. Nearest-neighbour look for small sources is not asked for: the PPA filters.
esp_err_t jpg_scale(const jpg_img_t *src, jpg_img_t *dst, int w, int h, bool cover);
void jpg_free(jpg_img_t *img);
bool jpg_size(const uint8_t *data, size_t len, int *w, int *h);
