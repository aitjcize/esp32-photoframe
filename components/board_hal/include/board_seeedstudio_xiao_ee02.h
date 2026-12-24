#ifndef BOARD_SEEEDSTUDIO_XIAO_EE02_H
#define BOARD_SEEEDSTUDIO_XIAO_EE02_H

#include "driver/gpio.h"

// Board Info
#define BOARD_HAL_NAME "seeedstudio_xiao_ee02"
#define BOARD_HAL_TYPE BOARD_TYPE_SEEEDSTUDIO_XIAO_EE02

// Button Definitions
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_5  // Button 3
#define BOARD_HAL_WAKEUP_KEY_NAME "Button 3"
// Wake button first, then unused RTC GPIOs (check pad access on the actual board).
#define BOARD_HAL_BT_WAKE_PINS                   \
    {                                            \
        BOARD_HAL_WAKEUP_KEY, 14, 15, 16, 17, 18 \
    }

#define BOARD_HAL_ROTATE_KEY GPIO_NUM_2  // Button 1
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_3   // Button 2

// SPI Pins
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_7
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_9
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_NC

// E-Paper Display Pins (E-Ink ED2208-NCA / Seeed T133A01 13.3")
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_10
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_44
#define BOARD_HAL_EPD_CS1_PIN GPIO_NUM_41
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_38
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_4
#define BOARD_HAL_EPD_ENABLE_PIN GPIO_NUM_43

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_PORTRAIT

#endif  // BOARD_SEEEDSTUDIO_XIAO_EE02_H
