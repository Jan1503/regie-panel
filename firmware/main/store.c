// SPIFFS on the "storage" partition (see store.h).
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "store.h"
#include "esp_spiffs.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

static const char *TAG = "store";
static bool s_ok;

void store_init(void)
{
    esp_vfs_spiffs_conf_t c = { .base_path = "/store", .partition_label = "storage", .max_files = 4,
                                .format_if_mount_failed = true };
    esp_err_t err = esp_vfs_spiffs_register(&c);
    s_ok = err == ESP_OK;
    if (!s_ok) ESP_LOGW(TAG, "storage not mounted: %s", esp_err_to_name(err));
}

bool store_write(const char *name, const void *data, size_t len)
{
    if (!s_ok) return false;
    char path[64], tmp[70];
    snprintf(path, sizeof(path), "/store/%s", name);
    snprintf(tmp, sizeof(tmp), "%s.new", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return false;
    bool ok = fwrite(data, 1, len, f) == len;
    ok = fclose(f) == 0 && ok;
    if (ok) {
        remove(path);
        ok = rename(tmp, path) == 0;
    }
    return ok;
}

char *store_read(const char *name, size_t *len)
{
    if (!s_ok) return NULL;
    char path[64];
    snprintf(path, sizeof(path), "/store/%s", name);
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    char *buf = n >= 0 && n < (2 << 20) ? heap_caps_malloc(n + 1, MALLOC_CAP_SPIRAM) : NULL;
    if (buf && fread(buf, 1, n, f) == (size_t)n) {
        buf[n] = 0;
        if (len) *len = n;
    } else {
        free(buf);
        buf = NULL;
    }
    fclose(f);
    return buf;
}
