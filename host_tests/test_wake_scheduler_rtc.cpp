// Sleeping on the chip's own RTC (wake_scheduler_rtc.c)
#include <gtest/gtest.h>

#include <string>
#include <vector>

extern "C" {
#include "driver/gpio.h"
#include "esp_rom_serial_output.h"
#include "esp_sleep.h"
#include "hal/usb_serial_jtag_ll.h"
#include "wake_scheduler.h"
}

namespace
{
std::vector<std::string> s_steps;
gpio_config_t s_pins;
uint32_t s_causes;
uint64_t s_timer_us;

const wake_scheduler_t &rtc = wake_scheduler_rtc;
}  // namespace

extern "C" {
uint32_t esp_sleep_get_wakeup_causes(void)
{
    return s_causes;
}
esp_err_t esp_sleep_enable_timer_wakeup(uint64_t us)
{
    s_timer_us = us;
    return ESP_OK;
}
void esp_deep_sleep_start(void)
{
    s_steps.push_back("sleep");
}
void esp_rom_output_tx_wait_idle(uint8_t)
{
    s_steps.push_back("log sent");
}
void usb_serial_jtag_ll_phy_enable_pad(bool enable)
{
    s_steps.push_back(enable ? "usb on" : "usb off");
}
esp_err_t gpio_config(const gpio_config_t *cfg)
{
    s_steps.push_back("pins");
    s_pins = *cfg;
    return ESP_OK;
}
}

// Held high through deep sleep, TX powers the reTerminals' USB-serial chip
TEST(RtcWake, SleepLeavesTheConsolePinsLoose)
{
    s_steps.clear();
    s_pins = {-1, 0, -1, -1};
    rtc.sleep();

    EXPECT_EQ(s_steps, (std::vector<std::string>{"usb off", "log sent", "pins", "sleep"}));
    EXPECT_EQ(s_pins.pin_bit_mask, (1ULL << 43) | (1ULL << 44));
    EXPECT_EQ(s_pins.mode, GPIO_MODE_DISABLE);
    EXPECT_EQ(s_pins.pull_up_en, 0);
    EXPECT_EQ(s_pins.pull_down_en, 0);
}

TEST(RtcWake, ArmsTheTimerInSeconds)
{
    rtc.arm(24 * 3600);
    EXPECT_EQ(s_timer_us, 86400000000ULL);
}

TEST(RtcWake, ReportsWhatEndedTheSleep)
{
    s_causes = 1 << ESP_SLEEP_WAKEUP_TIMER;
    EXPECT_TRUE(rtc.cause().timer);
    EXPECT_FALSE(rtc.cause().ext1);
    s_causes = 1 << ESP_SLEEP_WAKEUP_EXT1;
    EXPECT_FALSE(rtc.cause().timer);
    EXPECT_TRUE(rtc.cause().ext1);
    s_causes = 1 << ESP_SLEEP_WAKEUP_GPIO;  // the ESP32-C3's pins
    EXPECT_FALSE(rtc.cause().timer);
    EXPECT_TRUE(rtc.cause().ext1);
    s_causes = 0;
    EXPECT_FALSE(rtc.cause().timer);
    EXPECT_FALSE(rtc.cause().ext1);
}
