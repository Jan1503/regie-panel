#pragma once
// What the panel keeps across restarts (NVS namespace "panel"), like PanelSettings.cs on the reTerminal.
#include <stdbool.h>

typedef struct {
    int volume;             // 0..100, the panel's own level (verpixeld's VVOL overrides it in RAM)
    bool muted;
    int screen;             // own screen brightness 5..100 %
    int saver_seconds;      // 0 = never
    char saver_mode[8];     // "auto" (wall, cover for music), "clock", "wall"
    bool saver_spectrum;
    char name[33];          // label in verpixeld's board list; "" = p4-xxxxxx
    char vp_url[96];        // verpixeld's computer by hand ("https://192.168.1.10:5006"); "" = what VAPI says
    char cam_url[96];       // go2rtc by hand; "" = verpixeld's host, port 1984
    char weather_place[48]; // "" = no weather
    float weather_lat, weather_lon;
    bool chime;             // start-up chime
} settings_t;

extern settings_t g_set;

void settings_load(void);
void settings_save(void);           // whole struct; cheap, call after a change (not from the audio path)
const char *settings_name(void);    // g_set.name or the default p4-xxxxxx
