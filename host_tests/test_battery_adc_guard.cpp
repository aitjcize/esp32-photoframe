#include <gtest/gtest.h>

#include "battery_adc_guard.h"

struct battery_adc {
    bool locked;
    bool destroyed;
};

static battery_adc_t battery;

BaseType_t xSemaphoreTake(SemaphoreHandle_t sem, TickType_t wait)
{
    EXPECT_EQ(sem, &battery);
    EXPECT_EQ(wait, portMAX_DELAY);
    EXPECT_FALSE(battery.locked);
    battery.locked = true;
    return pdTRUE;
}

BaseType_t xSemaphoreGive(SemaphoreHandle_t sem)
{
    EXPECT_EQ(sem, &battery);
    EXPECT_TRUE(battery.locked);
    battery.locked = false;
    return pdTRUE;
}

int battery_adc_read_mv(battery_adc_t *adc)
{
    EXPECT_EQ(adc, &battery);
    EXPECT_TRUE(battery.locked);
    EXPECT_FALSE(battery.destroyed);
    return 3800;
}

void battery_adc_destroy(battery_adc_t *adc)
{
    EXPECT_EQ(adc, &battery);
    EXPECT_TRUE(battery.locked);
    battery.destroyed = true;
}

TEST(BatteryAdcGuard, ReadAndSleepUseTheSameLockAndLateReadsLeaveTheDividerOff)
{
    battery = {};
    battery_adc_guard_t guard = {&battery, &battery};
    EXPECT_EQ(battery_adc_guard_read_mv(&guard), 3800);
    EXPECT_FALSE(battery.locked);
    battery_adc_guard_close(&guard);
    EXPECT_TRUE(battery.destroyed);
    EXPECT_FALSE(battery.locked);
    EXPECT_EQ(battery_adc_guard_read_mv(&guard), -1);
    EXPECT_FALSE(battery.locked);
}
