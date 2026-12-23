#pragma once

#include "driver/gpio.h"

// Provisional wiring from Bloomin8 133 v1.8.46 b1227 (S3, not 133C5).
#define BOARD_HAL_NAME "bloomin8_133_gen1"
#define BOARD_HAL_TYPE BOARD_TYPE_BLOOMIN8_133_GEN1
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_8
#define BOARD_HAL_WAKEUP_KEY_NAME "Wake button"
#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// The factory radio has a dedicated, inverted wake input.
#define BOARD_HAL_BT_WAKE_PINS \
    {                          \
        GPIO_NUM_3             \
    }
#define BOARD_HAL_BT_WAKE_BUILTIN
#define BOARD_HAL_BT_ENABLE_PIN GPIO_NUM_47
#define BOARD_HAL_AUX_ENABLE_PIN GPIO_NUM_6

#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_12
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_11
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_NC
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_10
#define BOARD_HAL_EPD_CS1_PIN GPIO_NUM_15
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_16
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_17
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_18
#define BOARD_HAL_EPD_ENABLE_PIN GPIO_NUM_7
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
