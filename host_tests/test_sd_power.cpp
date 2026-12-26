// sd_power.c: the SD card's rail, against recorded pin calls.

#include <gtest/gtest.h>

#include <map>
#include <set>

extern "C" {
#include "sd_power.h"
}

static std::map<int, int> g_level;
static std::set<int> g_kept_in_light_sleep;

extern "C" esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    g_level[pin] = level;
    return ESP_OK;
}

extern "C" esp_err_t gpio_sleep_sel_dis(gpio_num_t pin)
{
    g_kept_in_light_sleep.insert(pin);
    return ESP_OK;
}

namespace
{

constexpr int PWR = 16;
constexpr int CS = 14;

class SdPowerTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        g_level.clear();
        g_kept_in_light_sleep.clear();
    }
};

TEST_F(SdPowerTest, DischargeLeavesTheRailOffAndTheCardDeselected)
{
    sd_power_discharge(PWR, CS);
    EXPECT_EQ(g_level[PWR], 0);
    EXPECT_EQ(g_level[CS], 1);
}

// #185: a card that lost its power in light sleep answers no more reads
TEST_F(SdPowerTest, TheCardStaysPoweredAndDeselectedInLightSleep)
{
    sd_power_discharge(PWR, CS);
    sd_power_on(PWR, CS);
    EXPECT_EQ(g_level[PWR], 1);
    EXPECT_EQ(g_level[CS], 1);
    EXPECT_EQ(g_kept_in_light_sleep, (std::set<int>{PWR, CS}));
}

}  // namespace
