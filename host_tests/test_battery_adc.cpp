// The battery reader every board shares, on a simulated divider and with real
// threads: a frame's web server and its update check read the battery at once.
#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <functional>
#include <future>
#include <mutex>
#include <thread>
#include <vector>

extern "C" {
#include "battery_adc.h"
#include "driver/gpio.h"
#include "esp_adc/adc_cali.h"
}

namespace
{
constexpr int kEnablePin = 21;
constexpr int kRawFull = 2482;  // 4000 mV behind the 2:1 divider

std::atomic<int> enable_level{0};
std::atomic<int> settling{0};
std::atomic<int> units{0};
std::function<void()> during_settle;  // what another task does meanwhile
bool create_unit_fails = false;

struct FakeMutex {
    std::mutex m;
};

battery_adc_config_t config(int enable_pin = kEnablePin)
{
    battery_adc_config_t cfg = {};
    cfg.enable_pin = enable_pin;
    cfg.settle_ms = 10;
    cfg.samples = 8;
    cfg.divider = 2.0f;
    cfg.cal_scale = 1.0f;
    return cfg;
}
}  // namespace

extern "C" {
const char *esp_err_to_name(esp_err_t)
{
    return "error";
}
SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    return new FakeMutex;
}
BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t)
{
    static_cast<FakeMutex *>(sem)->m.lock();
    return pdTRUE;
}
BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{
    static_cast<FakeMutex *>(sem)->m.unlock();
    return pdTRUE;
}
void vTaskDelay(TickType_t ticks)
{
    settling++;
    if (during_settle) {
        auto other = std::move(during_settle);
        during_settle = nullptr;
        other();
    }
    std::this_thread::sleep_for(std::chrono::milliseconds(ticks));
    settling--;
}
esp_err_t gpio_set_level(gpio_num_t pin, int level)
{
    EXPECT_EQ(pin, kEnablePin);
    enable_level = level;
    return ESP_OK;
}
esp_err_t gpio_sleep_sel_dis(gpio_num_t)
{
    return ESP_OK;
}
esp_err_t adc_oneshot_new_unit(const adc_oneshot_unit_init_cfg_t *, adc_oneshot_unit_handle_t *out)
{
    if (create_unit_fails) {
        return ESP_FAIL;
    }
    units++;
    *out = reinterpret_cast<adc_oneshot_unit_handle_t>(&units);
    return ESP_OK;
}
esp_err_t adc_oneshot_config_channel(adc_oneshot_unit_handle_t, adc_channel_t,
                                     const adc_oneshot_chan_cfg_t *)
{
    return ESP_OK;
}
// 0 V behind an open load switch, as on the board
esp_err_t adc_oneshot_read(adc_oneshot_unit_handle_t, adc_channel_t, int *raw)
{
    EXPECT_EQ(units, 1) << "read from a deleted ADC unit";
    *raw = enable_level ? kRawFull : 0;
    return ESP_OK;
}
esp_err_t adc_oneshot_del_unit(adc_oneshot_unit_handle_t)
{
    units--;
    return ESP_OK;
}
esp_err_t adc_cali_raw_to_voltage(adc_cali_handle_t, int, int *)
{
    return ESP_FAIL;
}
}

class BatteryAdc : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        enable_level = 0;
        units = 0;
        during_settle = nullptr;
        create_unit_fails = false;
    }
};

TEST_F(BatteryAdc, ReadsThroughTheDividerAndSwitchesItOff)
{
    battery_adc_t battery = {};
    const auto cfg = config();
    ASSERT_EQ(battery_adc_create(&cfg, &battery), ESP_OK);
    EXPECT_NEAR(battery_adc_read_mv(&battery), 4000, 5);
    EXPECT_EQ(enable_level, 0);
}

// What made frames refuse automatic updates: a second read that ends first
// switches the divider off under the first, which then sees an empty battery
TEST_F(BatteryAdc, ASecondReaderCannotSwitchTheDividerOffUnderTheFirst)
{
    battery_adc_t battery = {};
    const auto cfg = config();
    ASSERT_EQ(battery_adc_create(&cfg, &battery), ESP_OK);
    std::future<int> second;
    during_settle = [&] {
        second = std::async(std::launch::async, [&] { return battery_adc_read_mv(&battery); });
        // Long enough for it to finish if nothing makes it wait
        second.wait_for(std::chrono::milliseconds(60));
    };
    EXPECT_NEAR(battery_adc_read_mv(&battery), 4000, 5);
    EXPECT_NEAR(second.get(), 4000, 5);
    EXPECT_EQ(enable_level, 0);
}

TEST_F(BatteryAdc, ManyReadersAllSeeTheBattery)
{
    battery_adc_t battery = {};
    auto cfg = config();
    cfg.settle_ms = 1;
    ASSERT_EQ(battery_adc_create(&cfg, &battery), ESP_OK);
    std::atomic<int> wrong{0};
    std::vector<std::thread> tasks;
    for (int t = 0; t < 4; t++) {
        tasks.emplace_back([&] {
            for (int i = 0; i < 25; i++) {
                wrong += battery_adc_read_mv(&battery) < 3900;
            }
        });
    }
    for (auto &task : tasks) {
        task.join();
    }
    EXPECT_EQ(wrong, 0);
}

TEST_F(BatteryAdc, SleepWaitsForAReadAndLaterReadsLeaveTheDividerOff)
{
    battery_adc_t battery = {};
    const auto cfg = config();
    ASSERT_EQ(battery_adc_create(&cfg, &battery), ESP_OK);
    std::future<void> sleep;
    during_settle = [&] {
        sleep = std::async(std::launch::async, [&] { battery_adc_destroy(&battery); });
        sleep.wait_for(std::chrono::milliseconds(60));
        EXPECT_EQ(units, 1);
    };
    EXPECT_NEAR(battery_adc_read_mv(&battery), 4000, 5);
    sleep.get();
    EXPECT_EQ(units, 0);
    EXPECT_EQ(battery_adc_read_mv(&battery), -1);
    EXPECT_EQ(enable_level, 0);
    battery_adc_destroy(&battery);
    EXPECT_EQ(units, 0);
}

TEST_F(BatteryAdc, WithoutAnAdcEveryReadIsUnknown)
{
    battery_adc_t battery = {};
    EXPECT_EQ(battery_adc_read_mv(&battery), -1);
    battery_adc_destroy(&battery);
    create_unit_fails = true;
    const auto cfg = config();
    EXPECT_NE(battery_adc_create(&cfg, &battery), ESP_OK);
    EXPECT_EQ(battery_adc_read_mv(&battery), -1);
}
