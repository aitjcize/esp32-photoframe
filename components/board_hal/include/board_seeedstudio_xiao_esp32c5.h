#ifndef BOARD_SEEEDSTUDIO_XIAO_ESP32C5_H
#define BOARD_SEEEDSTUDIO_XIAO_ESP32C5_H

#include "driver/gpio.h"

// A Seeed Studio XIAO ESP32-C5 wired to a Waveshare 7.3" e-Paper HAT (E).
// The wiring keeps D9 (MISO) and D5 free for a microSD module on the same bus,
// and avoids the strapping pins (D2 = GPIO25, D3 = GPIO7, BOOT = GPIO28).

// Board Info
#define BOARD_HAL_NAME "seeedstudio_xiao_esp32c5"
#define BOARD_HAL_TYPE BOARD_TYPE_SEEEDSTUDIO_XIAO_ESP32C5

// Button Definitions: only LP GPIOs (GPIO0-6) can wake the ESP32-C5 from deep
// sleep, so BOOT (GPIO28) cannot. D0 takes an optional button to GND; with
// nothing fitted its held pull-up keeps it idle.
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_1  // D0
#define BOARD_HAL_WAKEUP_KEY_NAME "D0 button"
#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// SPI Pins
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_8   // D8
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_10  // D10
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_NC

// E-Paper Display Pins
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_0     // D1
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_11    // D6
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_23   // D4
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_12  // D7

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_LANDSCAPE

#endif  // BOARD_SEEEDSTUDIO_XIAO_ESP32C5_H
