#include <gtest/gtest.h>

extern "C" {
#include "battery_percent.h"
}

TEST(BatteryPercent, FullAndEmptyClamp)
{
    EXPECT_EQ(battery_percent_from_mv(4300), 100);
    EXPECT_EQ(battery_percent_from_mv(4150), 100);
    EXPECT_EQ(battery_percent_from_mv(3270), 0);
    EXPECT_EQ(battery_percent_from_mv(3000), 0);
}

TEST(BatteryPercent, FollowsTheCurveNotAStraightLine)
{
    EXPECT_EQ(battery_percent_from_mv(3960), 90);
    EXPECT_EQ(battery_percent_from_mv(3750), 50);
    EXPECT_EQ(battery_percent_from_mv(3410), 10);
    // a 3.3-4.2 V line would say 44%
    EXPECT_EQ(battery_percent_from_mv(3700), 42);
}

TEST(BatteryPercent, InterpolatesBetweenPoints)
{
    EXPECT_EQ(battery_percent_from_mv(3775), 55);
    EXPECT_EQ(battery_percent_from_mv(3285), 2);
}

TEST(BatteryPercent, NeverRisesAsVoltageFalls)
{
    int last = 100;
    for (int mv = 4300; mv >= 3000; mv--) {
        int pct = battery_percent_from_mv(mv);
        EXPECT_LE(pct, last) << mv;
        EXPECT_GE(pct, 0);
        last = pct;
    }
}
