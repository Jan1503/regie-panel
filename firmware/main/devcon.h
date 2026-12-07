#pragma once
#include "lvgl.h"

// Serial developer console on UART0: screenshots and virtual touches (see devcon.c).
void devcon_init(lv_display_t *disp);
