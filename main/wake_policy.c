#include "wake_policy.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "network_backoff.h"

static const char *TAG = "power_manager";

#define KEY_NONE (-1)

bt_wake_route_t wake_policy_bt_route(bool enabled, int gpio, int wake_key, bool wake_pressed)
{
    if (!enabled || gpio == KEY_NONE) {
        return BT_WAKE_BUTTONS_ONLY;
    }
    if (gpio != wake_key) {
        return BT_WAKE_DEDICATED;
    }
    return wake_pressed ? BT_WAKE_WAIT_RELEASE : BT_WAKE_BUTTONS_ONLY;
}

bt_wake_plan_t wake_policy_bt_plan(bt_wake_route_t route, int pin, bool high, bool active_low,
                                   uint64_t buttons)
{
    bt_wake_plan_t plan = {.ext1_mask = buttons};
    if (route == BT_WAKE_WAIT_RELEASE && pin >= 0 && pin < 64) {
        plan.arm_ext0 = true;
        plan.ext0_level = 1;
        plan.ext1_mask &= ~(1ULL << pin);
    } else if (route == BT_WAKE_DEDICATED) {
        // A missing release write must not trap the frame in a reboot loop.
        plan.arm_ext0 = high == active_low;
        plan.ext0_level = !active_low;
    }
    return plan;
}

wakeup_source_t wake_policy_source(bool timer, bool ext0, bool ext1, uint64_t ext1_pins,
                                   int wake_key, int rotate_key, int clear_key)
{
    if (timer) {
        return WAKEUP_SOURCE_TIMER;
    } else if (ext0) {
        // Both the original ESP32 Wake key and a BLE pulse start the web UI.
        return WAKEUP_SOURCE_BOOT_BUTTON;
    } else if (ext1) {
        if (wake_key != KEY_NONE && (ext1_pins & (1ULL << wake_key))) {
            return WAKEUP_SOURCE_BOOT_BUTTON;
        } else if (rotate_key != KEY_NONE && (ext1_pins & (1ULL << rotate_key))) {
            return WAKEUP_SOURCE_ROTATE_BUTTON;
        } else if (clear_key != KEY_NONE && (ext1_pins & (1ULL << clear_key))) {
            return WAKEUP_SOURCE_CLEAR_BUTTON;
        }
        return WAKEUP_SOURCE_EXT1_UNKNOWN;
    }
    return WAKEUP_SOURCE_NONE;
}

uint64_t wake_policy_ext1_mask(int wake_key, int rotate_key, int clear_key, bool wake_key_on_ext0,
                               bool clear_key_can_wake)
{
    uint64_t mask = 0;
    if (!wake_key_on_ext0 && wake_key != KEY_NONE) {
        mask |= (1ULL << wake_key);
    }
    if (rotate_key != KEY_NONE) {
        mask |= (1ULL << rotate_key);
    }
    if (clear_key_can_wake && clear_key != KEY_NONE) {
        // The ternary keeps the shift defined for GPIO_NUM_NC (-1)
        mask |= (1ULL << (clear_key < 0 ? 0 : clear_key));
    }
    return mask;
}

uint64_t wake_policy_wakeable_pins(uint64_t mask, bool (*can_wake)(int gpio))
{
    for (int gpio = 0; gpio < 64; gpio++) {
        if ((mask & (1ULL << gpio)) && !can_wake(gpio)) {
            mask &= ~(1ULL << gpio);
        }
    }
    return mask;
}

bool wake_policy_wifi_performance(bool deep_sleep_enabled, wakeup_source_t source, bool usb_powered)
{
    bool interactive_wake = (source == WAKEUP_SOURCE_BOOT_BUTTON || source == WAKEUP_SOURCE_NONE);
    if (deep_sleep_enabled) {
        return interactive_wake || usb_powered;
    }
    return usb_powered;
}

bool wake_policy_starts_sleep_timer(wakeup_source_t source)
{
    return !(source == WAKEUP_SOURCE_ROTATE_BUTTON || source == WAKEUP_SOURCE_CLEAR_BUTTON ||
             source == WAKEUP_SOURCE_TIMER);
}

// Less than a day, or a frame rotating once a day would try every other day
#define CLOCK_SYNC_INTERVAL_SEC (20 * 60 * 60)

bool wake_policy_clock_sync_due(int64_t last, int64_t now)
{
    // Later than now: the clock was lost
    return last > now || now - last >= CLOCK_SYNC_INTERVAL_SEC;
}

bool wake_policy_drift_needs_sync(time_t expected, time_t now)
{
    int drift = (int) (now - expected);
    return drift > 30 || drift < -30;
}

// Lower readings mean no battery is fitted
#define NO_BATTERY_MV 2000

bool wake_policy_battery_empty(int mv, int cutoff_mv, bool usb_powered)
{
    return !usb_powered && mv > NO_BATTERY_MV && mv < cutoff_mv;
}

bool wake_policy_clears_backoff(wakeup_source_t source, bool low_battery, uint32_t failures)
{
    return !low_battery && source != WAKEUP_SOURCE_TIMER && failures > 0;
}

void wake_policy_record_network(bool succeeded, time_t now, uint32_t *failures, time_t *retry_after)
{
    if (succeeded) {
        if (*failures > 0) {
            ESP_LOGI(TAG, "Network back after %lu failed wake(s); backoff cleared",
                     (unsigned long) *failures);
        }
        *failures = 0;
        *retry_after = 0;
        return;
    }

    (*failures)++;
    int delay = network_backoff_delay_sec(*failures);
    *retry_after = now + delay;
    ESP_LOGW(TAG, "Network failed on %lu consecutive wake(s); holding off for at least %d s",
             (unsigned long) *failures, delay);
}

int wake_policy_sleep_seconds(time_t now, int wake_seconds, uint32_t failures, time_t *retry_after,
                              const cron_rule_t *rules, int n_rules, const cron_rule_t *local_rules,
                              int n_local)
{
    // Every slot rotates from storage: nothing to hold off
    if (n_rules <= 0 && n_local > 0) {
        return wake_seconds;
    }

    // If the clock was set back since the failure (NTP, an RTC that was
    // ahead), cap the hold to what this failure count earns from now. A clock
    // set forward just ends the hold early.
    time_t hold_limit = now + network_backoff_delay_sec(failures);
    if (*retry_after > hold_limit) {
        ESP_LOGW(TAG, "Network backoff hold %lld s ahead of the clock; capping at %d s",
                 (long long) (*retry_after - now), network_backoff_delay_sec(failures));
        *retry_after = hold_limit;
    }

    // Skip slots until the hold has passed; it never brings a wake forward
    if (*retry_after > now) {
        int held = network_backoff_seconds_until_slot(now, *retry_after, rules, n_rules,
                                                      CRON_FALLBACK_SEC);
        if (n_local > 0) {
            struct tm at;
            localtime_r(&now, &at);
            int local = cron_seconds_until_next(&at, local_rules, n_local);
            if (local < held) {
                held = local;
            }
        }
        if (held > wake_seconds) {
            ESP_LOGW(TAG, "Network backoff (%lu failed wakes): next attempt in %d s, not %d s",
                     (unsigned long) failures, held, wake_seconds);
            wake_seconds = held;
        }
    }
    return wake_seconds;
}

bool wake_policy_url_slot_held(wakeup_source_t source, time_t retry_after, time_t at)
{
    return source == WAKEUP_SOURCE_TIMER && retry_after > at;
}

time_t wake_policy_rotation_time(wakeup_source_t source, time_t boundary, time_t now)
{
    return source == WAKEUP_SOURCE_TIMER && boundary != 0 ? boundary : now;
}

void wake_policy_radio_name(char name[12], const char *ssid, bool setup)
{
    size_t len = strlen(ssid);
    snprintf(name, 12, "%s%.5s", setup ? "PF-" : "Frame ", ssid + (len > 5 ? len - 5 : 0));
}

int wake_policy_seconds_until_target(wakeup_source_t source, time_t boundary, time_t now)
{
    if (source != WAKEUP_SOURCE_TIMER || boundary == 0) {
        return 0;
    }
    if (boundary <= now) {
        return 0;
    }
    return (int) (boundary - now);
}
