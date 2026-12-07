#include "board.h"
#include "esp_log.h"

static const char *TAG = "board";
static i2c_master_bus_handle_t s_bus;

i2c_master_bus_handle_t board_i2c(void)
{
    if (s_bus) return s_bus;
    const i2c_master_bus_config_t cfg = {
        .i2c_port = BOARD_I2C_PORT,
        .sda_io_num = BOARD_I2C_SDA,
        .scl_io_num = BOARD_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&cfg, &s_bus));

    // Log who answers on the shared bus: a quick sanity check of the wiring.
    char found[96] = "";
    int n = 0;
    for (uint8_t a = 0x08; a < 0x78; a++) {
        if (i2c_master_probe(s_bus, a, 20) == ESP_OK)
            n += snprintf(found + n, sizeof(found) - n, " 0x%02X", a);
    }
    ESP_LOGI(TAG, "I2C devices:%s", n ? found : " none");
    return s_bus;
}
