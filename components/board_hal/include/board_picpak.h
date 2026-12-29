#ifndef BOARD_PICPAK_H
#define BOARD_PICPAK_H

#include "driver/gpio.h"
#include "hal/adc_types.h"

// PicPak: ESP32-C3 (no PSRAM) with 32MB of flash and a 4.2" panel in black,
// white, yellow and red. The maker publishes nothing, so this follows the
// notes its owners took from the frame and its firmware
// (github.com/faultoverload/open-PicPak, documentation/device.md).

// Board Info
#define BOARD_HAL_NAME "picpak"
#define BOARD_HAL_TYPE BOARD_TYPE_PICPAK

// The one button, active low. It sits on the battery's voltage divider, which
// is read through the same pin: its pull-up is off during a reading, so the pad
// must not be latched. Held while USB is plugged in it enters download mode
// (GPIO2 is a boot strap).
#define BOARD_HAL_WAKEUP_KEY GPIO_NUM_2
#define BOARD_HAL_WAKEUP_KEY_NAME "button"
#define BOARD_HAL_WAKEUP_KEY_ON_BATTERY_ADC 1
#define BOARD_HAL_ROTATE_KEY GPIO_NUM_NC
#define BOARD_HAL_CLEAR_KEY GPIO_NUM_NC

// Battery: one LiPo cell. The divider leaves 1/1.45 of its voltage on the pin.
#define BOARD_HAL_BAT_ADC_CHANNEL ADC_CHANNEL_2
#define BOARD_HAL_BAT_DIVIDER 1.45f

// Below this on battery the frame only sleeps: PicPak's own firmware calls it
// empty, and the supply can't carry a refresh or WiFi for much longer.
#define BOARD_HAL_BATTERY_CUTOFF_MV 3200

// SPI bus of the panel. An LSM6DS3TR-C motion sensor shares it; its select pin
// is unknown, so it is left alone.
#define BOARD_HAL_SPI_SCLK_PIN GPIO_NUM_6
#define BOARD_HAL_SPI_MOSI_PIN GPIO_NUM_3

// E-Paper Display Pins. The panel's power is not switched.
#define BOARD_HAL_EPD_CS_PIN GPIO_NUM_9
#define BOARD_HAL_EPD_DC_PIN GPIO_NUM_8
#define BOARD_HAL_EPD_RST_PIN GPIO_NUM_10
#define BOARD_HAL_EPD_BUSY_PIN GPIO_NUM_20

// Status LED (active-high), on UART0's TX pin: the console is on USB
#define BOARD_HAL_LED_PIN GPIO_NUM_21

// Display Configuration
#define BOARD_HAL_DISPLAY_ROTATION_DEG 0
#define BOARD_HAL_DEFAULT_ORIENTATION DISPLAY_ORIENTATION_LANDSCAPE

#endif  // BOARD_PICPAK_H
