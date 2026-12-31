// Automatic updates are tried again soon after whatever cut one short, with the
// real schedule in NVS (periodic_tasks.c). Time passes by moving the stored run back.
#include <gtest/gtest.h>

#include <ctime>
#include <string>

#include "fake_nvs.h"

extern "C" {
#include "ota_attempt.h"
#include "periodic_tasks.h"
}

namespace
{
constexpr int64_t kMinute = 60;
constexpr int64_t kHour = 60 * kMinute;
constexpr int64_t kDay = 24 * kHour;

int checks;

// Like ota_check_periodic_callback: the check goes on in its own task
esp_err_t Check(void)
{
    checks++;
    ota_attempt_begin();
    return ESP_ERR_NOT_FINISHED;
}

int64_t LastRun()
{
    int64_t last = 0;
    fake_nvs_get_i64_value("periodic", OTA_CHECK_TASK_NAME, &last);
    return last;
}

void Pass(int64_t seconds)
{
    fake_nvs_put_i64("periodic", OTA_CHECK_TASK_NAME, LastRun() - seconds);
}

// Whether a wake checks for an update
bool Wake()
{
    const int before = checks;
    periodic_tasks_check_and_run();
    return checks > before;
}

// Not due just before `seconds`, due then
void ExpectDueIn(int64_t seconds)
{
    Pass(seconds - kMinute);
    EXPECT_FALSE(periodic_tasks_should_run(OTA_CHECK_TASK_NAME)) << seconds;
    Pass(kMinute);
    EXPECT_TRUE(periodic_tasks_should_run(OTA_CHECK_TASK_NAME)) << seconds;
}

std::string LastError()
{
    char buf[128];
    return ota_attempt_last_error(buf, sizeof(buf)) ? buf : "";
}

class OtaAttemptTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        checks = 0;
        periodic_tasks_init();
        periodic_tasks_register(OTA_CHECK_TASK_NAME, Check, kDay);
        ota_attempt_reset();
    }
};

TEST_F(OtaAttemptTest, UpToDateOrInstalledWaitsADay)
{
    ASSERT_TRUE(Wake());
    ota_attempt_conclude();
    EXPECT_EQ(LastError(), "");
    EXPECT_FALSE(Wake());
    ExpectDueIn(kDay);
}

// The frame slept, lost power or crashed before the try ended
TEST_F(OtaAttemptTest, CutShortIsTriedAgainSoon)
{
    ASSERT_TRUE(Wake());
    EXPECT_FALSE(Wake());
    ExpectDueIn(15 * kMinute);
    EXPECT_TRUE(Wake());
}

TEST_F(OtaAttemptTest, FailuresWaitLongerEachTimeThenADay)
{
    for (int64_t wait : {15 * kMinute, kHour, 6 * kHour, kDay, kDay}) {
        ASSERT_TRUE(Wake());
        ota_attempt_failed("OTA update failed");
        EXPECT_EQ(LastError(), "OTA update failed");
        ExpectDueIn(wait);
    }
    // One that works starts over
    ASSERT_TRUE(Wake());
    ota_attempt_conclude();
    Pass(kDay);
    ASSERT_TRUE(Wake());
    ExpectDueIn(15 * kMinute);
}

TEST_F(OtaAttemptTest, ALowBatteryWaitsADayAndSaysWhy)
{
    ASSERT_TRUE(Wake());
    ota_attempt_put_off("Battery too low to update (3510 mV)");
    EXPECT_EQ(LastError(), "Battery too low to update (3510 mV)");
    ExpectDueIn(kDay);
}

TEST_F(OtaAttemptTest, AnInstallTheUserAskedForLeavesTheScheduleAlone)
{
    ASSERT_TRUE(Wake());
    ota_attempt_conclude();
    const int64_t before = LastRun();
    ota_attempt_failed("OTA update failed");
    EXPECT_EQ(LastError(), "");
    EXPECT_EQ(LastRun(), before);
}

TEST_F(OtaAttemptTest, NoErrorWhileATryIsOpen)
{
    ASSERT_TRUE(Wake());
    ota_attempt_failed("OTA update failed");
    Pass(kDay);
    ASSERT_TRUE(Wake());
    EXPECT_EQ(LastError(), "");
}

TEST_F(OtaAttemptTest, AChannelChangeForgetsEarlierTries)
{
    ASSERT_TRUE(Wake());
    ota_attempt_failed("OTA update failed");
    ota_attempt_reset();
    EXPECT_EQ(LastError(), "");
    Pass(kDay);
    ASSERT_TRUE(Wake());
    ExpectDueIn(15 * kMinute);
}

// Power lost after any number of the writes of a try never makes it wait a day
TEST_F(OtaAttemptTest, PowerLostWhileBeginningLeavesItDueSoon)
{
    for (int writes = 0; writes <= 3; writes++) {
        SetUp();
        fake_nvs_put_i64("periodic", OTA_CHECK_TASK_NAME, time(nullptr) - kDay);
        fake_nvs_lose_power_after(writes);
        ASSERT_TRUE(Wake());
        fake_nvs_lose_power_after(-1);
        Pass(15 * kMinute);
        EXPECT_TRUE(Wake()) << writes;
    }
}

// Stamped before NTP corrected a clock that ran ahead
TEST_F(OtaAttemptTest, ARunFromTheFutureDoesNotStopTheChecks)
{
    fake_nvs_put_i64("periodic", OTA_CHECK_TASK_NAME, time(nullptr) + 300 * kDay);
    EXPECT_TRUE(Wake());
    fake_nvs_put_i64("periodic", OTA_CHECK_TASK_NAME, time(nullptr) + kMinute);
    EXPECT_FALSE(Wake()) << "a clock corrected by a minute";
}

TEST_F(OtaAttemptTest, OnlyARegisteredTaskCanBePutOff)
{
    EXPECT_EQ(periodic_tasks_run_in("nothing", 60), ESP_ERR_NOT_FOUND);
    EXPECT_EQ(periodic_tasks_run_in(nullptr, 60), ESP_ERR_NOT_FOUND);
}
}  // namespace
