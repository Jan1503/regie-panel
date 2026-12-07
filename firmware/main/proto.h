#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#define PROTO_PORT     7779
#define PROTO_PIC_PORT 7780
#define PROTO_WEB_PORT 5000

esp_err_t proto_init(void);                 // after the network stack is up
bool proto_send_key(int key, uint16_t arg, uint8_t gen);   // false while verpixeld is unknown
const char *proto_peer(void);               // verpixeld's address ("" until the first VPLY)
uint32_t proto_senders(void);               // how often the sound's sender changed
