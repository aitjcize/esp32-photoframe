#include <time.h>

#include "board_hal_companion.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sleep_record.h"
#include "wake_scheduler.h"

static const char *TAG = "wake_companion";

// RTC memory is lost with the power, so the state lives in NVS meanwhile. The
// RTC scheduler's copy is used while running: it outlives a restart, and the
// deep sleep that stands in when the companion doesn't cut the power.
static time_t s_wake_at;

static bool companion_powered_on(void)
{
    // It keeps giving its last reason across our own restarts
    return esp_reset_reason() == ESP_RST_POWERON;
}

static wake_state_t *companion_state(void)
{
    return wake_scheduler_rtc.state();
}

static time_t companion_begin(void)
{
    s_wake_at = 0;
    sleep_record_t record;
    if (!companion_powered_on() || !sleep_record_load(&record)) {
        return 0;
    }
    *companion_state() = (wake_state_t){
        .target = record.target,
        .network_retry_after = record.retry_after,
        .network_failures = record.failures,
    };
    return sleep_record_clock(&record, board_hal_get_wake(), board_hal_get_alarm_left(),
                              esp_timer_get_time() / 1000000);
}

static wake_cause_t companion_cause(void)
{
    if (!companion_powered_on()) {
        return wake_scheduler_rtc.cause();
    }
    board_hal_wake_t wake = board_hal_get_wake();
    return (wake_cause_t){
        .timer = wake == BOARD_HAL_WAKE_TIMER,
        .key = wake == BOARD_HAL_WAKE_BUTTON,
        .low_battery = wake == BOARD_HAL_WAKE_LOW_BATTERY,
    };
}

static void companion_arm(uint32_t seconds)
{
    s_wake_at = time(NULL) + seconds;
    wake_scheduler_rtc.arm(seconds);
}

static void companion_sleep(void)
{
    const wake_state_t *state = companion_state();
    sleep_record_t record = {
        .target = state->target,
        .retry_after = state->network_retry_after,
        .failures = state->network_failures,
    };
    uint32_t delay = 0;
    if (s_wake_at != 0) {
        time_t now = time(NULL);
        delay = sleep_record_alarm_delay(s_wake_at, now);
        record.alarm_at = now + delay;
    }
    sleep_record_save(&record);

    ESP_LOGI(TAG, "Powering off, alarm in %lu s", (unsigned long) delay);
    board_hal_power_off(delay);

    ESP_LOGW(TAG, "Power still on, using deep sleep instead");
    wake_scheduler_rtc.sleep();
}

const wake_scheduler_t wake_scheduler_companion = {
    .begin = companion_begin,
    .state = companion_state,
    .cause = companion_cause,
    .arm = companion_arm,
    .sleep = companion_sleep,
};
