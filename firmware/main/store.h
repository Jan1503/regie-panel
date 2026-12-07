#pragma once
// Small files in the "storage" partition (SPIFFS): the panel's copy of the station list and the like.
#include <stddef.h>
#include <stdbool.h>

void store_init(void);
bool store_write(const char *name, const void *data, size_t len);
char *store_read(const char *name, size_t *len);   // NUL-terminated, PSRAM; free() it. NULL when missing.
