#pragma once
// The panel's own radio: plays an internet stream (MP3, AAC) by itself, without verpixeld. Shows the stream's
// ICY title. Stops when verpixeld starts sending sound to the panel.
#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

enum { LR_OFF, LR_CONNECTING, LR_PLAYING, LR_ERROR };

esp_err_t lradio_init(void);
void lradio_play(const char *name, const char *url, const char *logo);
void lradio_stop(void);
int lradio_state(void);
bool lradio_active(void);   // connecting or playing
// What plays: station name, its logo address, the stream's title ("Artist - Title"), the error text.
void lradio_info(char *station, size_t scap, char *logo, size_t lcap, char *title, size_t tcap, char *err, size_t ecap);
const char *lradio_url(void);
uint32_t lradio_gen(void);  // changes whenever the info changes
