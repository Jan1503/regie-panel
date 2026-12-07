#pragma once
#include "esp_err.h"

#define STATUS_VERSION "p4-0.2.0"

esp_err_t status_init(void);
const char *status_ip(void);    // Ethernet when it has an address, else Wi-Fi
// WALL shows the live picture: "wall":1 in /status for 2 s, so verpixeld sends the picture even while music or
// radio play (then it otherwise keeps it home and the screensaver shows the cover). Call it on every tick.
void status_note_wall(void);
