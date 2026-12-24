// What a sleep leaves in NVS on a board whose companion cuts the power, and
// the clock restored from the companion's alarm (sleep_record.c)
#include <gtest/gtest.h>

#include "fake_nvs.h"

extern "C" {
#include "sleep_record.h"
}

namespace
{
const time_t kAlarm = 1798000000;

class SleepRecord : public testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
    }
    void TearDown() override
    {
        EXPECT_EQ(fake_nvs_open_handles(), 0);
    }
};
}  // namespace

TEST_F(SleepRecord, SurvivesAPowerCut)
{
    sleep_record_t saved = {kAlarm, kAlarm - 3, kAlarm + 600, 4, 0};
    sleep_record_save(&saved);
    sleep_record_t loaded = {};
    ASSERT_TRUE(sleep_record_load(&loaded));
    EXPECT_EQ(loaded.alarm_at, kAlarm);
    EXPECT_EQ(loaded.target, kAlarm - 3);
    EXPECT_EQ(loaded.retry_after, kAlarm + 600);
    EXPECT_EQ(loaded.failures, 4u);
}

TEST_F(SleepRecord, MissingOrForeignRecordLoadsAsNothing)
{
    sleep_record_t loaded = {1, 2, 3, 4, 5};
    EXPECT_FALSE(sleep_record_load(&loaded));
    EXPECT_EQ(loaded.alarm_at, 0);
    EXPECT_EQ(loaded.failures, 0u);
    fake_nvs_put_blob("sleep", "record", std::vector<uint8_t>(8, 0xFF));
    EXPECT_FALSE(sleep_record_load(&loaded));
    EXPECT_EQ(loaded.alarm_at, 0);
}

TEST_F(SleepRecord, AlarmNeverFiresWhileThePowerIsBeingCut)
{
    EXPECT_EQ(sleep_record_alarm_delay(kAlarm, kAlarm - 3600), 3600u);
    for (int left : {15, 1, 0, -100}) {
        EXPECT_EQ(sleep_record_alarm_delay(kAlarm, kAlarm - left), 15u) << left;
    }
}

TEST_F(SleepRecord, ClockComesFromTheAlarm)
{
    const sleep_record_t record = {kAlarm, kAlarm, 0, 0, 0};
    // Fired: it is that time, plus the boot
    EXPECT_EQ(sleep_record_clock(&record, BOARD_HAL_WAKE_TIMER, 0, 2), kAlarm + 2);
    // Woken before it by the key, which leaves it running
    EXPECT_EQ(sleep_record_clock(&record, BOARD_HAL_WAKE_BUTTON, 600, 2), kAlarm - 598);
}

TEST_F(SleepRecord, ClockIsUnknownWithoutARunningAlarm)
{
    const sleep_record_t record = {kAlarm, kAlarm, 0, 0, 0};
    // The companion was reset and forgot the alarm
    EXPECT_EQ(sleep_record_clock(&record, BOARD_HAL_WAKE_POWER_ON, 0, 2), 0);
    EXPECT_EQ(sleep_record_clock(&record, BOARD_HAL_WAKE_BUTTON, 0, 2), 0);
    const sleep_record_t none = {};
    EXPECT_EQ(sleep_record_clock(&none, BOARD_HAL_WAKE_TIMER, 0, 2), 0);
    EXPECT_EQ(sleep_record_clock(&none, BOARD_HAL_WAKE_BUTTON, 600, 2), 0);
}
