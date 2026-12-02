#include "wake_policy.h"

#include "esp_log.h"
#include "network_backoff.h"

static const char *TAG = "power_manager";

#define KEY_NONE (-1)

wakeup_source_t wake_policy_source(bool timer, bool ext0, bool ext1, uint64_t ext1_pins,
                                   int wake_key, int rotate_key, int clear_key)
{
    if (timer) {
        return WAKEUP_SOURCE_TIMER;
    } else if (ext0) {
        // Only boards that route the wake key to EXT0 can report this cause,
        // and EXT0 is a single pin, so there is nothing to disambiguate.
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
        // The ternary keeps the shift well-defined when the board defines no
        // clear key (GPIO_NUM_NC is -1); the runtime guard above skips it.
        mask |= (1ULL << (clear_key < 0 ? 0 : clear_key));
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

bool wake_policy_drift_needs_sync(time_t expected, time_t now)
{
    int drift = (int) (now - expected);
    return drift > 30 || drift < -30;
}

bool wake_policy_clears_backoff(wakeup_source_t source, uint32_t failures)
{
    return source != WAKEUP_SOURCE_TIMER && failures > 0;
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
                              const cron_rule_t *rules, int n_rules)
{
    // The hold was anchored with the clock as it read at the failure. If
    // the clock has since been set back -- an NTP correction, or an
    // external RTC that was ahead -- the anchor is off by that amount, so
    // never hold longer than the delay this failure count earns, measured
    // from now. (A clock set forward just ends the hold early: one attempt
    // at the next slot, and the count carries on from there.)
    time_t hold_limit = now + network_backoff_delay_sec(failures);
    if (*retry_after > hold_limit) {
        ESP_LOGW(TAG, "Network backoff hold %lld s ahead of the clock; capping at %d s",
                 (long long) (*retry_after - now), network_backoff_delay_sec(failures));
        *retry_after = hold_limit;
    }

    // Under network backoff, skip slots until the hold has passed. The
    // hold only ever lengthens the wait; the schedule is never brought
    // forward.
    if (*retry_after > now) {
        int held = network_backoff_seconds_until_slot(now, *retry_after, rules, n_rules,
                                                      CRON_FALLBACK_SEC);
        if (held > wake_seconds) {
            ESP_LOGW(TAG, "Network backoff (%lu failed wakes): next attempt in %d s, not %d s",
                     (unsigned long) failures, held, wake_seconds);
            wake_seconds = held;
        }
    }
    return wake_seconds;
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
