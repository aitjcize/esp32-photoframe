#pragma once

#include "driver/gpio.h"

// Wiring from the 133C5 v1.1.13 firmware: an ESP32-C5HR8 whose power, keys
// and alarm belong to a Nations N32 on UART1.
#define BOARD_HAL_NAME "bloomin8_133_gen2"
#define BOARD_HAL_TYPE BOARD_TYPE_BLOOMIN8_133_GEN2

// The power button is the N32's; it reports presses over the UART
#define BOARD_HAL_COMPANION_POWER
// Its radio always listens for the pulse that wakes the frame
#define BOARD_HAL_BT_WAKE_FIXED
// Its app slots have room for the client; other ESP32-C5 boards' may not
#define BOARD_HAL_TAILSCALE
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_NC
#define BOARD_HAL_WAKEUP_KEY_NAME "Power button"
#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// Light sleep would lose what the N32 sends
#define BOARD_HAL_DISABLE_AUTO_LIGHT_SLEEP

#define BOARD_HAL_N32_TX_PIN GPIO_NUM_4
#define BOARD_HAL_N32_RX_PIN GPIO_NUM_5
#define BOARD_HAL_STATUS_PIN GPIO_NUM_23
#define BOARD_HAL_POWER_HOLD_PIN GPIO_NUM_27  // high keeps the C5 powered

// Shared with the N32, which reads the gauge while the C5 is off
#define BOARD_HAL_I2C_SDA_PIN GPIO_NUM_7
#define BOARD_HAL_I2C_SCL_PIN GPIO_NUM_6

#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_10
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_9
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_13
#define BOARD_HAL_EPD_CS1_PIN GPIO_NUM_2
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_3
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_14
#define BOARD_HAL_EPD_ENABLE_PIN GPIO_NUM_25

// The card shares the panel's clock and data lines
#define BOARD_HAL_SPI_MISO_PIN GPIO_NUM_8
#define BOARD_HAL_SD_CS_PIN GPIO_NUM_24
#define BOARD_HAL_SD_ENABLE_PIN GPIO_NUM_0  // active low
#define BOARD_HAL_SD_DETECT_PIN GPIO_NUM_1  // low with a card in

#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_PORTRAIT
