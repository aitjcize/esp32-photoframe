// Sleeping through a companion MCU that cuts the power, and what the next boot
// makes of it (wake_scheduler_companion.c)
#include <gtest/gtest.h>

#include "fake_nvs.h"

extern "C" {
#include "board_hal_companion.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "wake_scheduler.h"
}

namespace
{
esp_reset_reason_t s_reset;
board_hal_wake_t s_wake;
uint32_t s_alarm_left;
int64_t s_power_off_seconds;
wake_state_t s_ram;
wake_cause_t s_rtc_cause;
uint32_t s_rtc_armed;
int s_deep_sleeps;

const wake_scheduler_t &companion = wake_scheduler_companion;

// The power goes: RAM is lost, the companion answers for the next boot
void power_cycle(board_hal_wake_t wake, uint32_t alarm_left)
{
    s_ram = {};
    s_reset = ESP_RST_POWERON;
    s_wake = wake;
    s_alarm_left = alarm_left;
}

class CompanionWake : public testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        test_esp_timer_now_us = 2000000;
        s_rtc_cause = {};
        s_rtc_armed = 0;
        s_deep_sleeps = 0;
        s_power_off_seconds = -1;
        power_cycle(BOARD_HAL_WAKE_POWER_ON, 0);
        companion.begin();
    }
};
}  // namespace

extern "C" {
esp_reset_reason_t esp_reset_reason(void)
{
    return s_reset;
}
board_hal_wake_t board_hal_get_wake(void)
{
    return s_wake;
}
uint32_t board_hal_get_alarm_left(void)
{
    return s_alarm_left;
}
esp_err_t board_hal_power_off(uint32_t wake_seconds)
{
    s_power_off_seconds = wake_seconds;
    return ESP_FAIL;  // the power stays on, or this could not return
}

const wake_scheduler_t wake_scheduler_rtc = {
    .begin = [] { return (time_t) 0; },
    .state = [] { return &s_ram; },
    .cause = [] { return s_rtc_cause; },
    .arm = [](uint32_t seconds) { s_rtc_armed = seconds; },
    .sleep = [] { s_deep_sleeps++; },
};
}

TEST_F(CompanionWake, FirstBootKnowsNothing)
{
    EXPECT_EQ(companion.begin(), 0);
    wake_cause_t cause = companion.cause();
    EXPECT_FALSE(cause.timer || cause.key || cause.ext1 || cause.low_battery);
}

TEST_F(CompanionWake, StateAndClockSurviveThePowerCut)
{
    const time_t now = time(nullptr);
    *companion.state() = {now + 3600, now + 7200, 3};
    companion.arm(3600);
    companion.sleep();
    EXPECT_NEAR(s_power_off_seconds, 3600, 2);

    power_cycle(BOARD_HAL_WAKE_TIMER, 0);
    EXPECT_NEAR(companion.begin(), now + 3602, 2);
    EXPECT_TRUE(companion.cause().timer);
    EXPECT_EQ(companion.state()->target, now + 3600);
    EXPECT_EQ(companion.state()->network_retry_after, now + 7200);
    EXPECT_EQ(companion.state()->network_failures, 3u);
}

TEST_F(CompanionWake, KeyWakeReadsTheClockFromTheRunningAlarm)
{
    const time_t now = time(nullptr);
    companion.arm(3600);
    companion.sleep();
    power_cycle(BOARD_HAL_WAKE_BUTTON, 3000);
    EXPECT_NEAR(companion.begin(), now + 602, 2);
    EXPECT_TRUE(companion.cause().key);
    EXPECT_FALSE(companion.cause().timer);
}

TEST_F(CompanionWake, SleepsWithoutAnAlarmWhenNothingIsArmed)
{
    companion.sleep();
    EXPECT_EQ(s_power_off_seconds, 0);
    power_cycle(BOARD_HAL_WAKE_BUTTON, 0);
    EXPECT_EQ(companion.begin(), 0);
}

TEST_F(CompanionWake, LowBatteryIsItsOwnCause)
{
    power_cycle(BOARD_HAL_WAKE_LOW_BATTERY, 0);
    wake_cause_t cause = companion.cause();
    EXPECT_TRUE(cause.low_battery);
    EXPECT_FALSE(cause.timer || cause.key);
}

TEST_F(CompanionWake, FallsBackToDeepSleepIfThePowerStaysOn)
{
    companion.arm(600);
    companion.sleep();
    EXPECT_EQ(s_rtc_armed, 600u);
    EXPECT_EQ(s_deep_sleeps, 1);

    // The chip's own cause counts then, not the companion's old answer
    s_reset = ESP_RST_DEEPSLEEP;
    s_wake = BOARD_HAL_WAKE_BUTTON;
    s_rtc_cause.timer = true;
    s_ram.network_failures = 5;
    EXPECT_EQ(companion.begin(), 0);
    EXPECT_TRUE(companion.cause().timer);
    EXPECT_FALSE(companion.cause().key);
    EXPECT_EQ(companion.state()->network_failures, 5u);
}

TEST_F(CompanionWake, RestartIgnoresTheCompanionsOldAnswer)
{
    s_reset = ESP_RST_SW;
    s_wake = BOARD_HAL_WAKE_TIMER;
    EXPECT_FALSE(companion.cause().timer);
}
