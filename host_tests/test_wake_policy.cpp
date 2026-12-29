// Wake and sleep decisions (wake_policy.c): what woke the frame, which pins
// can wake it, the WiFi power-save choice, and how the network backoff
// (#121) stretches a timer sleep, against the real cron engine.

#include <gtest/gtest.h>

#include <ctime>
#include <vector>

#include "../components/board_hal/include/board_seeedstudio_xiao_ee05.h"

extern "C" {
#include "cron.h"
#include "network_backoff.h"
#include "wake_policy.h"
}

namespace
{

// reTerminal-style keys: wake on GPIO 3, rotate on 4, clear on 5
const int kWake = 3, kRotate = 4, kClear = 5, kNone = -1;

wakeup_source_t Source(bool timer, bool ext0, bool ext1, uint64_t pins, int wake = kWake,
                       int rotate = kRotate, int clear = kClear)
{
    return wake_policy_source(timer, ext0, ext1, pins, wake, rotate, clear);
}

TEST(WakePins, DropsPinsThatCannotWakeTheChip)
{
    // The ESP32-C6 wakes on GPIO 0-7 only
    auto c6 = [](int gpio) { return gpio <= 7; };
    EXPECT_EQ(wake_policy_wakeable_pins(wake_policy_ext1_mask(9, kNone, kNone, false, true), c6),
              0u);
    EXPECT_EQ(wake_policy_wakeable_pins(wake_policy_ext1_mask(9, 4, 5, false, true), c6),
              (1ULL << 4) | (1ULL << 5));
    auto any = [](int) { return true; };
    EXPECT_EQ(wake_policy_wakeable_pins((1ULL << 63) | 1, any), (1ULL << 63) | 1);
}

TEST(BatteryCutoff, SleepsOnlyOnAnEmptyBattery)
{
    EXPECT_TRUE(wake_policy_battery_empty(4199, 4200, false));
    EXPECT_FALSE(wake_policy_battery_empty(4200, 4200, false));
    EXPECT_FALSE(wake_policy_battery_empty(4199, 4200, true));
    // No battery fitted, or no reading
    EXPECT_FALSE(wake_policy_battery_empty(150, 4200, false));
    EXPECT_FALSE(wake_policy_battery_empty(-1, 4200, false));
}

TEST(WakeSource, SharedBluetoothWakeWaitsForReleaseOnlyIfAlreadyHeld)
{
    for (int wake : {0, 5, 8}) {
        EXPECT_EQ(wake_policy_bt_route(false, wake, wake, true), BT_WAKE_BUTTONS_ONLY);
        EXPECT_EQ(wake_policy_bt_route(true, wake, wake, false), BT_WAKE_BUTTONS_ONLY);
        EXPECT_EQ(wake_policy_bt_route(true, wake, wake, true), BT_WAKE_WAIT_RELEASE);
    }
}

TEST(WakeSource, DedicatedBluetoothWakeIsInteractiveAndLeavesButtonsIndependent)
{
    EXPECT_EQ(wake_policy_bt_route(false, 14, 5, false), BT_WAKE_BUTTONS_ONLY);
    EXPECT_EQ(wake_policy_bt_route(true, 14, 5, true), BT_WAKE_DEDICATED);
    EXPECT_EQ(wake_policy_bt_route(true, 5, 0, false), BT_WAKE_DEDICATED);
    auto wake = Source(false, true, false, 0);
    EXPECT_EQ(wake, WAKEUP_SOURCE_BOOT_BUTTON);
    EXPECT_TRUE(wake_policy_starts_sleep_timer(wake));
    EXPECT_TRUE(wake_policy_wifi_performance(true, wake, false));
}

TEST(WakeSource, AlreadyHighDedicatedInputSkipsExt0WithoutChangingTheButtons)
{
    const auto buttons = wake_policy_ext1_mask(8, 2, 3, false, true);
    for (bool high : {false, true}) {
        auto dedicated = wake_policy_bt_plan(BT_WAKE_DEDICATED, 5, high, false, buttons);
        EXPECT_EQ(dedicated.arm_ext0, !high);
        EXPECT_EQ(dedicated.ext1_mask, buttons);
        EXPECT_EQ(dedicated.ext0_level, 1);
        auto disabled = wake_policy_bt_plan(BT_WAKE_BUTTONS_ONLY, -1, high, false, buttons);
        EXPECT_FALSE(disabled.arm_ext0);
        EXPECT_EQ(disabled.ext1_mask, buttons);
        // A shared button can be released between the first sample and RTC setup.
        auto shared = wake_policy_bt_plan(BT_WAKE_WAIT_RELEASE, 8, high, false, buttons);
        EXPECT_TRUE(shared.arm_ext0);
        EXPECT_EQ(shared.ext0_level, 1);
        EXPECT_EQ(shared.ext1_mask, buttons & ~(1ULL << 8));
    }
}

TEST(WakeSource, CanvasUsesActiveLowExt0AndLeavesThePhysicalButtonAlone)
{
    const auto buttons = wake_policy_ext1_mask(8, -1, -1, false, true);
    EXPECT_EQ(buttons, 1ULL << 8);
    const auto route = wake_policy_bt_route(true, 3, 8, false);
    ASSERT_EQ(route, BT_WAKE_DEDICATED);
    for (bool high : {false, true}) {
        auto plan = wake_policy_bt_plan(route, 3, high, true, buttons);
        EXPECT_EQ(plan.arm_ext0, high);
        EXPECT_EQ(plan.ext0_level, 0);
        EXPECT_EQ(plan.ext1_mask, buttons);
    }
}

TEST(WakeSource, Ee05ExpansionPinsLeaveAllThreeButtonsOnExt1)
{
    enum { GPIO_NUM_2 = 2, GPIO_NUM_3 = 3, GPIO_NUM_8 = 8 };
    const int wake = BOARD_HAL_WAKEUP_KEY, rotate = BOARD_HAL_ROTATE_KEY,
              clear = BOARD_HAL_CLEAR_KEY;
    const std::vector<int> pins = {BOARD_HAL_BT_WAKE_PINS};
    ASSERT_EQ(pins, (std::vector<int>{8, 5, 6, 11, 12, 13}));
    auto buttons = wake_policy_ext1_mask(wake, rotate, clear, false, true);
    EXPECT_EQ(buttons, (1ULL << 8) | (1ULL << 2) | (1ULL << 3));
    for (size_t i = 1; i < pins.size(); i++) {
        int gpio = pins[i];
        EXPECT_EQ(buttons & (1ULL << gpio), 0u);
        EXPECT_EQ(wake_policy_bt_route(true, gpio, wake, false), BT_WAKE_DEDICATED);
    }
    EXPECT_EQ(Source(false, false, true, 1ULL << wake, wake, rotate, clear),
              WAKEUP_SOURCE_BOOT_BUTTON);
}

TEST(WakeSource, TimerWinsOverButtons)
{
    EXPECT_EQ(Source(true, true, true, 1ULL << kRotate), WAKEUP_SOURCE_TIMER);
    EXPECT_EQ(Source(true, false, false, 0), WAKEUP_SOURCE_TIMER);
}

TEST(WakeSource, Ext0IsTheWakeKey)
{
    EXPECT_EQ(Source(false, true, true, 1ULL << kRotate), WAKEUP_SOURCE_BOOT_BUTTON);
}

TEST(WakeSource, Ext1PinsNameTheButton)
{
    EXPECT_EQ(Source(false, false, true, 1ULL << kWake), WAKEUP_SOURCE_BOOT_BUTTON);
    EXPECT_EQ(Source(false, false, true, 1ULL << kRotate), WAKEUP_SOURCE_ROTATE_BUTTON);
    EXPECT_EQ(Source(false, false, true, 1ULL << kClear), WAKEUP_SOURCE_CLEAR_BUTTON);
    // Two at once: wake, then rotate, then clear
    EXPECT_EQ(Source(false, false, true, (1ULL << kRotate) | (1ULL << kWake)),
              WAKEUP_SOURCE_BOOT_BUTTON);
    EXPECT_EQ(Source(false, false, true, (1ULL << kClear) | (1ULL << kRotate)),
              WAKEUP_SOURCE_ROTATE_BUTTON);
    EXPECT_EQ(Source(false, false, true, 1ULL << 9), WAKEUP_SOURCE_EXT1_UNKNOWN);
    EXPECT_EQ(Source(false, false, true, 0), WAKEUP_SOURCE_EXT1_UNKNOWN);
}

// A board without some key never attributes a wake to it, whatever pin 0 does
TEST(WakeSource, MissingKeysAreSkipped)
{
    EXPECT_EQ(Source(false, false, true, 1ULL << kRotate, kNone, kRotate, kNone),
              WAKEUP_SOURCE_ROTATE_BUTTON);
    EXPECT_EQ(Source(false, false, true, ~0ULL, kNone, kNone, kNone), WAKEUP_SOURCE_EXT1_UNKNOWN);
}

TEST(WakeSource, NoCauseIsAColdBoot)
{
    EXPECT_EQ(Source(false, false, false, 1ULL << kWake), WAKEUP_SOURCE_NONE);
}

TEST(WakeExt1Mask, AnyLowChipsWakeOnEveryKey)
{
    EXPECT_EQ(wake_policy_ext1_mask(kWake, kRotate, kClear, false, true),
              (1ULL << kWake) | (1ULL << kRotate) | (1ULL << kClear));
}

// The original ESP32 (M5Paper): wake key on EXT0, EXT1 carries only rotate
TEST(WakeExt1Mask, AllLowChipsLeaveWakeAndClearKeysOut)
{
    EXPECT_EQ(wake_policy_ext1_mask(kWake, kRotate, kClear, true, false), 1ULL << kRotate);
}

TEST(WakeExt1Mask, MissingKeysAddNoPins)
{
    EXPECT_EQ(wake_policy_ext1_mask(kNone, kRotate, kNone, false, true), 1ULL << kRotate);
    EXPECT_EQ(wake_policy_ext1_mask(kNone, kNone, kNone, false, true), 0ULL);
    EXPECT_EQ(wake_policy_ext1_mask(39, kNone, kNone, false, true), 1ULL << 39);
}

TEST(WakeWifiPerformance, FullSpeedOnlyWhileSomeoneMayBeLooking)
{
    struct Case {
        bool deep_sleep;
        wakeup_source_t source;
        bool usb;
        bool full_speed;
    } cases[] = {
        {true, WAKEUP_SOURCE_BOOT_BUTTON, false, true},
        {true, WAKEUP_SOURCE_NONE, false, true},
        {true, WAKEUP_SOURCE_TIMER, false, false},
        {true, WAKEUP_SOURCE_ROTATE_BUTTON, false, false},
        {true, WAKEUP_SOURCE_CLEAR_BUTTON, false, false},
        {true, WAKEUP_SOURCE_EXT1_UNKNOWN, false, false},
        {true, WAKEUP_SOURCE_TIMER, true, true},
        // Always on battery: power save even for a button wake
        {false, WAKEUP_SOURCE_BOOT_BUTTON, false, false},
        {false, WAKEUP_SOURCE_NONE, true, true},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(wake_policy_wifi_performance(c.deep_sleep, c.source, c.usb), c.full_speed)
            << c.deep_sleep << " " << c.source << " " << c.usb;
    }
}

TEST(WakeSleepTimer, UnattendedWakesSkipTheCountdown)
{
    EXPECT_TRUE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_NONE));
    EXPECT_TRUE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_BOOT_BUTTON));
    EXPECT_TRUE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_EXT1_UNKNOWN));
    EXPECT_FALSE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_TIMER));
    EXPECT_FALSE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_ROTATE_BUTTON));
    EXPECT_FALSE(wake_policy_starts_sleep_timer(WAKEUP_SOURCE_CLEAR_BUTTON));
}

TEST(WakeDrift, MoreThanThirtySecondsEitherWayResyncs)
{
    const time_t expected = 1700000000;
    EXPECT_FALSE(wake_policy_drift_needs_sync(expected, expected));
    EXPECT_FALSE(wake_policy_drift_needs_sync(expected, expected + 30));
    EXPECT_FALSE(wake_policy_drift_needs_sync(expected, expected - 30));
    EXPECT_TRUE(wake_policy_drift_needs_sync(expected, expected + 31));
    EXPECT_TRUE(wake_policy_drift_needs_sync(expected, expected - 31));
}

TEST(WakeClock, IsDueOnceADay)
{
    const int64_t now = 1700000000, hour = 3600;
    EXPECT_FALSE(wake_policy_clock_sync_due(now, now));
    EXPECT_FALSE(wake_policy_clock_sync_due(now - 20 * hour + 1, now));
    EXPECT_TRUE(wake_policy_clock_sync_due(now - 20 * hour, now));
    // A frame rotating once a day, a little early
    EXPECT_TRUE(wake_policy_clock_sync_due(now - 24 * hour + 60, now));
    // The clock was lost, which a failed try then stores
    EXPECT_TRUE(wake_policy_clock_sync_due(now, 5));
    EXPECT_FALSE(wake_policy_clock_sync_due(5, hour));
}

TEST(WakeTarget, OnlyAFutureBoundaryOfATimerWake)
{
    const time_t now = 1700000000;
    EXPECT_EQ(wake_policy_seconds_until_target(WAKEUP_SOURCE_TIMER, now + 42, now), 42);
    EXPECT_EQ(wake_policy_seconds_until_target(WAKEUP_SOURCE_TIMER, now, now), 0);
    EXPECT_EQ(wake_policy_seconds_until_target(WAKEUP_SOURCE_TIMER, now - 5, now), 0);
    EXPECT_EQ(wake_policy_seconds_until_target(WAKEUP_SOURCE_TIMER, 0, now), 0);
    EXPECT_EQ(wake_policy_seconds_until_target(WAKEUP_SOURCE_ROTATE_BUTTON, now + 42, now), 0);
}

// --- network backoff ------------------------------------------------------------

TEST(WakeBackoff, InteractiveWakesClearIt)
{
    EXPECT_FALSE(wake_policy_clears_backoff(WAKEUP_SOURCE_TIMER, false, 3));
    EXPECT_TRUE(wake_policy_clears_backoff(WAKEUP_SOURCE_BOOT_BUTTON, false, 3));
    EXPECT_TRUE(wake_policy_clears_backoff(WAKEUP_SOURCE_ROTATE_BUTTON, false, 1));
    EXPECT_TRUE(wake_policy_clears_backoff(WAKEUP_SOURCE_NONE, false, 1));
    EXPECT_FALSE(wake_policy_clears_backoff(WAKEUP_SOURCE_NONE, false, 0));
    // The companion MCU reporting a flat battery is nobody at the frame
    EXPECT_FALSE(wake_policy_clears_backoff(WAKEUP_SOURCE_NONE, true, 3));
}

TEST(WakeBackoff, FailuresDoubleTheHoldAndSuccessClearsIt)
{
    const time_t now = 1700000000;
    uint32_t failures = 0;
    time_t retry_after = 0;
    wake_policy_record_network(false, now, &failures, &retry_after);
    EXPECT_EQ(failures, 1u);
    EXPECT_EQ(retry_after, now + NETWORK_BACKOFF_BASE_SEC);
    wake_policy_record_network(false, now, &failures, &retry_after);
    EXPECT_EQ(retry_after, now + 2 * NETWORK_BACKOFF_BASE_SEC);
    for (int i = 0; i < 20; i++) {
        wake_policy_record_network(false, now, &failures, &retry_after);
    }
    EXPECT_EQ(retry_after, now + NETWORK_BACKOFF_MAX_SEC);

    wake_policy_record_network(true, now, &failures, &retry_after);
    EXPECT_EQ(failures, 0u);
    EXPECT_EQ(retry_after, 0);
    wake_policy_record_network(true, now, &failures, &retry_after);  // nothing to clear
    EXPECT_EQ(failures, 0u);
}

cron_rule_t Rule(const char *expr)
{
    cron_rule_t r;
    EXPECT_TRUE(cron_parse(expr, &r)) << expr;
    return r;
}

// 2023-11-14 22:13:20 UTC, a Tuesday
const time_t kNow = 1700000000;

TEST(WakeSleepSeconds, NoBackoffKeepsTheScheduledWait)
{
    time_t retry_after = 0;
    cron_rule_t every5 = Rule("*/5 * *");
    EXPECT_EQ(wake_policy_sleep_seconds(kNow, 100, 0, &retry_after, &every5, 1, nullptr, 0), 100);
    // A hold already passed changes nothing
    retry_after = kNow - 10;
    EXPECT_EQ(wake_policy_sleep_seconds(kNow, 100, 1, &retry_after, &every5, 1, nullptr, 0), 100);
}

// With a slot every 5 minutes, a 20-minute hold skips to the first slot at
// or after it
TEST(WakeSleepSeconds, HoldSkipsSlotsUntilItHasPassed)
{
    setenv("TZ", "UTC0", 1);
    tzset();
    cron_rule_t every5 = Rule("*/5 * *");
    uint32_t failures = 3;  // 20 minutes
    time_t retry_after = kNow + 20 * 60;
    int wait = wake_policy_sleep_seconds(kNow, 100, failures, &retry_after, &every5, 1, nullptr, 0);
    EXPECT_GE(wait, 20 * 60);
    EXPECT_LT(wait, 20 * 60 + 5 * 60);
    EXPECT_EQ((kNow + wait) % 300, 0);
    EXPECT_EQ(retry_after, kNow + 20 * 60);
}

// The hold only lengthens the wait: a scheduled wake already past it stays.
// (5-minute slots fall on the same instants in every time zone.)
TEST(WakeSleepSeconds, HoldNeverBringsTheScheduleForward)
{
    cron_rule_t every5 = Rule("*/5 * *");
    time_t retry_after = kNow + 5 * 60;
    // The first slot after the hold is at most 10 minutes out
    EXPECT_EQ(wake_policy_sleep_seconds(kNow, 3600, 1, &retry_after, &every5, 1, nullptr, 0), 3600);
}

// Slots that rotate from storage need no network: the hold doesn't skip
// them (#180)
TEST(WakeSleepSeconds, StorageSlotsWakeThroughTheHold)
{
    setenv("TZ", "UTC0", 1);
    tzset();
    cron_rule_t hourly = Rule("0 * *");    // from the URL
    cron_rule_t at23 = Rule("0 23 *");     // from storage, 46:40 from kNow
    time_t retry_after = kNow + 6 * 3600;  // the longest hold
    int wait = wake_policy_sleep_seconds(kNow, 400, 7, &retry_after, &hourly, 1, &at23, 1);
    EXPECT_EQ(wait, 46 * 60 + 40);

    // A storage slot past the hold changes nothing
    cron_rule_t at8 = Rule("0 8 *");
    wait = wake_policy_sleep_seconds(kNow, 400, 7, &retry_after, &hourly, 1, &at8, 1);
    // 7 failures hold 5:20 (to 03:33:20); the first hourly slot after is 04:00
    EXPECT_EQ(wait, 5 * 3600 + 46 * 60 + 40);

    // Every slot from storage: no hold at all
    EXPECT_EQ(wake_policy_sleep_seconds(kNow, 400, 7, &retry_after, nullptr, 0, &at23, 1), 400);
}

// The clock was set back since the failure: the anchor is capped at the
// delay the failure count earns, measured from now
TEST(WakeSleepSeconds, HoldAheadOfTheClockIsCapped)
{
    time_t retry_after = kNow + 10 * 3600;
    int wait = wake_policy_sleep_seconds(kNow, 10, 1, &retry_after, nullptr, 0, nullptr, 0);
    EXPECT_EQ(retry_after, kNow + NETWORK_BACKOFF_BASE_SEC);
    // Without rules the plain delay, but never under the fallback interval
    EXPECT_EQ(wait, CRON_FALLBACK_SEC);
}

}  // namespace

// A timer wake rotates for the slot it was set for, though a drifting clock
// reads the next slot already; other wakes rotate for now (codex review)
TEST(WakeRotationTime, TimerWakesUseTheirSlot)
{
    EXPECT_EQ(wake_policy_rotation_time(WAKEUP_SOURCE_TIMER, 1000, 1060), 1000);
    EXPECT_EQ(wake_policy_rotation_time(WAKEUP_SOURCE_TIMER, 1000, 995), 1000);
    EXPECT_EQ(wake_policy_rotation_time(WAKEUP_SOURCE_TIMER, 0, 1060), 1060);
    EXPECT_EQ(wake_policy_rotation_time(WAKEUP_SOURCE_ROTATE_BUTTON, 1000, 1060), 1060);
    EXPECT_EQ(wake_policy_rotation_time(WAKEUP_SOURCE_NONE, 1000, 1060), 1060);
}

// A storage rule woke the frame, but an earlier URL schedule shares the
// minute and wins it: while the backoff holds, no fetch (codex review)
TEST(WakeUrlSlot, HeldWhileTheBackoffLasts)
{
    EXPECT_TRUE(wake_policy_url_slot_held(WAKEUP_SOURCE_TIMER, 2000, 1500));
    EXPECT_FALSE(wake_policy_url_slot_held(WAKEUP_SOURCE_TIMER, 2000, 2000));
    EXPECT_FALSE(wake_policy_url_slot_held(WAKEUP_SOURCE_TIMER, 0, 1500));
    // A press asks for a picture now
    EXPECT_FALSE(wake_policy_url_slot_held(WAKEUP_SOURCE_ROTATE_BUTTON, 2000, 1500));
}

// The app offers a sleeping frame for setup by this name, so it must go once
// the frame is set up
TEST(WakeRadioName, OnlyAFrameInSetupIsOffered)
{
    char name[12];  // what the N32 advertises
    wake_policy_radio_name(name, "PhotoFrame - DAFC8", true);
    EXPECT_STREQ(name, "PF-DAFC8");
    wake_policy_radio_name(name, "PhotoFrame - DAFC8", false);
    EXPECT_STREQ(name, "Frame DAFC8");
}
