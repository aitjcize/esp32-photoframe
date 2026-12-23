#include <gtest/gtest.h>

#include <set>

#include "fake_nvs.h"

extern "C" {
#include "board_hal.h"
#include "config_manager.h"
}

enum { GPIO_NUM_6 = 6, GPIO_NUM_7 = 7, GPIO_NUM_47 = 47 };
#include "../components/board_hal/src/bloomin8_power.h"

static std::set<int> retained;
static int fail_pin = -1;
extern "C" esp_err_t gpio_sleep_sel_dis(gpio_num_t pin)
{
    retained.insert(pin);
    return pin == fail_pin ? ESP_FAIL : ESP_OK;
}

TEST(Bloomin8Power, RetainsAuxiliaryPanelAndRadioDuringLightSleep)
{
    retained.clear();
    EXPECT_EQ(bloomin8_retain_power_pins(), ESP_OK);
    EXPECT_EQ(retained, (std::set<int>{6, 7, 47}));
    for (int pin : {6, 7, 47}) {
        fail_pin = pin;
        EXPECT_EQ(bloomin8_retain_power_pins(), ESP_FAIL);
    }
    fail_pin = -1;
}

static bool powered;
extern "C" void board_hal_set_bt_power(bool enabled)
{
    powered = enabled;
}

TEST(Bloomin8Wake, OnlyTheBuiltInPulseLineCanBeArmed)
{
    fake_nvs_reset();
    ASSERT_EQ(config_manager_init(), ESP_OK);
    size_t count;
    const int *pins = config_manager_bt_wake_pins(&count);
    ASSERT_EQ(count, 1u);
    EXPECT_EQ(pins[0], 3);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    const int button = BOARD_HAL_WAKEUP_KEY;
    const bool on = true, off = false;
    EXPECT_EQ(config_manager_update_bt_wake(&on, &button, nullptr, nullptr), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(config_manager_update_bt_wake(&on, pins, "link", nullptr), ESP_ERR_INVALID_ARG);
    EXPECT_FALSE(powered);

    ASSERT_EQ(config_manager_update_bt_wake(&on, pins, "pulse", "AA:BB:CC:DD:EE:FF"), ESP_OK);
    EXPECT_TRUE(powered);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    const auto saved = config_manager_get_bt_wake();
    EXPECT_TRUE(saved.enabled);
    EXPECT_FALSE(saved.on_connect);
    EXPECT_EQ(saved.gpio, 3);
    EXPECT_STREQ(saved.mac, "AA:BB:CC:DD:EE:FF");

    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(config_manager_update_bt_wake(&off, nullptr, nullptr, nullptr), ESP_FAIL);
    EXPECT_TRUE(powered);
    fake_nvs_fail_commit(ESP_OK);
    EXPECT_EQ(config_manager_update_bt_wake(&off, nullptr, nullptr, nullptr), ESP_OK);
    EXPECT_FALSE(powered);
}
