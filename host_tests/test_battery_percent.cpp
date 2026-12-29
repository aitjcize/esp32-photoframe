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

TEST(BatteryPercent, FourNimhCells)
{
    EXPECT_EQ(battery_percent_from_mv_4x_nimh(5600), 100);
    EXPECT_EQ(battery_percent_from_mv_4x_nimh(5000), 50);
    EXPECT_EQ(battery_percent_from_mv_4x_nimh(4600), 10);
    EXPECT_EQ(battery_percent_from_mv_4x_nimh(4200), 0);
}

TEST(BatteryPercent, NeverRisesAsVoltageFalls)
{
    for (auto percent : {battery_percent_from_mv, battery_percent_from_mv_4x_nimh}) {
        int last = 100;
        for (int mv = 5600; mv >= 3000; mv--) {
            int pct = percent(mv);
            EXPECT_LE(pct, last) << mv;
            EXPECT_GE(pct, 0);
            last = pct;
        }
    }
}

// PicPak: the button shares the battery's pin
TEST(BatteryPercent, KeepsTheLastReadingWhileTheButtonIsDown)
{
    EXPECT_EQ(battery_mv_beside_key(3800, -1), 3800);
    EXPECT_EQ(battery_mv_beside_key(12, 3800), 3800);
    EXPECT_EQ(battery_mv_beside_key(2100, 3800), 3800);  // released halfway
    EXPECT_EQ(battery_mv_beside_key(12, -1), -1);
    EXPECT_EQ(battery_mv_beside_key(3100, 3800), 3100);
}
