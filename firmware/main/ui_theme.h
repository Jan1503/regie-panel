#pragma once
// Look of the panel: colours of verpixeld's web UI (dark, cyan to violet), Montserrat with umlauts (tiny_ttf),
// LVGL's symbols as fallback, own icons (icons.c) and small widget makers.
#include <stdbool.h>
#include "lvgl.h"

#define C_BG      0x0b0d12
#define C_RAIL    0x080a0e
#define C_CARD    0x151923
#define C_CARD2   0x1b2030
#define C_BTN     0x1f2533
#define C_LINE    0x262d3d
#define C_ACCENT  0x12a4d9
#define C_ACCENT2 0x7a4bd9
#define C_TEXT    0xe8ecf3
#define C_MUTED   0x8a93a6
#define C_WARN    0xe0a030
#define C_BAD     0xe05555
#define C_GOOD    0x3cc47c

#define UI_W      1280
#define UI_H      800
#define RAIL_W    112
#define TOP_H     64
#define MINI_H    96
#define PAGE_W    (UI_W - RAIL_W)
#define PAGE_H    (UI_H - TOP_H - MINI_H)
#define PAGE_H_FULL (UI_H - TOP_H)
#define PAD       20

extern const lv_font_t *F_TINY;    // 15 (tile meta)
extern const lv_font_t *F_TILE;    // 17 bold (tile names)
extern const lv_font_t *F_SMALL;   // 18
extern const lv_font_t *F_BODY;    // 22
extern const lv_font_t *F_BODYB;   // 22 bold
extern const lv_font_t *F_TITLE;   // 28 bold
extern const lv_font_t *F_H1;      // 40 bold
extern const lv_font_t *F_BIG;     // 64 bold
extern const lv_font_t *F_CLOCK;   // 200 bold (screensaver)
extern const lv_font_t *F_ICON;    // symbols 28
extern const lv_font_t *F_ICON_L;  // symbols 40

void theme_init(void);

// Widgets (parent, then what they show). cb gets user data ud.
lv_obj_t *ui_box(lv_obj_t *p);                                   // transparent container, no scroll
lv_obj_t *ui_card(lv_obj_t *p);                                  // rounded panel
lv_obj_t *ui_label(lv_obj_t *p, const lv_font_t *f, uint32_t color, const char *txt);
// One line, cut with dots when too wide (dots alone keep wrapping while the height follows the text).
void ui_dots(lv_obj_t *l);
lv_obj_t *ui_btn(lv_obj_t *p, const char *sym, const char *txt, lv_event_cb_t cb, void *ud);   // pill
lv_obj_t *ui_icon_btn(lv_obj_t *p, const char *sym, int size, lv_event_cb_t cb, void *ud);      // round
lv_obj_t *ui_img_btn(lv_obj_t *p, const lv_image_dsc_t *icon, int size, lv_event_cb_t cb, void *ud);
lv_obj_t *ui_chip(lv_obj_t *p, const char *txt, lv_event_cb_t cb, void *ud);                     // toggle look
void ui_on(lv_obj_t *chip, bool on);                              // chip / pill "on" (gradient)
bool ui_is_on(lv_obj_t *chip);
void ui_text(lv_obj_t *btn, const char *txt);                     // label of a pill or chip
lv_obj_t *ui_slider(lv_obj_t *p, int w, int min, int max, lv_event_cb_t cb, void *ud);
lv_obj_t *ui_flex(lv_obj_t *p, lv_flex_flow_t flow, int gap);    // transparent flex container, size content
lv_obj_t *ui_scroll(lv_obj_t *p, lv_flex_flow_t flow, int gap);  // scrolling flex container (fill parent)
lv_obj_t *ui_empty(lv_obj_t *p, const char *txt);                 // grey hint in a list
lv_obj_t *ui_pic(lv_obj_t *p, int w, int h, const lv_image_dsc_t *placeholder);  // picture frame (img inside)
lv_obj_t *ui_pic_img(lv_obj_t *frame);                            // the lv_image of a ui_pic
void ui_gradient(lv_obj_t *o);                                    // cyan -> violet background
void ui_marquee(lv_obj_t *label, int width);                      // one line, scrolls when too long
// A card with a picture on top (img.c fetches src at w x pic_h) and one or two lines under it.
lv_obj_t *ui_tile(lv_obj_t *p, int w, int pic_h, const char *title, const char *meta, const char *src, int img_flags,
                  const lv_image_dsc_t *ph_icon, const char *ph_sym, lv_event_cb_t cb, void *ud);
lv_obj_t *ui_grid(lv_obj_t *p, int w, int h);                     // wrapping, scrolling tile area
// Tile names that do not fit run, one tile after the other (all at once kept LVGL redrawing every visible tile).
// Call ui_ticker_step every few seconds; ui_ticker_reset before the grid's tiles go.
typedef struct { lv_obj_t *grid, *lbl; int i; } ui_ticker_t;
void ui_ticker_step(ui_ticker_t *t);
void ui_ticker_reset(ui_ticker_t *t);
// A spectrum (SPEC_BANDS bars from the bottom, gradient, optional falling caps) drawn by one object;
// min_h: a bar at level 0, top: room kept above the highest bar.
lv_obj_t *ui_spectrum(lv_obj_t *p, int w, int h, int gap, int radius, int min_h, int top, lv_opa_t opa, bool caps);
void ui_spectrum_set(lv_obj_t *o, const uint8_t *levels);   // SPEC_BANDS levels 0..255
// A full-width list row: symbol, title, grey meta on the right.
lv_obj_t *ui_row_btn(lv_obj_t *p, const char *sym, const char *title, const char *meta, lv_event_cb_t cb, void *ud);
lv_obj_t *ui_section(lv_obj_t *p, const char *txt);               // small accent heading in a list
