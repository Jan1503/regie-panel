#pragma once
// Icons the fonts do not have (star, radio, camera, LED wall, weather, home), drawn once per size at run time from
// signed distance shapes into ARGB8888 pictures (anti-aliased, kept in PSRAM).
#include <stdbool.h>
#include "lvgl.h"

typedef enum {
    IC_STAR, IC_STAR_O, IC_HEART, IC_RADIO, IC_CAMERA, IC_WALL, IC_QUEUE,
    IC_W_SUN, IC_W_MOON, IC_W_PARTLY, IC_W_PARTLY_N, IC_W_CLOUD, IC_W_FOG, IC_W_DRIZZLE, IC_W_RAIN, IC_W_SNOW,
    IC_W_THUNDER,
    IC_HOME, IC_BULB, IC_PLUG, IC_BLIND, IC_THERMO, IC_LOCK, IC_FAN, IC_SPARKLE, IC_BELL, IC_FLAME,
    IC_COUNT
} icon_id_t;

// White icons (recolour with image_recolor) except the weather ones, which have their colours.
const lv_image_dsc_t *icon(icon_id_t id, int size);
// WMO weather code (open-meteo) to an icon; night swaps the sun for the moon.
icon_id_t icon_weather(int code, bool day);
const char *weather_text(int code);   // short English text
