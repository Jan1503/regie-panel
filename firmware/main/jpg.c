// Hardware JPEG decode and PPA scaling (see jpg.h).
#include <string.h>
#include <stdlib.h>
#include "jpg.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "driver/jpeg_decode.h"
#include "driver/ppa.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "jpg";
static jpeg_decoder_handle_t s_dec;
static ppa_client_handle_t s_ppa;
static SemaphoreHandle_t s_mx;
static uint8_t *s_in;          // DMA-able copy of the compressed picture
static size_t s_in_cap;

esp_err_t jpg_init(void)
{
    if (s_dec) return ESP_OK;
    s_mx = xSemaphoreCreateMutex();
    jpeg_decode_engine_cfg_t cfg = { .intr_priority = 0, .timeout_ms = 200 };
    esp_err_t err = jpeg_new_decoder_engine(&cfg, &s_dec);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "decoder: %s", esp_err_to_name(err));
        return err;
    }
    ppa_client_config_t pc = { .oper_type = PPA_OPERATION_SRM, .max_pending_trans_num = 4 };   // the picture task, the wall and the camera scale at the same time
    err = ppa_register_client(&pc, &s_ppa);
    if (err != ESP_OK) ESP_LOGE(TAG, "PPA: %s", esp_err_to_name(err));
    return err;
}

static bool ensure(jpg_img_t *img, size_t bytes)
{
    bytes = (bytes + 127) & ~(size_t)127;   // DMA buffers: whole cache lines
    if (img->px && img->cap >= bytes) return true;
    free(img->px);
    img->px = heap_caps_aligned_calloc(128, 1, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_DMA);
    img->cap = img->px ? bytes : 0;
    return img->px != NULL;
}

void jpg_free(jpg_img_t *img)
{
    free(img->px);
    memset(img, 0, sizeof(*img));
}

bool jpg_size(const uint8_t *data, size_t len, int *w, int *h)
{
    jpeg_decode_picture_info_t info;
    if (jpeg_decoder_get_info(data, len, &info) != ESP_OK) return false;
    *w = info.width;
    *h = info.height;
    return true;
}

// The hardware decoder refuses sizes like 182x205 (w*h not a multiple of 8). The data always holds whole
// MCUs, so the frame header may name the size rounded up to them: the decoder then fills the edge blocks too,
// and the caller keeps the real size with the padded width as stride.
static void pad_sof(uint8_t *d, size_t len)
{
    size_t i = 2;
    while (i + 4 < len) {
        if (d[i] != 0xFF) return;
        uint8_t m = d[i + 1];
        if (m == 0xFF) { i++; continue; }
        size_t sl = (d[i + 2] << 8) | d[i + 3];
        if (m == 0xC0 || m == 0xC1) {
            if (i + 10 > len || sl < 8) return;
            int n = d[i + 9], hm = 1, vm = 1;
            for (int c = 0; c < n && i + 12 + c * 3 < len; c++) {
                int s = d[i + 11 + c * 3];
                if ((s >> 4) > hm) hm = s >> 4;
                if ((s & 15) > vm) vm = s & 15;
            }
            int h = (d[i + 5] << 8) | d[i + 6], w = (d[i + 7] << 8) | d[i + 8];
            int mw = hm * 8, mh = vm * 8;
            int pw = (w + mw - 1) / mw * mw, ph = (h + mh - 1) / mh * mh;
            if ((w * h) % 8 == 0) return;
            d[i + 5] = ph >> 8;
            d[i + 6] = ph & 0xFF;
            d[i + 7] = pw >> 8;
            d[i + 8] = pw & 0xFF;
            return;
        }
        if (m == 0xDA) return;
        i += 2 + sl;
    }
}

esp_err_t jpg_decode(const uint8_t *data, size_t len, jpg_img_t *out)
{
    if (!s_dec || len < 4) return ESP_ERR_INVALID_STATE;
    if (data[0] != 0xFF || data[1] != 0xD8) return ESP_ERR_NOT_SUPPORTED;   // not a JPEG (PNG, WebP, a page)
    jpeg_decode_picture_info_t info;
    esp_err_t err = jpeg_decoder_get_info(data, len, &info);
    if (err != ESP_OK) return err;
    if (info.width < 1 || info.height < 1 || info.width > 4096 || info.height > 4096) return ESP_ERR_INVALID_SIZE;
    // Output in whole MCUs: 16 for 4:2:0, 8 (rows) / 16 (columns) for 4:2:2, 8 for 4:4:4 and grey.
    int aw = (info.width + 15) & ~15, ah = (info.height + 15) & ~15;
    size_t bytes = (size_t)aw * ah * 2;
    if (!ensure(out, bytes)) return ESP_ERR_NO_MEM;
    xSemaphoreTake(s_mx, portMAX_DELAY);
    if (s_in_cap < len) {
        free(s_in);
        jpeg_decode_memory_alloc_cfg_t mc = { .buffer_direction = JPEG_DEC_ALLOC_INPUT_BUFFER };
        size_t got = 0;
        s_in = jpeg_alloc_decoder_mem(len + 4096, &mc, &got);
        s_in_cap = s_in ? got : 0;
    }
    if (!s_in) {
        xSemaphoreGive(s_mx);
        return ESP_ERR_NO_MEM;
    }
    memcpy(s_in, data, len);
    pad_sof(s_in, len);
    jpeg_decode_cfg_t dc = {
        .output_format = JPEG_DECODE_OUT_FORMAT_RGB565,
        .rgb_order = JPEG_DEC_RGB_ELEMENT_ORDER_BGR,
        .conv_std = JPEG_YUV_RGB_CONV_STD_BT601,
    };
    uint32_t outsz = 0;
    err = jpeg_decoder_process(s_dec, &dc, s_in, len, (uint8_t *)out->px, out->cap, &outsz);
    xSemaphoreGive(s_mx);
    if (err != ESP_OK) return err;
    out->w = info.width;
    out->h = info.height;
    // The decoder writes rows of the padded width.
    out->stride = aw;
    if (outsz && outsz / 2 / ah >= (uint32_t)info.width && outsz / 2 / ah < (uint32_t)aw) out->stride = outsz / 2 / ah;
    return ESP_OK;
}

esp_err_t jpg_scale(const jpg_img_t *src, jpg_img_t *dst, int w, int h, bool cover)
{
    if (!s_ppa || !src->px) return ESP_ERR_INVALID_STATE;
    float sx = (float)w / src->w, sy = (float)h / src->h;
    float s = cover ? (sx > sy ? sx : sy) : (sx < sy ? sx : sy);
    // The PPA scales in steps of 1/16 and at most 16x down... and up to 256x up.
    if (s < 1.0f / 16) s = 1.0f / 16;
    s = (int)(s * 16) / 16.0f;
    if (s < 1.0f / 16) s = 1.0f / 16;
    int bw = src->w, bh = src->h, bx = 0, by = 0;
    int ow = (int)(bw * s), oh = (int)(bh * s);
    if (cover) {
        // Take the middle of the source that fills w x h.
        if (ow > w) { bw = (int)(w / s); bx = (src->w - bw) / 2; }
        if (oh > h) { bh = (int)(h / s); by = (src->h - bh) / 2; }
        ow = (int)(bw * s);
        oh = (int)(bh * s);
    }
    if (ow > w) ow = w;
    if (oh > h) oh = h;
    if (ow < 1 || oh < 1) return ESP_ERR_INVALID_SIZE;
    int dstride = (ow + 1) & ~1;   // even rows: 4-byte aligned for LVGL
    if (!ensure(dst, (size_t)dstride * oh * 2 + 256)) return ESP_ERR_NO_MEM;
    ppa_srm_oper_config_t op = {
        .in = {
            .buffer = src->px,
            .pic_w = src->stride, .pic_h = src->h,
            .block_w = bw, .block_h = bh,
            .block_offset_x = bx, .block_offset_y = by,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .out = {
            .buffer = dst->px,
            .buffer_size = dst->cap,
            .pic_w = dstride, .pic_h = oh,
            .block_offset_x = 0, .block_offset_y = 0,
            .srm_cm = PPA_SRM_COLOR_MODE_RGB565,
        },
        .rotation_angle = PPA_SRM_ROTATION_ANGLE_0,
        .scale_x = s, .scale_y = s,
        .mode = PPA_TRANS_MODE_BLOCKING,
    };
    // The block that comes out must fit: trim the source block by what rounding added.
    while ((int)(op.in.block_w * s) > dstride && op.in.block_w > 1) op.in.block_w--;
    while ((int)(op.in.block_h * s) > oh && op.in.block_h > 1) op.in.block_h--;
    esp_err_t err = ppa_do_scale_rotate_mirror(s_ppa, &op);
    if (err != ESP_OK) return err;
    dst->w = (int)(op.in.block_w * s);
    dst->h = (int)(op.in.block_h * s);
    if (dst->w > ow) dst->w = ow;
    if (dst->h > oh) dst->h = oh;
    dst->stride = dstride;
    return ESP_OK;
}
