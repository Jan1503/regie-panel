// GT911 (the 10.1" panel's touch chip reports ID "927"). RST and INT are not wired: LVGL polls it over I2C.
// Coordinates are turned into the landscape UI frame by display_touch_map().
#include "touch.h"
#include "board.h"
#include "esp_log.h"
#include "esp_lcd_touch_gt911.h"
#include "esp_lvgl_port.h"
#include "display.h"

static const char *TAG = "touch";

// The GT911 reports portrait panel coordinates; the UI is landscape.
static void to_landscape(esp_lcd_touch_handle_t tp, uint16_t *x, uint16_t *y, uint16_t *strength,
                         uint8_t *point_num, uint8_t max_point_num)
{
    for (int i = 0; i < *point_num && i < max_point_num; i++) display_touch_map(&x[i], &y[i]);
}

esp_err_t touch_init(lv_display_t *disp)
{
    const uint8_t addrs[2] = { ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS, ESP_LCD_TOUCH_IO_I2C_GT911_ADDRESS_BACKUP };
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(board_i2c(), addrs[i], 50) != ESP_OK) continue;
        esp_lcd_panel_io_i2c_config_t io_cfg = ESP_LCD_TOUCH_IO_I2C_GT911_CONFIG();
        io_cfg.dev_addr = addrs[i];
        io_cfg.scl_speed_hz = BOARD_I2C_HZ;
        esp_lcd_panel_io_handle_t io = NULL;
        esp_err_t err = esp_lcd_new_panel_io_i2c(board_i2c(), &io_cfg, &io);
        if (err != ESP_OK) return err;
        esp_lcd_touch_io_gt911_config_t gt_cfg = { .dev_addr = addrs[i] };
        const esp_lcd_touch_config_t cfg = {
            .x_max = BOARD_LCD_H_RES,
            .y_max = BOARD_LCD_V_RES,
            .rst_gpio_num = GPIO_NUM_NC,
            .int_gpio_num = GPIO_NUM_NC,
            .driver_data = &gt_cfg,
            .process_coordinates = to_landscape,
        };
        esp_lcd_touch_handle_t tp = NULL;
        err = esp_lcd_touch_new_i2c_gt911(io, &cfg, &tp);
        if (err != ESP_OK) return err;
        const lvgl_port_touch_cfg_t tcfg = { .disp = disp, .handle = tp };
        if (!lvgl_port_add_touch(&tcfg)) return ESP_FAIL;
        ESP_LOGI(TAG, "GT911 at 0x%02X, attached to LVGL", addrs[i]);
        return ESP_OK;
    }
    ESP_LOGE(TAG, "no GT911 at 0x5D or 0x14");
    return ESP_ERR_NOT_FOUND;
}
