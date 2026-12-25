#pragma once

// Boards whose companion MCU cuts the ESP32's power between wakes define
// BOARD_HAL_COMPANION_POWER. Nothing in RTC memory survives that, the clock
// included, and the wake cause comes from the companion.

#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BOARD_HAL_WAKE_POWER_ON,  // first power, a reset, or no answer
    BOARD_HAL_WAKE_TIMER,
    BOARD_HAL_WAKE_BUTTON,
    BOARD_HAL_WAKE_LOW_BATTERY,
} board_hal_wake_t;

typedef enum {
    BOARD_HAL_REQUEST_NONE,
    BOARD_HAL_REQUEST_SLEEP,
    BOARD_HAL_REQUEST_WIFI_SETUP,
} board_hal_request_t;

// Why the companion powered the chip. Meaningful only after a power-on reset:
// the companion keeps giving the same answer across a software restart.
board_hal_wake_t board_hal_get_wake(void);

// Seconds left on the companion's alarm at boot; 0 once fired or if none
uint32_t board_hal_get_alarm_left(void);

// What the user asked for through the companion's key since the last call
board_hal_request_t board_hal_take_request(void);

// Address of the companion's own radio, which listens while the frame is off
// and always powers it on for a client's wake pulse (docs/API.md).
//
// @return "AA:BB:CC:DD:EE:FF", or "" if it did not say
const char *board_hal_get_bt_wake_mac(void);

// Name that radio, at most 18 characters. The companion keeps it.
void board_hal_set_bt_wake_name(const char *name);

// Have the companion cut the power, and restore it after `wake_seconds`
// (0: only a key does). With a flat battery it stays off until it is charged or
// a key is pressed. Call after board_hal_prepare_for_sleep().
//
// @return only if the power stayed on
esp_err_t board_hal_power_off(uint32_t wake_seconds);

#ifdef __cplusplus
}
#endif
