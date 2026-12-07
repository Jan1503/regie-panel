#pragma once
// Pictures for lv_image objects: through verpixeld's /api/image (any picture becomes a baseline JPEG of the
// size asked for), or a JPEG address taken as it is (cameras). Decoded by the hardware, kept in a PSRAM cache,
// shown when ready. Call with the LVGL lock held; the image object may be deleted at any time.
#include <stdbool.h>
#include "lvgl.h"

enum {
    IMG_COVER  = 1,   // fill w x h (cut), else fit inside
    IMG_DIRECT = 2,   // src is a JPEG address: fetched as it is, scaled here
    IMG_FRESH  = 4,   // fetch again even when cached (the old picture stays until the new one is there)
};

void img_init(void);
// Shows src in img at w x h. src: "http(s)://…", a path on verpixeld ("/api/media/cover?path=…"), a data URI, or
// "@current" (what plays now). NULL or "" clears the picture.
void img_set(lv_obj_t *img, const char *src, int w, int h, int flags);
size_t img_cache_bytes(void);
bool img_busy(lv_obj_t *img);    // its picture is being fetched (live cameras ask for the next frame when not)
bool img_ready(lv_obj_t *img);   // it shows a picture
