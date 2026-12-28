#include <gtest/gtest.h>

extern "C" {
#include "bq27220.h"
#include "display_guard.h"
}

namespace
{
int waits, attempts, draws, scheduled_at, teardowns;
bool locked;
int expected_reg, value;

bool read_reg(uint8_t reg, uint8_t data[2])
{
    EXPECT_EQ(reg, expected_reg);
    if (value < 0)
        return false;
    data[0] = value & 0xff;
    data[1] = value >> 8;
    return true;
}
}  // namespace

extern "C" esp_err_t display_manager_lock(void)
{
    attempts++;
    if (waits < 0)
        return ESP_ERR_INVALID_STATE;
    if (waits > 0) {
        waits--;
        return ESP_ERR_TIMEOUT;
    }
    locked = true;
    return ESP_OK;
}

extern "C" void display_manager_unlock(void)
{
    EXPECT_TRUE(locked);
    locked = false;
}

extern "C" esp_err_t splash_screen_display(void)
{
    EXPECT_TRUE(locked);
    draws++;
    return ESP_OK;
}

extern "C" esp_err_t splash_screen_display_setup_complete(const char *hostname)
{
    EXPECT_TRUE(locked);
    EXPECT_STREQ(hostname, "frame");
    draws++;
    return ESP_FAIL;
}

TEST(StickySleep, FinishesTheRefreshBeforeSchedulingAndTeardown)
{
    waits = 2;
    attempts = 0;
    locked = false;
    scheduled_at = -1;
    teardowns = 0;
    display_prepare_for_sleep(
        [] {
            EXPECT_TRUE(locked);
            scheduled_at = attempts;
        },
        [] {
            EXPECT_TRUE(locked);
            EXPECT_EQ(scheduled_at, 3);
            teardowns++;
        });
    EXPECT_EQ(scheduled_at, 3);
    EXPECT_EQ(teardowns, 1);
    EXPECT_EQ(attempts, 3);
    EXPECT_TRUE(locked);
}

TEST(StickySleep, EarlyWakeCanSleepWithoutTheDisplayMutex)
{
    waits = -1;
    attempts = 0;
    locked = false;
    teardowns = 0;
    display_prepare_for_sleep([] {}, [] { teardowns++; });
    EXPECT_EQ(teardowns, 1);
    EXPECT_EQ(attempts, 1);
    EXPECT_FALSE(locked);
}

TEST(StickySleep, BothSetupScreensSerializeWithSleepAndUnlockAfterFailure)
{
    waits = 1;
    draws = 0;
    locked = false;
    EXPECT_EQ(display_setup_qr("frame"), ESP_ERR_TIMEOUT);
    EXPECT_EQ(draws, 0);
    EXPECT_EQ(display_setup_qr(NULL), ESP_OK);
    EXPECT_FALSE(locked);
    EXPECT_EQ(display_setup_qr("frame"), ESP_FAIL);
    EXPECT_FALSE(locked);
    EXPECT_EQ(draws, 2);
}

TEST(StickyGauge, VoltageAndStateOfCharge)
{
    expected_reg = 0x08;
    for (int mv : {-1, 3701, 5000, 5001, 65535}) {
        value = mv;
        EXPECT_EQ(bq27220_voltage_mv(read_reg), mv > 5000 ? -1 : mv);
    }
    expected_reg = 0x2c;
    for (int soc : {-1, 0, 99, 100, 101, 256}) {
        value = soc;
        EXPECT_EQ(bq27220_percent(read_reg), soc > 100 ? -1 : soc);
    }
}

TEST(StickyGauge, ChargingRequiresUsbAndPositiveSignedCurrent)
{
    expected_reg = -1;
    value = 123;
    EXPECT_FALSE(bq27220_charging(read_reg, false));
    expected_reg = 0x14;
    for (int ma : {-1, 0, 1, 400, 0x8000, 0xfff0}) {
        value = ma;
        EXPECT_EQ(bq27220_charging(read_reg, true), ma > 0 && ma < 0x8000);
    }
}
