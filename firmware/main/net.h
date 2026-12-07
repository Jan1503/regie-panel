#pragma once
#include "esp_err.h"

esp_err_t net_init(void);
// Current Ethernet IPv4 address, "" while there is none.
const char *net_ip(void);
