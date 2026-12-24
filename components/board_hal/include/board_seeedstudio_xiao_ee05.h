#ifndef BOARD_SEEEDSTUDIO_XIAO_EE05_H
#define BOARD_SEEEDSTUDIO_XIAO_EE05_H

#include "driver/gpio.h"

// Board Info
#define BOARD_HAL_NAME "seeedstudio_xiao_ee05"
#define BOARD_HAL_TYPE BOARD_TYPE_SEEEDSTUDIO_XIAO_EE05

// Button Definitions
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_8  // Button 3
#define BOARD_HAL_WAKEUP_KEY_NAME "Button 3"
// Button 3, then spare RTC inputs on J2 (I2C) and J4 (SPI).
#define BOARD_HAL_BT_WAKE_PINS                 \
    {                                          \
        BOARD_HAL_WAKEUP_KEY, 5, 6, 11, 12, 13 \
    }

#define BOARD_HAL_ROTATE_KEY GPIO_NUM_2  // Button 1
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_3   // Button 2

#define BOARD_HAL_VBAT_ADC_ENABLE_PIN GPIO_NUM_39  // D12, ADC_EN

// SPI Pins
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_7
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_9
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_NC

// E-Paper Display Pins (Seeed EE05 24-pin)
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_10
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_44
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_38
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_4
#define BOARD_HAL_EPD_ENABLE_PIN GPIO_NUM_43

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_LANDSCAPE

#endif  // BOARD_SEEEDSTUDIO_XIAO_EE05_H
