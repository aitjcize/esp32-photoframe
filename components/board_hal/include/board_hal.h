#pragma once

#include <hal/gpio_types.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>

#include "board_hal_companion.h"
#include "driver/gpio.h"
#include "epaper.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BOARD_HAL_DISPLAY_WIDTH epaper_get_width()
#define BOARD_HAL_DISPLAY_HEIGHT epaper_get_height()

typedef enum {
    BOARD_TYPE_WAVESHARE_PHOTOPAINTER,
    BOARD_TYPE_SEEEDSTUDIO_XIAO_EE02,
    BOARD_TYPE_SEEEDSTUDIO_XIAO_EE03,
    BOARD_TYPE_SEEEDSTUDIO_XIAO_EE04,
    BOARD_TYPE_SEEEDSTUDIO_RETERMINAL_E1002,
    BOARD_TYPE_SEEEDSTUDIO_RETERMINAL_E1003,
    BOARD_TYPE_SEEEDSTUDIO_RETERMINAL_E1004,
    BOARD_TYPE_M5STACK_M5PAPER_V11,
    BOARD_TYPE_SEEEDSTUDIO_RETERMINAL_E1001,
    BOARD_TYPE_GENERIC_ESP32S3,
    BOARD_TYPE_SEEEDSTUDIO_XIAO_ESP32C5,
    BOARD_TYPE_SEEEDSTUDIO_XIAO_EE05,
    BOARD_TYPE_BLOOMIN8_133_GEN1,
    BOARD_TYPE_BLOOMIN8_133_GEN2,
    BOARD_TYPE_SEEEDSTUDIO_RETERMINAL_STICKY,
    BOARD_TYPE_PAPERLESSPAPER_OPENPAPER7,
    BOARD_TYPE_PICPAK,
    BOARD_TYPE_WAVESHARE_EPAPER_133E6,
    BOARD_TYPE_UNKNOWN
} board_type_t;

#ifdef CONFIG_BOARD_DRIVER_WAVESHARE_PHOTOPAINTER_73
#include "board_waveshare_photopainter_73.h"
#elif defined(CONFIG_BOARD_DRIVER_WAVESHARE_EPAPER_133E6)
#include "board_waveshare_epaper_133e6.h"
#elif defined(CONFIG_BOARD_DRIVER_BLOOMIN8_133_GEN1)
#include "board_bloomin8_133_gen1.h"
#elif defined(CONFIG_BOARD_DRIVER_BLOOMIN8_133_GEN2)
#include "board_bloomin8_133_gen2.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE02)
#include "board_seeedstudio_xiao_ee02.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE03)
#include "board_seeedstudio_xiao_ee03.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE04)
#include "board_seeedstudio_xiao_ee04.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_EE05)
#include "board_seeedstudio_xiao_ee05.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1001)
#include "board_seeedstudio_reterminal_e1001.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1002)
#include "board_seeedstudio_reterminal_e1002.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1003)
#include "board_seeedstudio_reterminal_e1003.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_E1004)
#include "board_seeedstudio_reterminal_e1004.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_RETERMINAL_STICKY)
#include "board_seeedstudio_reterminal_sticky.h"
#elif defined(CONFIG_BOARD_DRIVER_M5STACK_M5PAPER_V11)
#include "board_m5stack_m5paper_v11.h"
#elif defined(CONFIG_BOARD_DRIVER_GENERIC_ESP32S3)
#include "board_generic_esp32s3.h"
#elif defined(CONFIG_BOARD_DRIVER_SEEEDSTUDIO_XIAO_ESP32C5)
#include "board_seeedstudio_xiao_esp32c5.h"
#elif defined(CONFIG_BOARD_DRIVER_PAPERLESSPAPER_OPENPAPER7)
#include "board_paperlesspaper_openpaper7.h"
#elif defined(CONFIG_BOARD_DRIVER_PICPAK)
#include "board_picpak.h"
#else
// Default definitions if no board selected (fallback)
#error "No board selected! Please define CONFIG_BOARD_DRIVER_..."
#endif

// The key to hold, while the frame is awake, to set up WiFi again
#ifndef BOARD_HAL_WIFI_SETUP_KEY_NAME
#define BOARD_HAL_WIFI_SETUP_KEY_NAME BOARD_HAL_WAKEUP_KEY_NAME
#endif

// The selected panel's color model, reported to the server (it picks the
// dithering palette): "spectra6", "gc16", "gc4", "bw" or "bwry"
#define BOARD_HAL_DISPLAY_TYPE epaper_get_display_type()

// The panels this board can drive, its default first
//
// A board built around one panel lists just that one; a driver board that
// takes several (the XIAO EE03, EE04 and EE05) lists each, and the owner picks.
//
// @param[out] count How many
// @return The list
const epaper_panel_t *const *board_hal_get_panels(size_t *count);

// Initialize the Board HAL
//
// @return esp_err_t ESP_OK on success
esp_err_t board_hal_init(void);

// Waking over Bluetooth: a board defines BOARD_HAL_BT_WAKE_PINS if the owner
// can configure it (with BOARD_HAL_BT_WAKE_BUILTIN if the radio is on the
// board), or BOARD_HAL_BT_WAKE_FIXED if a built-in radio is always on.
#if defined(BOARD_HAL_BT_WAKE_FIXED) && defined(BOARD_HAL_BT_WAKE_PINS)
#error "Bluetooth wake is either fixed or configurable"
#endif

#ifdef BOARD_HAL_BT_WAKE_BUILTIN
// Apply the saved setting on boot or immediately after a successful change.
void board_hal_set_bt_power(bool enabled);
#endif

// Prepare the system for deep sleep
//
// This function should be called just before esp_deep_sleep_start().
// It handles PMIC-specific shutdown sequences (e.g. disabling rails).
//
// @return esp_err_t ESP_OK on success
esp_err_t board_hal_prepare_for_sleep(void);

// Is battery connected
//
// @return true if connected, false otherwise
bool board_hal_is_battery_connected(void);

// Get battery percentage
//
// @return int Battery percentage (0-100), or -1 if unknown
int board_hal_get_battery_percent(void);

// Get battery voltage in millivolts
//
// @return int Battery voltage in mV, or -1 if unknown
int board_hal_get_battery_voltage(void);

// Check if battery is currently charging
//
// @return true if charging, false otherwise
bool board_hal_is_charging(void);

// Check if USB power is connected
//
// @return true if USB connected, false otherwise
bool board_hal_is_usb_connected(void);

// Get ambient temperature (if sensor available)
//
// @param[out] t Pointer to float to store temperature in Celsius
// @return esp_err_t ESP_OK on success, ESP_ERR_NOT_SUPPORTED if no sensor
esp_err_t board_hal_get_temperature(float *t);

// Get ambient humidity (if sensor available)
//
// @param[out] h Pointer to float to store humidity in %RH
// @return esp_err_t ESP_OK on success, ESP_ERR_NOT_SUPPORTED if no sensor
esp_err_t board_hal_get_humidity(float *h);

// Initialize the external RTC (if available)
//
// @return esp_err_t ESP_OK on success, ESP_ERR_NOT_SUPPORTED if no RTC, or other error
esp_err_t board_hal_rtc_init(void);

// Get time from external RTC
//
// @param[out] t Time value to populate
// @return esp_err_t ESP_OK on success
esp_err_t board_hal_rtc_get_time(time_t *t);

// Set time to external RTC
//
// @param t Time value to set
// @return esp_err_t ESP_OK on success
esp_err_t board_hal_rtc_set_time(time_t t);

// Check if external RTC is available/initialized
//
// @return true if available
bool board_hal_rtc_is_available(void);

typedef enum {
    BOARD_HAL_LED_POWER,     // Power/status indicator (red on waveshare, no-op if not present)
    BOARD_HAL_LED_ACTIVITY,  // Activity indicator (green on waveshare, single LED on reterminal)
} board_hal_led_t;

// Set an onboard LED state
//
// @param led Which LED to control
// @param on true to turn LED on, false to turn off
void board_hal_led_set(board_hal_led_t led, bool on);

#ifdef __cplusplus
}
#endif
