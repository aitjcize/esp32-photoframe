#pragma once

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "cron.h"
#include "power_manager.h"

// The wake and sleep decisions of power_manager.c, kept free of ESP-IDF so
// they are host-tested: what woke the frame, which pins may wake it, the
// WiFi power-save choice, and how long a timer sleep lasts under the network
// backoff (#121). Keys are GPIO numbers, or -1 (GPIO_NUM_NC) for none.

// What woke the frame from the wake causes (timer, EXT0, EXT1) and, for an
// EXT1 wake, the pins that triggered it. The timer wins, then EXT0 (only the
// wake key uses it), then the EXT1 pins in wake, rotate, clear order.
wakeup_source_t wake_policy_source(bool timer, bool ext0, bool ext1, uint64_t ext1_pins,
                                   int wake_key, int rotate_key, int clear_key);

// EXT1 wake pins: every key, less the wake key when EXT0 carries it and the
// clear key when the chip's EXT1 can't tell it apart
uint64_t wake_policy_ext1_mask(int wake_key, int rotate_key, int clear_key, bool wake_key_on_ext0,
                               bool clear_key_can_wake);

// Whether WiFi runs at full speed (no modem power save): only while someone
// may be looking -- external power, or an interactive wake (BOOT button,
// cold boot) of a frame that deep-sleeps
bool wake_policy_wifi_performance(bool deep_sleep_enabled, wakeup_source_t source,
                                  bool usb_powered);

// Whether this wake starts the auto-sleep countdown. ROTATE and CLEAR wakes
// and timer wakes sleep when their work is done instead (image generation
// can take longer than the countdown).
bool wake_policy_starts_sleep_timer(wakeup_source_t source);

// Whether a timer wake this far off its expected time should resync the
// clock (more than 30 s either way)
bool wake_policy_drift_needs_sync(time_t expected, time_t now);

// Whether a wake drops the network backoff: any wake but the timer's means
// the owner is around and may have fixed the network
bool wake_policy_clears_backoff(wakeup_source_t source, uint32_t failures);

// Record a scheduled wake's network outcome: a success clears the backoff,
// a failure counts and holds the next attempt off from now
void wake_policy_record_network(bool succeeded, time_t now, uint32_t *failures,
                                time_t *retry_after);

// Seconds to sleep for the next scheduled wake, wake_seconds away: longer
// while the backoff holds, never shorter. A hold further out than the
// failure count earns (the clock was set back since) is first capped to
// that, which updates *retry_after.
int wake_policy_sleep_seconds(time_t now, int wake_seconds, uint32_t failures, time_t *retry_after,
                              const cron_rule_t *rules, int n_rules);

// Seconds until the boundary a timer wake was aiming for; 0 for any other
// wake, no boundary, or one already reached
int wake_policy_seconds_until_target(wakeup_source_t source, time_t boundary, time_t now);
