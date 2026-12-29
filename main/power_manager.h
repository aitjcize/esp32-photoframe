#ifndef POWER_MANAGER_H
#define POWER_MANAGER_H

#include <stdbool.h>
#include <time.h>

#include "esp_err.h"

typedef enum {
    WAKEUP_SOURCE_NONE,           // Not a deep sleep wakeup (cold boot, reset, etc.)
    WAKEUP_SOURCE_TIMER,          // Timer wakeup (auto-rotate)
    WAKEUP_SOURCE_BOOT_BUTTON,    // BOOT/WAKEUP button pressed
    WAKEUP_SOURCE_ROTATE_BUTTON,  // ROTATE button pressed
    WAKEUP_SOURCE_CLEAR_BUTTON,   // CLEAR button pressed
    WAKEUP_SOURCE_EXT1_UNKNOWN,   // EXT1 wakeup from unknown GPIO
} wakeup_source_t;

// Stack for a task that calls power_manager_enter_sleep: the HTTPS notify to
// Home Assistant can take ~5 KB (#179)
#define POWER_MANAGER_SLEEP_TASK_STACK 8192

esp_err_t power_manager_init(void);

// On a board with BOARD_HAL_BATTERY_CUTOFF_MV: go back to sleep, without
// returning, if the battery is below it. Call right after board_hal_init().
void power_manager_protect_battery(void);
void power_manager_enter_sleep(void);
void power_manager_enter_sleep_with_timer(uint32_t sleep_time_sec);
void power_manager_reset_sleep_timer(void);

// Override the auto-sleep timeout at runtime (seconds).
//
// Resets the running countdown so the new value takes effect immediately.
// Used to extend the window during out-of-box provisioning.
void power_manager_set_auto_sleep_timeout(uint32_t seconds);

// Run fn first whenever the frame is about to deep-sleep (NULL for none)
void power_manager_set_before_sleep(void (*fn)(void));
void power_manager_reset_rotate_timer(void);

// Seconds remaining until the boundary this timer wake was targeting.
//
// Based on the current (possibly corrected) system time. If an external RTC
// restore or NTP sync pulled the clock backward, a positive value means the
// timer fired early due to RTC drift and the scheduled rotation time hasn't
// arrived yet. Returns 0 for non-timer wakes or once the boundary is reached.
int power_manager_get_seconds_until_wake_target(void);
// The time this wake's rotation is for (wake_policy_rotation_time)
time_t power_manager_get_rotation_time(void);
// Whether the network backoff holds a URL rotation at `at` (wake_policy_url_slot_held)
bool power_manager_url_slot_held(time_t at);

// Outcome of a scheduled wake's network work (#121). A failure arms the
// backoff (see network_backoff.h) that decides how many scheduled slots the
// next timer wake skips; a success -- a displayed image, a 304, a valid Home
// Assistant answer, a manual /api/rotate that reached the server -- clears
// it. Any wake that isn't a timer wake clears it too (power_manager_init:
// the owner is around, the hold is stale), and its own outcome is ignored
// here, so a button press can't arm a hold.
void power_manager_record_network_wake(bool succeeded);
wakeup_source_t power_manager_get_wakeup_source(void);
void power_manager_set_deep_sleep_enabled(bool enabled);

// Take back what the last sleep kept. Call before power_manager_init().
//
// @return whether that set the clock: approximate, so still sync it. False
// where the clock runs through sleep.
bool power_manager_restore_clock(void);

// A companion powered the frame only because the battery ran low
bool power_manager_woke_on_low_battery(void);

#endif
