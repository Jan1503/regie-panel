#pragma once
// One camera as an MJPEG stream (verpixeld's /api/cams/mjpeg), read, decoded and scaled by its own task on
// core 0; the UI takes the newest finished picture. One request for the whole time instead of one per picture
// (go2rtc's frame.jpeg waits for the next key frame).
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#include "jpg.h"

// Replaces a running stream; its pictures come decoded and fitted into w x h.
void camstream_start(const char *url, int w, int h);
void camstream_stop(void);
// The newest picture when it is newer than *serial, else NULL. It stays untouched until the next take
// (LVGL may draw it meanwhile).
const jpg_img_t *camstream_take(uint32_t *serial);
// No picture for this long (or never): ms, 0 while pictures come.
int camstream_stalled_ms(void);
