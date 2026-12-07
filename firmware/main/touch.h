#pragma once
#include "esp_err.h"
#include "lvgl.h"

esp_err_t touch_init(lv_display_t *disp);   // GT911 as LVGL pointer input
