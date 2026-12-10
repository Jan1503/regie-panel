// MIPI-DSI JD9365 panel (portrait 800x1280) shown in LANDSCAPE 1280x800.
// The panel cannot rotate itself, so LVGL renders the landscape UI into two partial buffers in PSRAM and the
// flush callback lets the PPA (pixel processing accelerator) rotate each area by 90 degrees straight into the
// panel's frame buffer. esp_lvgl_port only runs the LVGL task, the lock and the touch input here: its own
// rotation path cannot be combined with tear-free direct mode.
//
// Mapping, logical (x, y) in 1280x800 -> panel (px, py) in 800x1280:
//   normal  (PPA 90 deg counter-clockwise): px = y,        py = 1279 - x
//   flipped (PPA 270 deg):                   px = 799 - y,  py = x
#include <string.h>
#include "display.h"
#include "board.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_debug_helpers.h"
#include "esp_rom_sys.h"
#include "esp_check.h"
#include "esp_heap_caps.h"
#include "esp_ldo_regulator.h"
#include "esp_lcd_mipi_dsi.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_jd9365.h"
#include "esp_lvgl_port.h"
#include "driver/ppa.h"
#include "hal/axi_icm_ll.h"
#include "hal/dw_gdma_ll.h"
#include "soc/reg_base.h"
#include "esp_private/dw_gdma.h"
#include "nvs.h"

#define PARTIAL_LINES 400    // LVGL stripe height: 1280 x 48 x 2 B = 120 KB, fits the 256 KB L2 cache while LVGL draws it (160 lines did not: 2.5x slower)

static const char *TAG = "display";
static i2c_master_dev_handle_t s_bl;
static lv_display_t *s_disp;
static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_fb;              // panel frame buffer, portrait
static ppa_client_handle_t s_ppa;
static volatile bool s_flipped;
static volatile bool s_hold;        // someone else owns the frame buffer (wall screensaver): LVGL's flushes are dropped
static ppa_client_handle_t s_ppa_fill, s_ppa_blit;
// what drawing costs (devcon "perf")
volatile uint32_t g_refr_n, g_refr_us, g_flush_us, g_flush_px;
static int64_t s_refr_t0;

esp_err_t display_backlight(int percent)
{
    if (!s_bl) {
        const i2c_device_config_t cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = BOARD_BL_ADDR,
            .scl_speed_hz = BOARD_I2C_HZ,
        };
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(board_i2c(), &cfg, &s_bl), TAG, "backlight dev");
    }
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    const uint8_t buf[2] = { BOARD_BL_REG, (uint8_t)(255 * percent / 100) };
    return i2c_master_transmit(s_bl, buf, sizeof(buf), 100);
}

volatile uint32_t g_flushes, g_flush_in;
static volatile int64_t s_flush_t, s_flush_max, s_call_max;   // PPA rotate: submit to done / time in the call (diagnostics)
static volatile bool s_flush_busy;   // a PPA flush is under way (flush_done clears it)
static int s_flush_lost;              // flushes in a row whose end never came

static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    g_flush_in++;
    g_flush_px += lv_area_get_size(area);
    extern volatile bool g_noflush;   // devcon "noflush": measure rendering alone
    if (s_hold || g_noflush) {
        lv_display_flush_ready(disp);
        return;
    }
    const uint32_t w = lv_area_get_width(area), h = lv_area_get_height(area);
    ppa_srm_oper_config_t op = {
        .in = {
            .buffer = px_map,
            .pic_w = w, .pic_h = h,
            .block_w = w, .block_h = h,
            .block_offset_x = 0, .block_offset_y = 0,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = s_fb,
            .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2,
            .pic_w = BOARD_LCD_H_RES, .pic_h = BOARD_LCD_V_RES,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .scale_x = 1.0f, .scale_y = 1.0f,
        .mode = PPA_TRANS_MODE_NON_BLOCKING,   // LVGL renders the next part meanwhile; flush_done says ready
        .user_data = disp,
    };
    if (!s_flipped) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
        op.out.block_offset_x = area->y1;
        op.out.block_offset_y = BOARD_LCD_V_RES - area->x1 - w;
    } else {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
        op.out.block_offset_x = BOARD_LCD_H_RES - area->y1 - h;
        op.out.block_offset_y = area->x1;
    }
    s_flush_t = esp_timer_get_time();
    s_flush_busy = true;
    esp_err_t err = ppa_do_scale_rotate_mirror(s_ppa, &op);
    int64_t call = esp_timer_get_time() - s_flush_t;
    if (call > s_call_max) s_call_max = call;
    g_flushes++;
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "PPA rotate %ldx%ld at %ld,%ld: %s", (long)w, (long)h, (long)area->x1, (long)area->y1,
                 esp_err_to_name(err));
        s_flush_busy = false;
        lv_display_flush_ready(disp);
    }
}

// LVGL waits for a flush in an empty loop: a PPA end that never comes froze the panel (2026-12-10, the task
// watchdog showed taskLVGL in wait_for_flushing for minutes). Wait here instead, giving the CPU away, and give up
// after 250 ms; three lost flushes in a row restart the panel rather than leave it frozen.
static void flush_wait_cb(lv_display_t *disp)
{
    int64_t t0 = esp_timer_get_time();
    while (s_flush_busy) {
        int64_t d = esp_timer_get_time() - t0;
        if (d > 250000) {
            s_flush_busy = false;
            ESP_LOGE(TAG, "PPA flush did not end (%d in a row, %lu flushes)", ++s_flush_lost, (unsigned long)g_flushes);
            if (s_flush_lost >= 3) {
                ESP_LOGE(TAG, "the PPA hangs: restarting");
                esp_restart();
            }
            return;
        }
        if (d > 2000) vTaskDelay(1);
    }
    s_flush_lost = 0;
}

static bool IRAM_ATTR flush_done(ppa_client_handle_t c, ppa_event_data_t *ev, void *user_data)
{
    int64_t d = esp_timer_get_time() - s_flush_t;
    if (d > s_flush_max) s_flush_max = d;
    s_flush_busy = false;
    if (user_data) lv_display_flush_ready(user_data);
    return false;
}

static void refr_cb(lv_event_t *e)
{
    int64_t now = esp_timer_get_time();
    if (lv_event_get_code(e) == LV_EVENT_REFR_START) {
        s_refr_t0 = now;
    } else if (s_refr_t0) {
        static uint32_t px0;
        if (now - s_refr_t0 > 150000)
            ESP_LOGW(TAG, "slow refresh: %d ms, %lu kpx, PPA rotate up to %d ms (call %d ms)", (int)((now - s_refr_t0) / 1000),
                     (unsigned long)((g_flush_px - px0) / 1000), (int)(s_flush_max / 1000), (int)(s_call_max / 1000));
        s_flush_max = s_call_max = 0;
        px0 = g_flush_px;
        g_refr_n++;
        g_refr_us += (uint32_t)(now - s_refr_t0);
        s_refr_t0 = 0;
    }
}

// The PPA stalls on some very small blocks (a few pixels high, seen with 3-pixel areas): every area LVGL
// redraws is widened to whole 16-pixel blocks.
static void rounder_cb(lv_event_t *e)
{
    lv_area_t *a = lv_event_get_invalidated_area(e);
    extern volatile int g_inv_trace;   // devcon "invtrace n": who invalidates (nearly) the whole screen
    if (g_inv_trace > 0) {
        g_inv_trace--;
        esp_rom_printf("INV %d,%d %d,%d\n", (int)a->x1, (int)a->y1, (int)a->x2, (int)a->y2);
        if (lv_area_get_size(a) > BOARD_UI_W * BOARD_UI_H / 8) esp_backtrace_print(16);
    }
    a->x1 &= ~15;
    a->y1 &= ~15;
    a->x2 |= 15;
    a->y2 |= 15;
    if (a->x2 > BOARD_UI_W - 1) a->x2 = BOARD_UI_W - 1;
    if (a->y2 > BOARD_UI_H - 1) a->y2 = BOARD_UI_H - 1;
}

// The DPI driver starts every picture from the DMA's "done" interrupt, which has to run within the vertical blank
// (44 lines, about 0.48 ms). Cache syncs of big pictures (JPEG decoder, PPA) keep interrupts off for longer than
// that: with live cameras the restart was measured up to 14 ms late, a whole picture missing, seen as a flash of
// the whole screen. No underrun is reported then. So the DMA runs a ring of RING items here, each the whole frame
// buffer: the hardware goes on to the next one by itself, the interrupt only has to mark used items valid again
// and may be up to RING - 1 pictures late. The driver keeps its channel private, hence the linker wrap.
#define RING 8
#define FRAME_US 14564   // 880 x 1324 pixels at 80 MHz
static dw_gdma_channel_handle_t s_dma;
static int s_dma_id;
static dw_gdma_link_list_handle_t s_ring;
volatile uint32_t g_frame_late_max, g_ring_dry;   // latest "done" interrupt (us) / times the ring ran out: a picture was lost (diag.c logs it)

esp_err_t __real_dw_gdma_new_channel(const dw_gdma_channel_alloc_config_t *cfg, dw_gdma_channel_handle_t *out);
esp_err_t __wrap_dw_gdma_new_channel(const dw_gdma_channel_alloc_config_t *cfg, dw_gdma_channel_handle_t *out)
{
    esp_err_t err = __real_dw_gdma_new_channel(cfg, out);
    if (err == ESP_OK && cfg->dst.role == DW_GDMA_ROLE_PERIPH_DSI) s_dma = *out;
    return err;
}

static void IRAM_ATTR ring_refill(void)
{
    const dw_gdma_block_markers_t m = { .is_valid = true, .en_trans_done_intr = true };
    for (int i = 0; i < RING; i++) {
        dw_gdma_lli_handle_t it = dw_gdma_link_list_get_item(s_ring, i);
        if (!it->ctrl_hi.shadowreg_or_lli_valid) dw_gdma_lli_set_block_markers(it, m);   // the DMA clears it when done
    }
}

static bool IRAM_ATTR ring_block_done(dw_gdma_channel_handle_t ch, const dw_gdma_trans_done_event_data_t *e, void *ctx)
{
    static int64_t last;
    int64_t now = esp_timer_get_time();
    ring_refill();
    if (last) {
        int32_t late = (int32_t)(now - last) - FRAME_US;
        if (late > (int32_t)g_frame_late_max) g_frame_late_max = late;
    }
    last = now;
    return false;
}

// The driver's own single picture has ended: go on with the ring (once).
static bool IRAM_ATTR ring_start(dw_gdma_channel_handle_t ch, const dw_gdma_trans_done_event_data_t *e, void *ctx)
{
    ring_refill();
    // set while the channel stands still: what register_event_callbacks() wrote while it ran did not arrive
    DW_GDMA.ch[s_dma_id].int_sig_ena0.val = DW_GDMA_LL_CHANNEL_EVENT_BLOCK_TFR_DONE | DW_GDMA_LL_CHANNEL_EVENT_DMA_TFR_DONE
                                            | DW_GDMA_LL_CHANNEL_EVENT_SHADOWREG_OR_LLI_INVALID_ERR;
    dw_gdma_channel_use_link_list(ch, s_ring);
    dw_gdma_channel_enable_ctrl(ch, true);
    return false;
}

static bool IRAM_ATTR ring_dry(dw_gdma_channel_handle_t ch, const dw_gdma_break_event_data_t *e, void *ctx)
{
    g_ring_dry++;
    ring_refill();
    dw_gdma_channel_continue(ch);
    return false;
}

static esp_err_t ring_init(void)
{
    ESP_RETURN_ON_FALSE(s_dma, ESP_ERR_INVALID_STATE, TAG, "no DSI DMA channel");
    dw_gdma_channel_get_id(s_dma, &s_dma_id);
    const dw_gdma_link_list_config_t lc = { .num_items = RING, .link_type = DW_GDMA_LINKED_LIST_TYPE_CIRCULAR };
    ESP_RETURN_ON_ERROR(dw_gdma_new_link_list(&lc, &s_ring), TAG, "DMA ring");
    const dw_gdma_block_transfer_config_t tc = {   // as in esp_lcd_panel_dpi.c
        .src = {
            .addr = (uint32_t)s_fb,
            .burst_mode = DW_GDMA_BURST_MODE_INCREMENT,
            .burst_items = DW_GDMA_BURST_ITEMS_512,
            .burst_len = 16,
            .width = DW_GDMA_TRANS_WIDTH_64,
        },
        .dst = {
            .addr = MIPI_DSI_BRG_MEM_BASE,
            .burst_mode = DW_GDMA_BURST_MODE_FIXED,
            .burst_items = DW_GDMA_BURST_ITEMS_256,
            .burst_len = 16,
            .width = DW_GDMA_TRANS_WIDTH_64,
        },
        .size = BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2 / 8,
    };
    for (int i = 0; i < RING; i++)
        ESP_RETURN_ON_ERROR(dw_gdma_lli_config_transfer(dw_gdma_link_list_get_item(s_ring, i), &tc), TAG, "DMA ring item");
    dw_gdma_event_callbacks_t cbs = {
        .on_block_trans_done = ring_block_done, .on_full_trans_done = ring_start, .on_invalid_block = ring_dry,
    };
    return dw_gdma_channel_register_event_callbacks(s_dma, &cbs, NULL);
}

esp_err_t display_init(void)
{
    display_backlight(0);

    nvs_handle_t nh;
    if (nvs_open("ui", NVS_READONLY, &nh) == ESP_OK) {
        uint8_t f = 0;
        if (nvs_get_u8(nh, "flip", &f) == ESP_OK) s_flipped = f;
        nvs_close(nh);
    }

    esp_ldo_channel_handle_t ldo = NULL;
    const esp_ldo_channel_config_t ldo_cfg = { .chan_id = BOARD_DSI_PHY_LDO, .voltage_mv = BOARD_DSI_PHY_MV };
    ESP_RETURN_ON_ERROR(esp_ldo_acquire_channel(&ldo_cfg, &ldo), TAG, "DSI PHY LDO");

    esp_lcd_dsi_bus_handle_t bus = NULL;
    const esp_lcd_dsi_bus_config_t bus_cfg = {
        .bus_id = 0,
        .num_data_lanes = BOARD_DSI_LANES,
        .phy_clk_src = 0,
        .lane_bit_rate_mbps = BOARD_DSI_LANE_MBPS,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_dsi_bus(&bus_cfg, &bus), TAG, "DSI bus");

    esp_lcd_panel_io_handle_t io = NULL;
    const esp_lcd_dbi_io_config_t dbi_cfg = { .virtual_channel = 0, .lcd_cmd_bits = 8, .lcd_param_bits = 8 };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_dbi(bus, &dbi_cfg, &io), TAG, "DBI io");

    esp_lcd_dpi_panel_config_t dpi_cfg = JD9365_800_1280_PANEL_60HZ_DPI_CONFIG(LCD_COLOR_PIXEL_FORMAT_RGB565);
    dpi_cfg.num_fbs = 1;
    jd9365_vendor_config_t vendor = {
        .mipi_config = { .dsi_bus = bus, .dpi_config = &dpi_cfg, .lane_num = BOARD_DSI_LANES },
    };
    const esp_lcd_panel_dev_config_t dev_cfg = {
        .reset_gpio_num = -1,
        .rgb_ele_order = LCD_RGB_ELEMENT_ORDER_RGB,
        .bits_per_pixel = 16,
        .vendor_config = &vendor,
    };
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_jd9365(io, &dev_cfg, &s_panel), TAG, "JD9365");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_reset(s_panel), TAG, "reset");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(s_panel), TAG, "init");
    void *fb = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_dpi_panel_get_frame_buffer(s_panel, 1, &fb), TAG, "frame buffer");
    s_fb = fb;
    ESP_RETURN_ON_ERROR(ring_init(), TAG, "DMA ring");

    // The panel reads its frame buffer from PSRAM through the DW-GDMA all the time. By default every AXI master
    // has the same priority (0), so under load (PPA, JPEG decoder, LVGL through the cache, SDIO) the panel's reads
    // came late: an underrun shows as a turquoise flash. The panel's DMA goes first now.
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(0, 15, 15);
    axi_icm_ll_set_dw_gdma_qos_arbiter_prio(1, 15, 15);

    const ppa_client_config_t ppa_cfg = { .oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 4 };
    ESP_RETURN_ON_ERROR(ppa_register_client(&ppa_cfg, &s_ppa), TAG, "PPA client");
    const ppa_event_callbacks_t cbs = { .on_trans_done = flush_done };
    ESP_RETURN_ON_ERROR(ppa_client_register_event_callbacks(s_ppa, &cbs), TAG, "PPA callback");
    ESP_RETURN_ON_ERROR(ppa_register_client(&ppa_cfg, &s_ppa_blit), TAG, "PPA blit client");

    lvgl_port_cfg_t port_cfg = ESP_LVGL_PORT_INIT_CONFIG();
    port_cfg.task_priority = 4;
    port_cfg.task_stack = 8192;
    port_cfg.task_affinity = 1;        // LVGL on core 1, network and audio on core 0
    port_cfg.timer_period_ms = 5;
    ESP_RETURN_ON_ERROR(lvgl_port_init(&port_cfg), TAG, "lvgl port");

    // PSRAM: internal RAM would draw faster, but only with a smaller L2 cache, and that slowed everything
    // else down more (measured: 195 instead of 75 ms for a full Library frame)
    const size_t bytes = (size_t)BOARD_UI_W * PARTIAL_LINES * 2;
    void *b1 = heap_caps_aligned_calloc(128, 1, bytes, MALLOC_CAP_SPIRAM);
    void *b2 = heap_caps_aligned_calloc(128, 1, bytes, MALLOC_CAP_SPIRAM);
    ESP_RETURN_ON_FALSE(b1 && b2, ESP_ERR_NO_MEM, TAG, "LVGL buffers");

    lvgl_port_lock(0);
    s_disp = lv_display_create(BOARD_UI_W, BOARD_UI_H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_disp, b1, b2, bytes, LV_DISPLAY_RENDER_MODE_PARTIAL);
    lv_display_set_flush_cb(s_disp, flush_cb);
    lv_display_set_flush_wait_cb(s_disp, flush_wait_cb);
    lv_display_add_event_cb(s_disp, rounder_cb, LV_EVENT_INVALIDATE_AREA, NULL);
    lv_display_add_event_cb(s_disp, refr_cb, LV_EVENT_REFR_START, NULL);
    lv_display_add_event_cb(s_disp, refr_cb, LV_EVENT_REFR_READY, NULL);
    lvgl_port_unlock();
    ESP_RETURN_ON_FALSE(s_disp, ESP_FAIL, TAG, "lvgl display");

    ESP_LOGI(TAG, "JD9365 800x1280 up; UI %dx%d landscape via PPA (%s), LVGL %d.%d", BOARD_UI_W, BOARD_UI_H,
             s_flipped ? "flipped" : "normal", LVGL_VERSION_MAJOR, LVGL_VERSION_MINOR);
    return ESP_OK;
}

lv_display_t *display_lv(void) { return s_disp; }

bool display_flipped(void) { return s_flipped; }

void display_set_flipped(bool flipped)
{
    if (flipped == s_flipped) return;
    s_flipped = flipped;
    nvs_handle_t nh;
    if (nvs_open("ui", NVS_READWRITE, &nh) == ESP_OK) {
        nvs_set_u8(nh, "flip", flipped);
        nvs_commit(nh);
        nvs_close(nh);
    }
    lv_obj_invalidate(lv_screen_active());   // caller holds the LVGL lock (UI event)
    lv_obj_invalidate(lv_layer_top());
}

void display_touch_map(uint16_t *x, uint16_t *y)
{
    const uint16_t px = *x, py = *y;   // panel coordinates, portrait 800x1280
    if (!s_flipped) {
        *x = BOARD_LCD_V_RES - 1 - py;
        *y = px;
    } else {
        *x = py;
        *y = BOARD_LCD_H_RES - 1 - px;
    }
}

esp_err_t display_clear(void)
{
    if (!s_fb) return ESP_ERR_INVALID_STATE;
    if (!s_ppa_fill) {
        ppa_client_config_t cc = { .oper_type = PPA_OPERATION_FILL };
        ESP_RETURN_ON_ERROR(ppa_register_client(&cc, &s_ppa_fill), TAG, "PPA fill client");
    }
    ppa_fill_oper_config_t op = {
        .out = {
            .buffer = s_fb,
            .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2,
            .pic_w = BOARD_LCD_H_RES, .pic_h = BOARD_LCD_V_RES,
            .fill_cm = PPA_FILL_COLOR_MODE_RGB565,
        },
        .fill_block_w = BOARD_LCD_H_RES, .fill_block_h = BOARD_LCD_V_RES,
        .fill_argb_color = { .val = 0xFF000000 },
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    return ppa_do_fill(s_ppa_fill, &op);
}

void display_hold(bool on)
{
    if (on == s_hold) return;
    s_hold = on;
    if (on) display_clear();
    else lv_obj_invalidate(lv_screen_active());   // LVGL paints its screen again (the top layer follows)
}

// The block bw x bh at bx,by of a picture (stride x ph pixels) scaled to dw x dh at dx,dy of the landscape UI.
static esp_err_t blit(const uint16_t *px, int stride, int ph, int bx, int by, int bw, int bh, int dx, int dy, int dw, int dh)
{
    if (!s_fb || bw < 1 || bh < 1 || dw < 1 || dh < 1) return ESP_ERR_INVALID_ARG;
    float sx = (float)dw / bw, sy = (float)dh / bh;
    ppa_srm_oper_config_t op = {
        .in = {
            .buffer = px,
            .pic_w = stride, .pic_h = ph,
            .block_w = bw, .block_h = bh,
            .block_offset_x = bx, .block_offset_y = by,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = s_fb,
            .buffer_size = BOARD_LCD_H_RES * BOARD_LCD_V_RES * 2,
            .pic_w = BOARD_LCD_H_RES, .pic_h = BOARD_LCD_V_RES,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .scale_x = sx, .scale_y = sy,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    // the PPA cuts the scaled size to whole pixels (and its scale has 1/16 steps): place what it really writes
    int ow = (int)(bw * sx), oh = (int)(bh * sy);
    if (ow > dw) ow = dw;
    if (oh > dh) oh = dh;
    if (!s_flipped) {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_90;
        op.out.block_offset_x = dy;
        op.out.block_offset_y = BOARD_LCD_V_RES - dx - ow;
    } else {
        op.rotation_angle = PPA_SRM_ROTATION_ANGLE_270;
        op.out.block_offset_x = BOARD_LCD_H_RES - dy - oh;
        op.out.block_offset_y = dx;
    }
    return ppa_do_scale_rotate_mirror(s_ppa_blit, &op);
}

esp_err_t display_blit(const uint16_t *px, int w, int h, int stride, int dx, int dy, int dw, int dh)
{
    return blit(px, stride, h, 0, 0, w, h, dx, dy, dw, dh);
}

esp_err_t display_blit_part(const uint16_t *px, int stride, int ph, int bx, int by, int bw, int bh, int dx, int dy)
{
    return blit(px, stride, ph, bx, by, bw, bh, dx, dy, bw, bh);
}

const uint16_t *display_fb(int which)
{
    return s_fb;   // one portrait frame buffer (what the panel shows)
}
