// STUDIO: things made on the panel for the wall.
//   Draw     a finger paints on one of the wall's canvases, live (/api/draw/live/<canvas>); colours, pen sizes,
//            clear. The strokes are batched: one request at a time, the next one takes what came meanwhile.
//   Message  a text typed here shows on the wall as a notice (/api/homeassistant/toast).
//   AI       a picture from a description (/api/ai/generate, applied to the canvas); takes up to a minute and
//            costs money at the provider, so it runs once per tap, on its own connection, never retried.
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "ui.h"
#include "api.h"
#include "img.h"
#include "esp_log.h"

#define BOX_W   740
#define BOX_H   400
#define RIGHT_X (PAD + 4 + BOX_W + 28)
#define RIGHT_W (PAGE_W - RIGHT_X - PAD)
#define SEG_MAX 96

static const char *TAG = "studio";

// ---- target canvas --------------------------------------------------------------------------------

static cJSON *s_canvases;
static char s_target[48] = "Main";
static int s_cw = 256, s_ch = 128;   // canvas size in wall pixels
static lv_obj_t *s_target_btn;
static lv_obj_t *s_busy, *s_busy_txt;   // something animated runs on the target canvas and paints over the drawing
static void check_busy(void);

// ---- drawing --------------------------------------------------------------------------------------

static lv_obj_t *s_box, *s_canvas, *s_hint, *s_colors, *s_sizes;
static lv_draw_buf_t *s_buf;
static int s_vw, s_vh;               // the drawing's size on screen
static float s_scale = 1;            // screen pixels per wall pixel
static int s_color = 0, s_size = 1;
static bool s_down;
static int s_lx, s_ly;               // last point, wall pixels
typedef struct { int16_t x1, y1, x2, y2; uint8_t color, size; } seg_t;
static seg_t s_segs[SEG_MAX];
static int s_nseg;
static bool s_inflight;
static bool s_drawn;

static const uint32_t k_colors[] = { 0xFFFFFF, 0xFF3B30, 0xFF9500, 0xFFD60A, 0x34C759, 0x00C7FF, 0x0A6CFF, 0xBF5AF2, 0x000000 };
#define N_COLORS (int)(sizeof(k_colors) / sizeof(k_colors[0]))
static const int k_sizes[] = { 1, 2, 4, 8 };
#define N_SIZES 4

// ---- message, AI ----------------------------------------------------------------------------------

static lv_obj_t *s_ai_btn, *s_ai_state, *s_ai_pic, *s_ai_off, *s_styles;
static int s_style = 0;
static bool s_ai_busy;
static uint32_t s_ai_t0;
static char s_ai_prompt[300];
static const char *const k_style_id[] = { "pixel-art", "retro-8bit", "neon-synthwave", "comic", "watercolor", "photograph", "" };
static const char *const k_style_txt[] = { "Pixel art", "Retro 8-bit", "Neon", "Comic", "Watercolour", "Photo", "As typed" };
#define N_STYLES 7

static void done_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st < 200 || st >= 300 || fail) ui_toast_err("%s", fail ? fail : "verpixeld said no");
    else if (ctx) ui_toast("%s", (const char *)ctx);
    free(ctx);
    cJSON_Delete(o);
}

static bool need_api(void)
{
    if (api_ready()) return true;
    ui_toast_err("Needs verpixeld's address (MORE \xE2\x86\x92 Servers)");
    return false;
}

// ---- the drawing on screen ------------------------------------------------------------------------

static void fill_rect(int x0, int y0, int x1, int y1, uint16_t c)
{
    if (!s_buf) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > s_vw - 1) x1 = s_vw - 1;
    if (y1 > s_vh - 1) y1 = s_vh - 1;
    if (x0 > x1 || y0 > y1) return;
    uint32_t stride = s_buf->header.stride;
    for (int y = y0; y <= y1; y++) {
        uint16_t *row = (uint16_t *)(s_buf->data + y * stride);
        for (int x = x0; x <= x1; x++) row[x] = c;
    }
}

static void invalidate(int x0, int y0, int x1, int y1)
{
    lv_area_t a;
    lv_obj_get_coords(s_canvas, &a);
    lv_area_t r = { a.x1 + x0, a.y1 + y0, a.x1 + x1, a.y1 + y1 };
    lv_obj_invalidate_area(s_canvas, &r);
}

// One segment in wall pixels, drawn as the wall will show it: squares of the pen size along the line.
static void paint_seg(int x1, int y1, int x2, int y2, int color, int size)
{
    uint16_t c = lv_color_to_u16(lv_color_hex(k_colors[color]));
    int dx = abs(x2 - x1), dy = -abs(y2 - y1), sx = x1 < x2 ? 1 : -1, sy = y1 < y2 ? 1 : -1, err = dx + dy;
    int half = size / 2;
    int bx0 = 1 << 30, by0 = 1 << 30, bx1 = -1, by1 = -1;
    for (int guard = 0; guard < 4096; guard++) {
        int px0 = (int)((x1 - half) * s_scale), py0 = (int)((y1 - half) * s_scale);
        int px1 = (int)((x1 - half + size) * s_scale) - 1, py1 = (int)((y1 - half + size) * s_scale) - 1;
        fill_rect(px0, py0, px1, py1, c);
        if (px0 < bx0) bx0 = px0;
        if (py0 < by0) by0 = py0;
        if (px1 > bx1) bx1 = px1;
        if (py1 > by1) by1 = py1;
        if (x1 == x2 && y1 == y2) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x1 += sx; }
        if (e2 <= dx) { err += dx; y1 += sy; }
    }
    if (bx1 >= 0) invalidate(bx0 < 0 ? 0 : bx0, by0 < 0 ? 0 : by0, bx1, by1);
}

static void clear_local(void)
{
    fill_rect(0, 0, s_vw - 1, s_vh - 1, 0);
    invalidate(0, 0, s_vw - 1, s_vh - 1);
    s_nseg = 0;
    s_drawn = false;
    lv_obj_set_hidden(s_hint, false);
}

// Sizes the drawing to the target canvas's shape (inside BOX_W x BOX_H).
static void layout_drawing(void)
{
    float sx = (float)BOX_W / s_cw, sy = (float)BOX_H / s_ch;
    s_scale = sx < sy ? sx : sy;
    int vw = (int)(s_cw * s_scale), vh = (int)(s_ch * s_scale);
    if (vw < 8) vw = 8;
    if (vh < 8) vh = 8;
    if (!s_buf || vw != s_vw || vh != s_vh) {
        if (s_buf) lv_draw_buf_destroy(s_buf);
        s_buf = lv_draw_buf_create(vw, vh, LV_COLOR_FORMAT_RGB565, 0);
        if (!s_buf) {
            ESP_LOGE(TAG, "no memory for the drawing (%dx%d)", vw, vh);
            return;
        }
        s_vw = vw;
        s_vh = vh;
        lv_canvas_set_draw_buf(s_canvas, s_buf);
    }
    lv_obj_set_size(s_canvas, s_vw, s_vh);
    lv_obj_center(s_canvas);
    clear_local();
}

// ---- strokes to verpixeld --------------------------------------------------------------------------

static void sent_cb(int st, char *body, size_t len, void *ctx)
{
    s_inflight = false;
    if (st < 200 || st >= 300) {
        cJSON *o = api_json(body);
        const char *fail = jfail(o);
        ui_toast_err("%s", fail ? fail : "The wall did not take the drawing");
        cJSON_Delete(o);
    }
}

static void flush_segs(void)
{
    if (s_inflight || !s_nseg || !api_ready()) return;
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "strokes");
    for (int i = 0; i < s_nseg; i++) {
        cJSON *s = cJSON_CreateObject();
        cJSON_AddNumberToObject(s, "x1", s_segs[i].x1);
        cJSON_AddNumberToObject(s, "y1", s_segs[i].y1);
        cJSON_AddNumberToObject(s, "x2", s_segs[i].x2);
        cJSON_AddNumberToObject(s, "y2", s_segs[i].y2);
        char hex[8];
        snprintf(hex, sizeof(hex), "#%06lX", (unsigned long)k_colors[s_segs[i].color]);
        cJSON_AddStringToObject(s, "color", hex);
        cJSON_AddNumberToObject(s, "size", s_segs[i].size);
        cJSON_AddItemToArray(arr, s);
    }
    cJSON_AddStringToObject(o, "clientId", "regie");
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    s_nseg = 0;
    char esc[100], path[160];
    snprintf(path, sizeof(path), "/api/draw/live/%s", api_esc(s_target, esc, sizeof(esc)));
    s_inflight = true;
    api_post(path, body, sent_cb, NULL);
    free(body);
}

static void add_seg(int x1, int y1, int x2, int y2)
{
    paint_seg(x1, y1, x2, y2, s_color, k_sizes[s_size]);
    if (!s_drawn) {
        s_drawn = true;
        lv_obj_set_hidden(s_hint, true);
    }
    if (s_nseg == SEG_MAX) flush_segs();
    if (s_nseg == SEG_MAX) {   // still busy: join this one to the last
        s_segs[s_nseg - 1].x2 = x2;
        s_segs[s_nseg - 1].y2 = y2;
        return;
    }
    s_segs[s_nseg++] = (seg_t){ x1, y1, x2, y2, (uint8_t)s_color, (uint8_t)k_sizes[s_size] };
}

static bool to_wall(int *x, int *y)
{
    lv_point_t p;
    lv_indev_get_point(lv_indev_active(), &p);
    lv_area_t a;
    lv_obj_get_coords(s_canvas, &a);
    int lx = p.x - a.x1, ly = p.y - a.y1;
    if (lx < 0 || ly < 0 || lx >= s_vw || ly >= s_vh) return false;
    *x = (int)(lx / s_scale);
    *y = (int)(ly / s_scale);
    if (*x >= s_cw) *x = s_cw - 1;
    if (*y >= s_ch) *y = s_ch - 1;
    return true;
}

static void draw_cb(lv_event_t *e)
{
    lv_event_code_t c = lv_event_get_code(e);
    int x, y;
    if (c == LV_EVENT_PRESSED) {
        if (!api_ready()) {
            need_api();
            return;
        }
        s_down = to_wall(&x, &y);
        if (s_down) {
            add_seg(x, y, x, y);
            s_lx = x;
            s_ly = y;
        }
    } else if (c == LV_EVENT_PRESSING) {
        if (!to_wall(&x, &y)) {
            s_down = false;
            return;
        }
        if (!s_down) {   // came back into the drawing
            s_down = true;
            s_lx = x;
            s_ly = y;
        }
        if (x != s_lx || y != s_ly) {
            add_seg(s_lx, s_ly, x, y);
            s_lx = x;
            s_ly = y;
        }
    } else if (c == LV_EVENT_RELEASED || c == LV_EVENT_PRESS_LOST) {
        s_down = false;
        flush_segs();
    }
}

static void send_timer(lv_timer_t *t) { flush_segs(); }

static void color_cb(lv_event_t *e)
{
    s_color = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < N_COLORS; i++)
        lv_obj_set_style_border_color(lv_obj_get_child(s_colors, i), lv_color_hex(i == s_color ? C_TEXT : C_LINE), 0);
}

static void size_cb(lv_event_t *e)
{
    s_size = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < N_SIZES; i++) ui_on(lv_obj_get_child(s_sizes, i), i == s_size);
}

static void clear_cb(lv_event_t *e)
{
    clear_local();
    if (!need_api()) return;
    char esc[100], path[180];
    snprintf(path, sizeof(path), "/api/draw/live/clear/%s", api_esc(s_target, esc, sizeof(esc)));
    api_post(path, "{\"clientId\":\"regie\"}", done_cb, strdup("Canvas cleared"));
}

// ---- target canvas --------------------------------------------------------------------------------

static void show_target(void)
{
    char t[96];
    snprintf(t, sizeof(t), LV_SYMBOL_IMAGE " %s \xC2\xB7 %d\xC3\x97%d", s_target, s_cw, s_ch);
    ui_text(s_target_btn, t);
}

static void use_canvas(const cJSON *c)
{
    strlcpy(s_target, jstr(c, "name"), sizeof(s_target));
    s_cw = (int)jnum(c, "width", 256);
    s_ch = (int)jnum(c, "height", 128);
    if (s_cw < 8) s_cw = 8;
    if (s_ch < 8) s_ch = 8;
    show_target();
    layout_drawing();
    check_busy();
}

static void canvases_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *arr = jget(o, "data");
    if (st != 200 || !cJSON_IsArray(arr) || !cJSON_GetArraySize(arr)) {
        cJSON_Delete(o);
        return;
    }
    cJSON_Delete(s_canvases);
    s_canvases = o;
    // keep the chosen one when it is still there, else the first
    cJSON *c, *pick = cJSON_GetArrayItem(arr, 0);
    cJSON_ArrayForEach(c, arr) if (!strcmp(jstr(c, "name"), s_target)) pick = c;
    if (strcmp(jstr(pick, "name"), s_target) || (int)jnum(pick, "width", 0) != s_cw || (int)jnum(pick, "height", 0) != s_ch)
        use_canvas(pick);
    else show_target();
}

static void target_pick(int i)
{
    cJSON *c = cJSON_GetArrayItem(jget(s_canvases, "data"), i);
    if (c) use_canvas(c);
}

static void target_cb(lv_event_t *e)
{
    cJSON *arr = jget(s_canvases, "data");
    int n = cJSON_GetArraySize(arr);
    if (!n) {
        if (need_api()) api_get("/api/layout/canvases", canvases_cb, NULL);
        return;
    }
    if (n > 16) n = 16;
    const char *labels[16], *metas[16];
    char meta[16][24];
    int on = -1;
    for (int i = 0; i < n; i++) {
        cJSON *c = cJSON_GetArrayItem(arr, i);
        labels[i] = jstr(c, "name");
        snprintf(meta[i], sizeof(meta[i]), "%d\xC3\x97%d", (int)jnum(c, "width", 0), (int)jnum(c, "height", 0));
        metas[i] = meta[i];
        if (!strcmp(labels[i], s_target)) on = i;
    }
    ui_pick("Paint on which canvas?", labels, metas, n, on, target_pick);
}

// ---- what runs on the target canvas --------------------------------------------------------------

static void busy_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    cJSON *c;
    const char *what = NULL;
    cJSON_ArrayForEach(c, jget(jget(o, "data"), "contents")) {
        const char *t = jstr(c, "contentType");
        if (strcmp(jstr(c, "canvasName"), s_target) || (strcmp(t, "DynamicExtension") && strcmp(t, "TetrisAnimation")))
            continue;
        what = jstr(c, "extensionName");
        if (!what[0]) what = "An animation";
    }
    if (what) lv_label_set_text_fmt(s_busy_txt, "%s runs on %s and paints over the drawing.", what, s_target);
    lv_obj_set_hidden(s_busy, !what);
    cJSON_Delete(o);
}

static void check_busy(void)
{
    if (api_ready()) api_get("/api/layout/content", busy_cb, NULL);
}

static void stopped_cb(int st, char *body, size_t len, void *ctx)
{
    cJSON *o = api_json(body);
    const char *fail = jfail(o);
    if (st != 200 || fail) {
        ui_toast_err("%s", fail ? fail : "verpixeld said no");
    } else {
        // the canvas keeps the animation's last picture: start from black
        char esc[100], path[180];
        snprintf(path, sizeof(path), "/api/draw/live/clear/%s", api_esc(s_target, esc, sizeof(esc)));
        api_post(path, "{\"clientId\":\"regie\"}", done_cb, strdup("Stopped. Paint away."));
        clear_local();
    }
    cJSON_Delete(o);
    check_busy();
}

static void busy_stop_cb(lv_event_t *e)
{
    if (!need_api()) return;
    char esc[100], path[160];
    snprintf(path, sizeof(path), "/api/layout/stop/%s", api_esc(s_target, esc, sizeof(esc)));
    api_post(path, NULL, stopped_cb, NULL);
}

// ---- message --------------------------------------------------------------------------------------

static void message_done(const char *text)
{
    if (!text || !text[0] || !need_api()) return;
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "title", "Message");
    cJSON_AddStringToObject(o, "message", text);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    api_post("/api/homeassistant/toast", body, done_cb, strdup("Message sent to the wall"));
    free(body);
}

static void message_cb(lv_event_t *e)
{
    if (need_api()) ui_entry("Message on the wall", "", "Show", message_done, NULL);
}

// ---- AI picture -----------------------------------------------------------------------------------

static void ai_render(void)
{
    ui_text(s_ai_btn, s_ai_busy ? LV_SYMBOL_REFRESH " Painting\xE2\x80\xA6" : LV_SYMBOL_EDIT " Describe a picture");
    ui_on(s_ai_btn, s_ai_busy);
}

static void ai_cb(int st, char *body, size_t len, void *ctx)
{
    s_ai_busy = false;
    ai_render();
    cJSON *o = api_json(body);
    if (st == 200 && jbool(o, "success", false)) {
        const char *id = jstr(jget(o, "record"), "id");
        lv_label_set_text_fmt(s_ai_state, "On the wall (%s). It took %lu s.", s_target,
                              (unsigned long)(lv_tick_elaps(s_ai_t0) / 1000));
        if (id[0]) {
            char path[120];
            snprintf(path, sizeof(path), "/api/ai/history/%s/thumb", id);
            img_set(ui_pic_img(s_ai_pic), path, RIGHT_W - 40, (RIGHT_W - 40) / 4, 0);
            lv_obj_set_hidden(s_ai_pic, false);
        }
        lv_obj_set_hidden(s_ai_off, false);
    } else {
        const char *err = jstr(o, "error");
        if (st < 0) err = "No answer in time. It may still appear on the wall.";
        lv_label_set_text(s_ai_state, err[0] ? err : "The picture failed.");
        ui_toast_err("AI picture failed");
    }
    cJSON_Delete(o);
}

static void ai_go(const char *text)
{
    if (!text || !text[0] || s_ai_busy || !need_api()) return;
    strlcpy(s_ai_prompt, text, sizeof(s_ai_prompt));
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "prompt", text);
    cJSON_AddStringToObject(o, "style", k_style_id[s_style]);
    cJSON_AddStringToObject(o, "quality", "medium");
    cJSON_AddStringToObject(o, "canvasName", s_target);
    cJSON_AddBoolToObject(o, "applyToDisplay", true);
    char *body = cJSON_PrintUnformatted(o);
    cJSON_Delete(o);
    if (api_post_long("/api/ai/generate", body, 180000, ai_cb, NULL)) {
        s_ai_busy = true;
        s_ai_t0 = lv_tick_get();
        lv_label_set_text(s_ai_state, "Painting\xE2\x80\xA6 this takes up to a minute.");
        ai_render();
    } else {
        ui_toast_err("Could not start the AI picture");
    }
    free(body);
}

static void ai_btn_cb(lv_event_t *e)
{
    if (s_ai_busy) {
        ui_toast("Still painting the last one");
        return;
    }
    if (need_api()) ui_entry("Describe the picture", s_ai_prompt, "Paint", ai_go, NULL);
}

static void style_cb(lv_event_t *e)
{
    s_style = (int)(intptr_t)lv_event_get_user_data(e);
    for (int i = 0; i < N_STYLES; i++) ui_on(lv_obj_get_child(s_styles, i), i == s_style);
}

static void ai_off_cb(lv_event_t *e)
{
    if (!need_api()) return;
    api_post("/api/ai/dismiss", NULL, done_cb, strdup("The AI picture left the wall"));
    lv_obj_set_hidden(s_ai_off, true);
}

// ---- page -----------------------------------------------------------------------------------------

static void build(lv_obj_t *root)
{
    const int x = PAD + 4;
    s_box = ui_card(root);
    lv_obj_set_size(s_box, BOX_W + 8, BOX_H + 8);
    lv_obj_set_pos(s_box, x - 4, 0);
    lv_obj_set_style_pad_all(s_box, 4, 0);
    lv_obj_set_style_bg_color(s_box, lv_color_hex(0x05070a), 0);
    lv_obj_remove_flag(s_box, LV_OBJ_FLAG_SCROLLABLE);
    s_canvas = lv_canvas_create(s_box);
    lv_obj_add_flag(s_canvas, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_remove_flag(s_canvas, LV_OBJ_FLAG_SCROLL_CHAIN | LV_OBJ_FLAG_GESTURE_BUBBLE);
    lv_obj_set_style_outline_width(s_canvas, 1, 0);
    lv_obj_set_style_outline_color(s_canvas, lv_color_hex(C_LINE), 0);
    lv_obj_add_event_cb(s_canvas, draw_cb, LV_EVENT_PRESSED, NULL);
    lv_obj_add_event_cb(s_canvas, draw_cb, LV_EVENT_PRESSING, NULL);
    lv_obj_add_event_cb(s_canvas, draw_cb, LV_EVENT_RELEASED, NULL);
    lv_obj_add_event_cb(s_canvas, draw_cb, LV_EVENT_PRESS_LOST, NULL);
    s_hint = ui_label(s_box, F_BODY, C_MUTED, "Paint here with a finger: it shows on the wall live.");
    lv_obj_center(s_hint);
    lv_obj_remove_flag(s_hint, LV_OBJ_FLAG_CLICKABLE);
    layout_drawing();

    lv_obj_t *tools = ui_flex(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_pos(tools, x, BOX_H + 22);
    s_colors = ui_flex(tools, LV_FLEX_FLOW_ROW, 8);
    for (int i = 0; i < N_COLORS; i++) {
        lv_obj_t *b = lv_button_create(s_colors);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, 50, 50);
        lv_obj_set_style_radius(b, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_color(b, lv_color_hex(k_colors[i]), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(b, 3, 0);
        lv_obj_set_style_border_color(b, lv_color_hex(i == s_color ? C_TEXT : C_LINE), 0);
        lv_obj_add_event_cb(b, color_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_t *row2 = ui_flex(root, LV_FLEX_FLOW_ROW, 10);
    lv_obj_set_pos(row2, x, BOX_H + 88);
    s_sizes = ui_flex(row2, LV_FLEX_FLOW_ROW, 8);
    static const char *const sz[N_SIZES] = { "Fine", "Pen", "Brush", "Marker" };
    for (int i = 0; i < N_SIZES; i++) ui_on(ui_chip(s_sizes, sz[i], size_cb, (void *)(intptr_t)i), i == s_size);
    ui_btn(row2, LV_SYMBOL_TRASH, "Clear", clear_cb, NULL);
    s_target_btn = ui_btn(root, NULL, "", target_cb, NULL);
    lv_obj_set_pos(s_target_btn, x, BOX_H + 150);
    show_target();
    s_busy = ui_flex(root, LV_FLEX_FLOW_ROW, 12);
    lv_obj_set_pos(s_busy, x + 250, BOX_H + 146);
    lv_obj_set_flex_align(s_busy, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    s_busy_txt = ui_label(s_busy, F_SMALL, C_MUTED, "");
    lv_obj_set_width(s_busy_txt, 300);
    lv_label_set_long_mode(s_busy_txt, LV_LABEL_LONG_MODE_WRAP);
    ui_btn(s_busy, LV_SYMBOL_STOP, "Stop it", busy_stop_cb, NULL);
    lv_obj_set_hidden(s_busy, true);
    lv_timer_create(send_timer, 70, NULL);

    // right: message and AI picture
    lv_obj_t *col = ui_scroll(root, LV_FLEX_FLOW_COLUMN, 12);
    lv_obj_set_size(col, RIGHT_W, PAGE_H);
    lv_obj_set_pos(col, RIGHT_X, 0);
    lv_obj_set_style_pad_bottom(col, 20, 0);

    lv_obj_t *m = ui_card(col);
    lv_obj_set_size(m, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(m, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(m, 10, 0);
    ui_section(m, "MESSAGE");
    lv_obj_t *mh = ui_label(m, F_SMALL, C_MUTED, "A short text that shows on the wall for a while.");
    lv_obj_set_width(mh, LV_PCT(100));
    lv_label_set_long_mode(mh, LV_LABEL_LONG_MODE_WRAP);
    ui_btn(m, LV_SYMBOL_KEYBOARD, "Write a message", message_cb, NULL);

    lv_obj_t *a = ui_card(col);
    lv_obj_set_size(a, LV_PCT(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(a, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(a, 10, 0);
    ui_section(a, "AI PICTURE");
    s_styles = ui_flex(a, LV_FLEX_FLOW_ROW_WRAP, 8);
    lv_obj_set_width(s_styles, LV_PCT(100));
    for (int i = 0; i < N_STYLES; i++) ui_on(ui_chip(s_styles, k_style_txt[i], style_cb, (void *)(intptr_t)i), i == s_style);
    s_ai_btn = ui_btn(a, NULL, LV_SYMBOL_EDIT " Describe a picture", ai_btn_cb, NULL);
    s_ai_state = ui_label(a, F_SMALL, C_MUTED, "Goes onto the canvas chosen on the left. Each picture is paid at the AI provider.");
    lv_obj_set_width(s_ai_state, LV_PCT(100));
    lv_label_set_long_mode(s_ai_state, LV_LABEL_LONG_MODE_WRAP);
    s_ai_pic = ui_pic(a, RIGHT_W - 40, (RIGHT_W - 40) / 4, NULL);
    lv_obj_set_hidden(s_ai_pic, true);
    s_ai_off = ui_btn(a, LV_SYMBOL_CLOSE, "Take it off the wall", ai_off_cb, NULL);
    lv_obj_set_hidden(s_ai_off, true);
}

static void show(void)
{
    if (api_ready()) api_get("/api/layout/canvases", canvases_cb, NULL);
    check_busy();
}

static void tick(void)
{
    if (s_ai_busy) {
        static uint32_t last;
        uint32_t s = lv_tick_elaps(s_ai_t0) / 1000;
        if (s != last) {
            last = s;
            lv_label_set_text_fmt(s_ai_state, "Painting\xE2\x80\xA6 %lu s (up to a minute).", (unsigned long)s);
        }
    }
}

static void wall_changed(void) { if (s_buf) clear_local(); }   // the drawing is on the former wall

const page_def_t PAGE_STUDIO = {
    .name = "Studio", .sym = LV_SYMBOL_EDIT, .build = build, .show = show, .tick = tick, .wall = wall_changed,
};
