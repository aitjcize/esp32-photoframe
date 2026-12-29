#ifndef BOARD_WAVESHARE_EPAPER_133E6_H
#define BOARD_WAVESHARE_EPAPER_133E6_H

#include "driver/gpio.h"
#include "hal/adc_types.h"

// Waveshare ESP32-S3-ePaper-13.3E6: a driver board (ESP32-S3-WROOM-2-N32R16V,
// octal flash) with a bare 13.3" Spectra 6 panel. Pins follow Waveshare's
// schematic and examples (github.com/waveshareteam/ESP32-S3-ePaper-13.3E6).

// Board Info
#define BOARD_HAL_NAME "waveshare_epaper_133e6"
#define BOARD_HAL_TYPE BOARD_TYPE_WAVESHARE_EPAPER_133E6

// Button Definitions. The other button is RESET.
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_0  // BOOT button
#define BOARD_HAL_WAKEUP_KEY_NAME "BOOT button"
#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// SPI Pins
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_9
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_46

// E-Paper Display Pins (two controllers)
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_11
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_10
#define BOARD_HAL_EPD_CS1_PIN GPIO_NUM_3
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_2
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_12
#define BOARD_HAL_EPD_ENABLE_PIN GPIO_NUM_1  // panel's own 3.3 V converter

// SD Card Pins (SDIO 4-bit). The card is always powered.
#define BOARD_HAL_SD_CLK_PIN GPIO_NUM_6
#define BOARD_HAL_SD_CMD_PIN GPIO_NUM_7
#define BOARD_HAL_SD_D0_PIN GPIO_NUM_5
#define BOARD_HAL_SD_D1_PIN GPIO_NUM_4
#define BOARD_HAL_SD_D2_PIN GPIO_NUM_16
#define BOARD_HAL_SD_D3_PIN GPIO_NUM_15

// Battery: one LiPo cell on a 2M/1M divider (GPIO8), and an ETA6098 charger
#define BOARD_HAL_BAT_ADC_CHANNEL ADC_CHANNEL_7
#define BOARD_HAL_BAT_DIVIDER 3.0f
// Open drain: low while charging, released when done or without USB power
#define BOARD_HAL_CHARGE_STATE_PIN GPIO_NUM_38

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_PORTRAIT

#endif  // BOARD_WAVESHARE_EPAPER_133E6_H
