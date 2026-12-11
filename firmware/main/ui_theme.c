// Fonts, styles and widget makers (see ui_theme.h).
#include <string.h>
#include "ui_theme.h"
#include "spectrum.h"
#include "esp_log.h"

extern const uint8_t font_reg_start[] asm("_binary_Montserrat_Regular_ttf_start");
extern const uint8_t font_reg_end[] asm("_binary_Montserrat_Regular_ttf_end");
extern const uint8_t font_bold_start[] asm("_binary_Montserrat_Bold_ttf_start");
extern const uint8_t font_bold_end[] asm("_binary_Montserrat_Bold_ttf_end");

const lv_font_t *F_TINY, *F_TILE, *F_SMALL, *F_BODY, *F_BODYB, *F_TITLE, *F_H1, *F_BIG, *F_CLOCK, *F_ICON, *F_ICON_L;

static lv_style_t st_card, st_btn, st_btn_pr, st_chip, st_on, st_box, st_slider_main, st_slider_ind, st_slider_knob;

static const lv_font_t *ttf(bool bold, int size, const lv_font_t *fallback, int cache)
{
    const uint8_t *s = bold ? font_bold_start : font_reg_start;
    const uint8_t *e = bold ? font_bold_end : font_reg_end;
    lv_font_t *f = lv_tiny_ttf_create_data_ex(s, e - s, size, LV_FONT_KERNING_NORMAL, cache);
    if (!f) {
        ESP_LOGE("theme", "font %d failed", size);
        return fallback;
    }
    f->fallback = fallback;
    return f;
}

void theme_init(void)
{
    F_TINY = ttf(false, 15, &lv_font_montserrat_14, 120);
    F_TILE = ttf(true, 17, &lv_font_montserrat_16, 160);
    F_SMALL = ttf(false, 18, &lv_font_montserrat_16, 160);
    F_BODY = ttf(false, 22, &lv_font_montserrat_20, 200);
    F_BODYB = ttf(true, 22, &lv_font_montserrat_20, 160);
    F_TITLE = ttf(true, 28, &lv_font_montserrat_28, 160);
    F_H1 = ttf(true, 40, &lv_font_montserrat_40, 120);
    F_BIG = ttf(true, 64, &lv_font_montserrat_48, 48);
    F_CLOCK = ttf(true, 200, &lv_font_montserrat_48, 16);
    F_ICON = &lv_font_montserrat_28;
    F_ICON_L = &lv_font_montserrat_40;

    lv_style_init(&st_box);
    lv_style_set_bg_opa(&st_box, LV_OPA_TRANSP);
    lv_style_set_border_width(&st_box, 0);
    lv_style_set_pad_all(&st_box, 0);
    lv_style_set_radius(&st_box, 0);
    lv_style_set_outline_width(&st_box, 0);
    lv_style_set_shadow_width(&st_box, 0);

    lv_style_init(&st_card);
    lv_style_set_bg_color(&st_card, lv_color_hex(C_CARD));
    lv_style_set_bg_opa(&st_card, LV_OPA_COVER);
    lv_style_set_radius(&st_card, 18);
    lv_style_set_border_width(&st_card, 1);
    lv_style_set_border_color(&st_card, lv_color_hex(C_LINE));
    lv_style_set_pad_all(&st_card, 16);
    lv_style_set_text_color(&st_card, lv_color_hex(C_TEXT));

    lv_style_init(&st_btn);
    lv_style_set_bg_color(&st_btn, lv_color_hex(C_BTN));
    lv_style_set_bg_opa(&st_btn, LV_OPA_COVER);
    lv_style_set_radius(&st_btn, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&st_btn, 0);
    lv_style_set_shadow_width(&st_btn, 0);
    lv_style_set_pad_hor(&st_btn, 22);
    lv_style_set_pad_ver(&st_btn, 12);
    lv_style_set_text_color(&st_btn, lv_color_hex(C_TEXT));
    lv_style_set_text_font(&st_btn, F_BODY);

    lv_style_init(&st_btn_pr);
    lv_style_set_bg_color(&st_btn_pr, lv_color_hex(0x2c3446));
    lv_style_set_transform_scale(&st_btn_pr, 245);

    lv_style_init(&st_chip);
    lv_style_set_bg_color(&st_chip, lv_color_hex(C_BTN));
    lv_style_set_bg_opa(&st_chip, LV_OPA_COVER);
    lv_style_set_radius(&st_chip, LV_RADIUS_CIRCLE);
    lv_style_set_border_width(&st_chip, 1);
    lv_style_set_border_color(&st_chip, lv_color_hex(C_LINE));
    lv_style_set_pad_hor(&st_chip, 18);
    lv_style_set_pad_ver(&st_chip, 10);
    lv_style_set_text_font(&st_chip, F_SMALL);
    lv_style_set_text_color(&st_chip, lv_color_hex(C_TEXT));

    lv_style_init(&st_on);
    lv_style_set_bg_color(&st_on, lv_color_hex(C_ACCENT));
    lv_style_set_bg_grad_color(&st_on, lv_color_hex(C_ACCENT2));
    lv_style_set_bg_grad_dir(&st_on, LV_GRAD_DIR_HOR);
    lv_style_set_border_width(&st_on, 0);
    lv_style_set_text_color(&st_on, lv_color_white());

    lv_style_init(&st_slider_main);
    lv_style_set_bg_color(&st_slider_main, lv_color_hex(C_BTN));
    lv_style_set_bg_opa(&st_slider_main, LV_OPA_COVER);
    lv_style_set_radius(&st_slider_main, LV_RADIUS_CIRCLE);
    lv_style_init(&st_slider_ind);
    lv_style_set_bg_color(&st_slider_ind, lv_color_hex(C_ACCENT));
    lv_style_set_bg_grad_color(&st_slider_ind, lv_color_hex(C_ACCENT2));
    lv_style_set_bg_grad_dir(&st_slider_ind, LV_GRAD_DIR_HOR);
    lv_style_set_bg_opa(&st_slider_ind, LV_OPA_COVER);
    lv_style_set_radius(&st_slider_ind, LV_RADIUS_CIRCLE);
    lv_style_init(&st_slider_knob);
    lv_style_set_bg_color(&st_slider_knob, lv_color_white());
    lv_style_set_bg_opa(&st_slider_knob, LV_OPA_COVER);
    lv_style_set_pad_all(&st_slider_knob, 8);
    lv_style_set_shadow_width(&st_slider_knob, 0);
    lv_style_set_radius(&st_slider_knob, LV_RADIUS_CIRCLE);

    lv_obj_t *scr = lv_screen_active();
    lv_obj_set_style_bg_color(scr, lv_color_hex(C_BG), 0);
    lv_obj_set_style_text_color(scr, lv_color_hex(C_TEXT), 0);
    lv_obj_set_style_text_font(scr, F_BODY, 0);
}

lv_obj_t *ui_box(lv_obj_t *p)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &st_box, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

lv_obj_t *ui_card(lv_obj_t *p)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_add_style(o, &st_card, 0);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_clickable(o, false);
    return o;
}

lv_obj_t *ui_label(lv_obj_t *p, const lv_font_t *f, uint32_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(p);
    if (f) lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, txt ? txt : "");
    return l;
}

void ui_dots(lv_obj_t *l)
{
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_max_height(l, lv_font_get_line_height(lv_obj_get_style_text_font(l, LV_PART_MAIN)), 0);
}

static void add_btn_styles(lv_obj_t *b, lv_style_t *base)
{
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, base, 0);
    lv_obj_add_style(b, &st_btn_pr, LV_STATE_PRESSED);
    lv_obj_add_style(b, &st_on, LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_text_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_image_opa(b, LV_OPA_40, LV_STATE_DISABLED);
    lv_obj_set_style_transform_pivot_x(b, LV_PCT(50), 0);
    lv_obj_set_style_transform_pivot_y(b, LV_PCT(50), 0);
}

lv_obj_t *ui_btn(lv_obj_t *p, const char *sym, const char *txt, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    add_btn_styles(b, &st_btn);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 10, 0);
    if (sym) {
        lv_obj_t *i = lv_label_create(b);
        lv_obj_set_style_text_font(i, &lv_font_montserrat_20, 0);
        lv_label_set_text(i, sym);
    }
    if (txt) {
        lv_obj_t *l = lv_label_create(b);
        lv_label_set_text(l, txt);
        lv_obj_set_name(l, "txt");
    }
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

lv_obj_t *ui_icon_btn(lv_obj_t *p, const char *sym, int size, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    add_btn_styles(b, &st_btn);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_size(b, size, size);
    lv_obj_t *i = lv_label_create(b);
    lv_obj_set_style_text_font(i, size >= 88 ? &lv_font_montserrat_40 : size >= 64 ? &lv_font_montserrat_28
                                  : &lv_font_montserrat_20, 0);
    lv_label_set_text(i, sym);
    lv_obj_center(i);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

lv_obj_t *ui_img_btn(lv_obj_t *p, const lv_image_dsc_t *ic, int size, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    add_btn_styles(b, &st_btn);
    lv_obj_set_style_pad_all(b, 0, 0);
    lv_obj_set_size(b, size, size);
    lv_obj_t *i = lv_image_create(b);
    lv_image_set_src(i, ic);
    lv_obj_center(i);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

lv_obj_t *ui_chip(lv_obj_t *p, const char *txt, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    add_btn_styles(b, &st_chip);
    lv_obj_set_size(b, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_name(l, "txt");
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

void ui_on(lv_obj_t *b, bool on) { lv_obj_set_state(b, LV_STATE_CHECKED, on); }
bool ui_is_on(lv_obj_t *b) { return lv_obj_has_state(b, LV_STATE_CHECKED); }

void ui_text(lv_obj_t *b, const char *txt)
{
    lv_obj_t *l = lv_obj_get_child_by_name(b, "txt");
    if (l && strcmp(lv_label_get_text(l), txt)) lv_label_set_text(l, txt);
}

lv_obj_t *ui_slider(lv_obj_t *p, int w, int min, int max, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *s = lv_slider_create(p);
    lv_obj_remove_style_all(s);
    lv_obj_add_style(s, &st_slider_main, LV_PART_MAIN);
    lv_obj_add_style(s, &st_slider_ind, LV_PART_INDICATOR);
    lv_obj_add_style(s, &st_slider_knob, LV_PART_KNOB);
    lv_obj_set_size(s, w, 10);
    lv_obj_set_ext_click_area(s, 22);
    lv_slider_set_range(s, min, max);
    if (cb) lv_obj_add_event_cb(s, cb, LV_EVENT_ALL, ud);
    return s;
}

lv_obj_t *ui_flex(lv_obj_t *p, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = ui_box(p);
    lv_obj_set_size(o, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, 0);
    lv_obj_set_style_pad_column(o, gap, 0);
    return o;
}

lv_obj_t *ui_scroll(lv_obj_t *p, lv_flex_flow_t flow, int gap)
{
    lv_obj_t *o = ui_box(p);
    lv_obj_set_scrollable(o, true);
    lv_obj_set_scroll_dir(o, (flow == LV_FLEX_FLOW_ROW) ? LV_DIR_HOR : LV_DIR_VER);
    lv_obj_set_scrollbar_mode(o, LV_SCROLLBAR_MODE_ACTIVE);
    lv_obj_set_style_bg_color(o, lv_color_hex(C_MUTED), LV_PART_SCROLLBAR);
    lv_obj_set_style_bg_opa(o, LV_OPA_50, LV_PART_SCROLLBAR);
    lv_obj_set_style_width(o, 4, LV_PART_SCROLLBAR);
    lv_obj_set_style_radius(o, 2, LV_PART_SCROLLBAR);
    lv_obj_set_flex_flow(o, flow);
    lv_obj_set_style_pad_row(o, gap, 0);
    lv_obj_set_style_pad_column(o, gap, 0);
    return o;
}

lv_obj_t *ui_empty(lv_obj_t *p, const char *txt)
{
    lv_obj_t *l = ui_label(p, F_BODY, C_MUTED, txt);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_pad_all(l, 24, 0);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    return l;
}

// The picture's round corners come from the image itself (cheap), not from clip_corner on the frame (LVGL then
// draws the whole frame into a layer of its own first: that made scrolling through tiles slow).
static void pic_radius_cb(lv_event_t *e)
{
    lv_obj_t *f = lv_event_get_target(e);
    lv_obj_t *i = ui_pic_img(f);
    if (i) lv_obj_set_style_radius(i, lv_obj_get_style_radius(f, 0), 0);
}

lv_obj_t *ui_pic(lv_obj_t *p, int w, int h, const lv_image_dsc_t *placeholder)
{
    lv_obj_t *f = ui_box(p);
    lv_obj_set_size(f, w, h);
    lv_obj_set_style_bg_color(f, lv_color_hex(C_CARD2), 0);
    lv_obj_set_style_bg_opa(f, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(f, 14, 0);
    lv_obj_set_name(f, "frame");   // img.c drops its background once a picture fills it
    if (placeholder) {
        lv_obj_t *ph = lv_image_create(f);
        lv_image_set_src(ph, placeholder);
        lv_obj_set_style_image_recolor(ph, lv_color_hex(C_MUTED), 0);
        lv_obj_set_style_image_recolor_opa(ph, LV_OPA_COVER, 0);
        lv_obj_set_style_image_opa(ph, LV_OPA_50, 0);
        lv_obj_center(ph);
    }
    lv_obj_t *i = lv_image_create(f);
    lv_obj_set_size(i, w, h);
    lv_image_set_inner_align(i, LV_IMAGE_ALIGN_CENTER);
    lv_obj_center(i);
    lv_obj_set_name(i, "pic");
    lv_obj_set_style_radius(i, 14, 0);
    lv_obj_add_event_cb(f, pic_radius_cb, LV_EVENT_STYLE_CHANGED, NULL);
    return f;
}

lv_obj_t *ui_pic_img(lv_obj_t *frame) { return lv_obj_get_child_by_name(frame, "pic"); }

void ui_gradient(lv_obj_t *o)
{
    lv_obj_set_style_bg_color(o, lv_color_hex(C_ACCENT), 0);
    lv_obj_set_style_bg_grad_color(o, lv_color_hex(C_ACCENT2), 0);
    lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_HOR, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
}

void ui_marquee(lv_obj_t *l, int width)
{
    lv_obj_set_width(l, width);
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
}

// ---- tiles --------------------------------------------------------------------------------------

#include "img.h"

lv_obj_t *ui_tile(lv_obj_t *p, int w, int pic_h, const char *title, const char *meta, const char *src, int flags,
                  const lv_image_dsc_t *ph_icon, const char *ph_sym, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *t = lv_button_create(p);
    lv_obj_remove_style_all(t);
    lv_obj_add_style(t, &st_card, 0);
    lv_obj_set_style_pad_all(t, 0, 0);
    lv_obj_set_style_bg_color(t, lv_color_hex(C_BTN), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(t, lv_color_hex(C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(t, 3, LV_STATE_CHECKED);
    lv_obj_set_size(t, w, pic_h + (meta ? 62 : 42));
    lv_obj_t *f = ui_pic(t, w, pic_h, ph_icon);   // same round corners as the card
    if (ph_sym) {
        lv_obj_t *l = lv_label_create(f);
        lv_obj_set_style_text_font(l, &lv_font_montserrat_40, 0);
        lv_obj_set_style_text_color(l, lv_color_hex(C_LINE), 0);
        lv_label_set_text(l, ph_sym);
        lv_obj_center(l);
        lv_obj_move_background(l);
    }
    if (src && src[0]) img_set(ui_pic_img(f), src, w, pic_h, flags);
    lv_obj_t *n = ui_label(t, F_TILE, C_TEXT, title);
    lv_obj_set_width(n, w - 24);
    // one line, cut with "...": running text kept LVGL redrawing all visible tiles all the time
    ui_dots(n);
    lv_obj_set_height(n, lv_font_get_line_height(F_TILE));
    lv_obj_set_pos(n, 12, pic_h + 10);
    lv_obj_set_name(n, "title");
    if (meta) {
        lv_obj_t *m = ui_label(t, F_TINY, C_MUTED, meta);
        lv_obj_set_width(m, w - 24);
        ui_dots(m);
        lv_obj_set_height(m, lv_font_get_line_height(F_TINY));
        lv_obj_set_pos(m, 12, pic_h + 34);
        lv_obj_set_name(m, "meta");
    }
    if (cb) lv_obj_add_event_cb(t, cb, LV_EVENT_CLICKED, ud);
    return t;
}

static lv_obj_t *tile_title(lv_obj_t *t)
{
    for (uint32_t i = 0; i < lv_obj_get_child_count(t); i++) {
        lv_obj_t *c = lv_obj_get_child(t, i);
        const char *nm = lv_obj_get_name(c);
        if (nm && !strcmp(nm, "title")) return c;
    }
    return NULL;
}

// The running label went with its tile. lv_obj_is_valid() is no help for a deleted one: in LVGL 9.6 it walks up
// the parents of the freed object, which crashed the panel.
static void ticker_gone(lv_event_t *e)
{
    ui_ticker_t *t = lv_event_get_user_data(e);
    if (t->lbl == lv_event_get_target_obj(e)) t->lbl = NULL;
}

static void ticker_stop(ui_ticker_t *t)
{
    if (!t->lbl) return;
    lv_obj_remove_event_cb_with_user_data(t->lbl, ticker_gone, t);
    lv_label_set_long_mode(t->lbl, LV_LABEL_LONG_MODE_DOTS);
    t->lbl = NULL;
}

void ui_ticker_reset(ui_ticker_t *t)
{
    ticker_stop(t);
    t->i = -1;
}

// A label runs only when its text is wider than it (LVGL starts no animation otherwise).
void ui_ticker_step(ui_ticker_t *t)
{
    ticker_stop(t);
    if (!t->grid || lv_obj_is_hidden(t->grid)) return;
    int n = (int)lv_obj_get_child_count(t->grid);
    lv_area_t g;
    lv_obj_get_coords(t->grid, &g);
    for (int k = 1; k <= n; k++) {
        int i = ((t->i < 0 ? -1 : t->i) + k + n) % n;
        lv_obj_t *tile = lv_obj_get_child(t->grid, i);
        lv_obj_t *l = tile_title(tile);
        if (!l) continue;
        lv_area_t a;
        lv_obj_get_coords(tile, &a);
        if (a.y1 < g.y1 || a.y2 > g.y2) continue;   // not (wholly) on screen
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_SCROLL_CIRCULAR);
        lv_obj_update_layout(l);   // LVGL 9.6 sets the label up (and starts its animation) only then
        if (lv_anim_get(l, NULL)) {
            t->lbl = l;
            t->i = i;
            lv_obj_add_event_cb(l, ticker_gone, LV_EVENT_DELETE, t);
            return;
        }
        lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    }
}

lv_obj_t *ui_grid(lv_obj_t *p, int w, int h)
{
    lv_obj_t *g = ui_scroll(p, LV_FLEX_FLOW_ROW_WRAP, 18);
    lv_obj_set_size(g, w, h);
    lv_obj_set_style_pad_bottom(g, 24, 0);
    return g;
}

lv_obj_t *ui_row_btn(lv_obj_t *p, const char *sym, const char *title, const char *meta, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(p);
    lv_obj_remove_style_all(b);
    lv_obj_add_style(b, &st_card, 0);
    lv_obj_set_style_radius(b, 14, 0);
    lv_obj_set_style_pad_ver(b, 14, 0);
    lv_obj_set_style_pad_hor(b, 18, 0);
    lv_obj_set_style_bg_color(b, lv_color_hex(C_BTN), LV_STATE_PRESSED);
    lv_obj_set_style_border_color(b, lv_color_hex(C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_border_width(b, 2, LV_STATE_CHECKED);
    lv_obj_set_width(b, LV_PCT(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(b, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(b, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(b, 16, 0);
    if (sym) {
        lv_obj_t *i = ui_label(b, &lv_font_montserrat_24, C_ACCENT, sym);
        lv_obj_set_width(i, 30);
    }
    lv_obj_t *n = ui_label(b, F_BODY, C_TEXT, title);
    ui_dots(n);
    lv_obj_set_flex_grow(n, 1);
    lv_obj_set_name(n, "title");
    if (meta && meta[0]) {
        lv_obj_t *m = ui_label(b, F_SMALL, C_MUTED, meta);
        lv_obj_set_style_max_width(m, 360, 0);
        ui_dots(m);
    }
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

lv_obj_t *ui_section(lv_obj_t *p, const char *txt)
{
    lv_obj_t *l = ui_label(p, F_SMALL, C_ACCENT, txt);
    lv_obj_set_style_pad_top(l, 8, 0);
    return l;
}

// ---- spectrum -----------------------------------------------------------------------------------
// One object that draws all bands itself. Bars as objects of their own made LVGL redraw the whole screen
// 25 times a second: 28 bars and 28 caps moving are more than its 32 remembered areas.
typedef struct {
    uint8_t lv[SPEC_BANDS];
    float cap[SPEC_BANDS];
    int gap, radius, min_h, top;
    lv_opa_t opa;
    bool caps;
} spec_t;

static void spec_draw_cb(lv_event_t *e)
{
    lv_obj_t *o = lv_event_get_target(e);
    spec_t *s = lv_obj_get_user_data(o);
    if (!s) return;
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_area_t c;
    lv_obj_get_coords(o, &c);
    const int w = lv_area_get_width(&c), h = lv_area_get_height(&c);
    const int bw = (w - s->gap * (SPEC_BANDS - 1)) / SPEC_BANDS;
    lv_draw_rect_dsc_t bar;
    lv_draw_rect_dsc_init(&bar);
    bar.radius = s->radius;
    bar.bg_opa = s->opa;
    bar.bg_color = lv_color_hex(C_ACCENT2);
    bar.bg_grad.dir = LV_GRAD_DIR_VER;
    bar.bg_grad.stops_count = 2;
    bar.bg_grad.stops[0].color = lv_color_hex(C_ACCENT2);
    bar.bg_grad.stops[0].frac = 0;
    bar.bg_grad.stops[0].opa = LV_OPA_COVER;
    bar.bg_grad.stops[1].color = lv_color_hex(C_ACCENT);
    bar.bg_grad.stops[1].frac = 255;
    bar.bg_grad.stops[1].opa = LV_OPA_COVER;
    lv_draw_rect_dsc_t cap;
    lv_draw_rect_dsc_init(&cap);
    cap.radius = 2;
    cap.bg_opa = LV_OPA_80;
    cap.bg_color = lv_color_hex(C_TEXT);
    for (int i = 0; i < SPEC_BANDS; i++) {
        int bh = s->min_h + s->lv[i] * (h - s->top - s->min_h) / 255;
        lv_area_t a = { c.x1 + i * (bw + s->gap), c.y2 + 1 - bh, c.x1 + i * (bw + s->gap) + bw - 1, c.y2 };
        lv_draw_rect(layer, &bar, &a);
        if (s->caps) {
            int y = c.y2 + 1 - (int)s->cap[i];
            lv_area_t k = { a.x1, y, a.x2, y + 2 };
            lv_draw_rect(layer, &cap, &k);
        }
    }
}

static void spec_free_cb(lv_event_t *e) { lv_free(lv_obj_get_user_data(lv_event_get_target(e))); }

lv_obj_t *ui_spectrum(lv_obj_t *p, int w, int h, int gap, int radius, int min_h, int top, lv_opa_t opa, bool caps)
{
    lv_obj_t *o = ui_box(p);
    lv_obj_set_size(o, w, h);
    spec_t *s = lv_malloc_zeroed(sizeof(spec_t));
    if (s) {
        s->gap = gap;
        s->radius = radius;
        s->min_h = min_h;
        s->top = top;
        s->opa = opa;
        s->caps = caps;
        for (int i = 0; i < SPEC_BANDS; i++) s->cap[i] = min_h + 4;
    }
    lv_obj_set_user_data(o, s);
    lv_obj_add_event_cb(o, spec_draw_cb, LV_EVENT_DRAW_MAIN, NULL);
    lv_obj_add_event_cb(o, spec_free_cb, LV_EVENT_DELETE, NULL);
    return o;
}

void ui_spectrum_set(lv_obj_t *o, const uint8_t *lv)
{
    spec_t *s = lv_obj_get_user_data(o);
    if (!s) return;
    const int h = lv_obj_get_height(o);
    bool same = !memcmp(s->lv, lv, SPEC_BANDS);
    memcpy(s->lv, lv, SPEC_BANDS);
    for (int i = 0; i < SPEC_BANDS && s->caps; i++) {
        int bh = s->min_h + lv[i] * (h - s->top - s->min_h) / 255;
        float before = s->cap[i];
        if (bh + 4 > s->cap[i]) s->cap[i] = bh + 4;
        else s->cap[i] -= 2.2f;
        if (s->cap[i] < s->min_h + 4) s->cap[i] = s->min_h + 4;
        if ((int)before != (int)s->cap[i]) same = false;
    }
    if (!same) lv_obj_invalidate(o);
}
