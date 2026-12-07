// Waveshare ESP32-P4-NANO-WIFI6-DB (KIT-D) with 10.1-DSI-TOUCH-A.
// Pins from Waveshare's hardware guide and BSP (github.com/waveshareteam/ESP32-P4-NANO-WIFI6-DB),
// checked against the board on 2026-12-04. See docs/p4-kit-d.md.
#pragma once

#include "driver/gpio.h"
#include "driver/i2c_master.h"

// Shared I2C bus: ES8311 0x18, GT911 0x5D/0x14, backlight controller 0x45, camera SCCB
#define BOARD_I2C_PORT        1
#define BOARD_I2C_SDA         GPIO_NUM_7
#define BOARD_I2C_SCL         GPIO_NUM_8
#define BOARD_I2C_HZ          400000

// ES8311 codec + speaker amplifier
#define BOARD_I2S_PORT        1
#define BOARD_I2S_MCLK        GPIO_NUM_13
#define BOARD_I2S_BCLK        GPIO_NUM_12
#define BOARD_I2S_WS          GPIO_NUM_10
#define BOARD_I2S_DOUT        GPIO_NUM_9   // P4 -> ES8311 DSDIN
#define BOARD_I2S_DIN         GPIO_NUM_11  // ES8311 ASDOUT -> P4
#define BOARD_PA_EN           GPIO_NUM_53  // active high
#define BOARD_ES8311_ADDR     0x18

// 10.1" MIPI-DSI panel, JD9365, portrait 800x1280, 2 lanes
#define BOARD_LCD_H_RES       800
#define BOARD_LCD_V_RES       1280
// The UI runs in landscape; display.c rotates with the PPA (see there)
#define BOARD_UI_W            1280
#define BOARD_UI_H            800
#define BOARD_DSI_LANES       2
#define BOARD_DSI_LANE_MBPS   1000  // burst mode: anything above 2 x 640 (RGB565 at 80 MHz) plus headers works; 1500 flashed turquoise often, 1200 less: slower is safer
#define BOARD_DSI_PHY_LDO     3     // LDO_VO3 feeds VDD_MIPI_DPHY
#define BOARD_DSI_PHY_MV      2500
#define BOARD_BL_ADDR         0x45  // backlight controller on I2C
#define BOARD_BL_REG          0x96  // brightness 0..255

// Ethernet: internal EMAC + IP101GRI, PHY address 1, 50 MHz REF_CLK from the PHY
#define BOARD_ETH_PHY_ADDR    1
#define BOARD_ETH_MDC         31
#define BOARD_ETH_MDIO        52
#define BOARD_ETH_PHY_RST     51
#define BOARD_ETH_REF_CLK     50
#define BOARD_ETH_TX_EN       49
#define BOARD_ETH_TXD0        34
#define BOARD_ETH_TXD1        35
#define BOARD_ETH_CRS_DV      28
#define BOARD_ETH_RXD0        29
#define BOARD_ETH_RXD1        30

i2c_master_bus_handle_t board_i2c(void);
