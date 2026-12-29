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

// A missing BLE release must not hold Wake through boot into WiFi setup
// or make the active-low button immediately wake the frame again.
typedef enum { BT_WAKE_BUTTONS_ONLY, BT_WAKE_DEDICATED, BT_WAKE_WAIT_RELEASE } bt_wake_route_t;
bt_wake_route_t wake_policy_bt_route(bool enabled, int gpio, int wake_key, bool wake_pressed);

typedef struct {
    bool arm_ext0;
    int ext0_level;
    uint64_t ext1_mask;
} bt_wake_plan_t;

// Sample the level after configuring the RTC pulls. Apply the new button
// mask only once EXT0 is armed successfully.
bt_wake_plan_t wake_policy_bt_plan(bt_wake_route_t route, int pin, bool high, bool active_low,
                                   uint64_t buttons);

// What woke the frame from the wake causes (timer, EXT0, EXT1) and, for an
// EXT1 wake, the pins that triggered it. The timer wins, then EXT0 (Wake or
// a dedicated BLE module), then the EXT1 pins in wake, rotate, clear order.
wakeup_source_t wake_policy_source(bool timer, bool ext0, bool ext1, uint64_t ext1_pins,
                                   int wake_key, int rotate_key, int clear_key);

// EXT1 wake pins: every key, less the wake key when EXT0 carries it and the
// clear key when the chip's EXT1 can't tell it apart
uint64_t wake_policy_ext1_mask(int wake_key, int rotate_key, int clear_key, bool wake_key_on_ext0,
                               bool clear_key_can_wake);

// The pins of a wake mask that can wake this chip: arming any other makes
// ESP-IDF refuse the whole mask, and with it every button
uint64_t wake_policy_wakeable_pins(uint64_t mask, bool (*can_wake)(int gpio));

// Whether WiFi runs at full speed (no modem power save): only while someone
// may be looking -- external power, or an interactive wake (BOOT button,
// cold boot) of a frame that deep-sleeps
bool wake_policy_wifi_performance(bool deep_sleep_enabled, wakeup_source_t source,
                                  bool usb_powered);

// Whether this wake starts the auto-sleep countdown. ROTATE and CLEAR wakes
// and timer wakes sleep when their work is done instead (image generation
// can take longer than the countdown).
bool wake_policy_starts_sleep_timer(wakeup_source_t source);

// Whether a wake that has no other use for the network should join WiFi to set
// the clock, given when it was last set or that was last tried: about once a day
bool wake_policy_clock_sync_due(int64_t last, int64_t now);

// Whether a timer wake this far off its expected time should resync the
// clock (more than 30 s either way)
bool wake_policy_drift_needs_sync(time_t expected, time_t now);

// Whether a wake drops the network backoff: any wake but the timer's means
// the owner is around and may have fixed the network, except a companion MCU's
// low-battery one
// Whether to sleep at once because the battery is nearly empty
//
// @param mv        battery voltage, or -1 if it can't be read
// @param cutoff_mv the board's limit
bool wake_policy_battery_empty(int mv, int cutoff_mv, bool usb_powered);

bool wake_policy_clears_backoff(wakeup_source_t source, bool low_battery, uint32_t failures);

// Record a scheduled wake's network outcome: a success clears the backoff,
// a failure counts and holds the next attempt off from now
void wake_policy_record_network(bool succeeded, time_t now, uint32_t *failures,
                                time_t *retry_after);

// Seconds to sleep for the next scheduled wake, wake_seconds away: longer
// while the backoff holds, never shorter. A hold further out than the
// failure count earns (the clock was set back since) is first capped to
// that, which updates *retry_after. The hold skips the slots of `rules`;
// those of local_rules (rotating from storage, #180) still wake, also on a
// minute a URL rule listed first takes (the web UI warns of those).
int wake_policy_sleep_seconds(time_t now, int wake_seconds, uint32_t failures, time_t *retry_after,
                              const cron_rule_t *rules, int n_rules, const cron_rule_t *local_rules,
                              int n_local);

// Seconds until the boundary a timer wake was aiming for; 0 for any other
// wake, no boundary, or one already reached
int wake_policy_seconds_until_target(wakeup_source_t source, time_t boundary, time_t now);

// A timer wake for a URL slot the network backoff still holds: one a storage
// rule woke for, but an earlier URL schedule shares its minute and wins it
// (#180). It goes back to sleep without fetching.
bool wake_policy_url_slot_held(wakeup_source_t source, time_t retry_after, time_t at);

// The time a wake's rotation is for: a timer wake's boundary, which a
// drifting clock may read a minute or more past (picking the next slot's
// schedule); otherwise now
time_t wake_policy_rotation_time(wakeup_source_t source, time_t boundary, time_t now);

// Name for a companion's always-on radio. "PF-1A2B3" offers the frame for
// setup in the app, also while it sleeps; "Frame 1A2B3" once it is set up.
// The N32 advertises no more than 11 characters of it. `ssid` is the setup
// hotspot's, ending in those five.
void wake_policy_radio_name(char name[12], const char *ssid, bool setup);
