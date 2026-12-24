#ifndef BOARD_GENERIC_ESP32S3_H
#define BOARD_GENERIC_ESP32S3_H

#include "driver/gpio.h"

// An ESP32-S3 dev board (DevKitC-1 N16R8 or a clone) wired to a Waveshare
// e-Paper HAT, on the PhotoPainter's pins (#93)

// Board Info
#define BOARD_HAL_NAME "generic_esp32s3"
#define BOARD_HAL_TYPE BOARD_TYPE_GENERIC_ESP32S3

// Button Definitions: a dev board has BOOT and RESET only
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_0
#define BOARD_HAL_WAKEUP_KEY_NAME "BOOT button"
// Wake button first, then unused RTC GPIOs (check pad access on the actual board).
#define BOARD_HAL_BT_WAKE_PINS                                         \
    {                                                                  \
        BOARD_HAL_WAKEUP_KEY, 1, 2, 4, 5, 6, 7, 14, 15, 16, 17, 18, 21 \
    }

#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// SPI Pins
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_10
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_11
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_NC

// E-Paper Display Pins
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_8
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_9
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_12
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_13

// The WS2812 some boards fit lights white at power-up: GPIO48 on the
// DevKitC-1 v1.0 and most clones, GPIO38 on v1.1
#define BOARD_HAL_RGB_LED_PIN GPIO_NUM_48
#define BOARD_HAL_RGB_LED_PIN_V11 GPIO_NUM_38

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_LANDSCAPE

#endif  // BOARD_GENERIC_ESP32S3_H
