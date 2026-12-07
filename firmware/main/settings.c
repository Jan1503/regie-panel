#include <stdio.h>
#include <string.h>
#include "settings.h"
#include "nvs.h"
#include "esp_mac.h"

settings_t g_set;
static char s_default_name[16];

static void defaults(settings_t *s)
{
    memset(s, 0, sizeof(*s));
    s->volume = 70;
    s->screen = 80;
    s->saver_seconds = 30;
    strcpy(s->saver_mode, "auto");
    s->saver_spectrum = true;
    s->chime = true;
}

static void clean(settings_t *s)
{
    if (s->volume < 0 || s->volume > 100) s->volume = 70;
    if (s->screen < 5 || s->screen > 100) s->screen = 80;
    if (s->saver_seconds < 0 || s->saver_seconds > 3600) s->saver_seconds = 30;
    if (strcmp(s->saver_mode, "auto") && strcmp(s->saver_mode, "clock") && strcmp(s->saver_mode, "wall"))
        strcpy(s->saver_mode, "auto");
    s->name[sizeof(s->name) - 1] = 0;
    s->vp_url[sizeof(s->vp_url) - 1] = 0;
    s->cam_url[sizeof(s->cam_url) - 1] = 0;
    s->weather_place[sizeof(s->weather_place) - 1] = 0;
}

void settings_load(void)
{
    defaults(&g_set);
    nvs_handle_t h;
    if (nvs_open("panel", NVS_READONLY, &h) == ESP_OK) {
        settings_t tmp;
        size_t len = sizeof(tmp);
        // A struct of another size (older firmware) is ignored: defaults instead of garbage.
        if (nvs_get_blob(h, "set", &tmp, &len) == ESP_OK && len == sizeof(tmp)) g_set = tmp;
        nvs_close(h);
    }
    clean(&g_set);
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BASE);
    snprintf(s_default_name, sizeof(s_default_name), "p4-%02x%02x%02x", mac[3], mac[4], mac[5]);
}

void settings_save(void)
{
    clean(&g_set);
    nvs_handle_t h;
    if (nvs_open("panel", NVS_READWRITE, &h) != ESP_OK) return;
    nvs_set_blob(h, "set", &g_set, sizeof(g_set));
    nvs_commit(h);
    nvs_close(h);
}

const char *settings_name(void) { return g_set.name[0] ? g_set.name : s_default_name; }
