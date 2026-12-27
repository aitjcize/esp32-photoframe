#include <gtest/gtest.h>

#include <ctime>

#include "fake_nvs.h"

extern "C" {
#include "clock_sync.h"
#include "nvs.h"
#include "periodic_tasks.h"
}

namespace
{
constexpr int64_t kHour = 3600;
constexpr const char *kTry = "clock_try";

bool answers;

// What the firmware's task does
esp_err_t Sync(void)
{
    if (!answers) {
        return ESP_ERR_TIMEOUT;
    }
    clock_sync_done();
    return ESP_OK;
}

void StoredAgo(const char *name, int64_t seconds)
{
    nvs_handle_t handle;
    ASSERT_EQ(nvs_open("periodic", NVS_READWRITE, &handle), ESP_OK);
    ASSERT_EQ(nvs_set_i64(handle, name, time(nullptr) - seconds), ESP_OK);
    nvs_commit(handle);
    nvs_close(handle);
}

class ClockSyncTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        answers = true;
        periodic_tasks_init();
        periodic_tasks_register(SNTP_TASK_NAME, Sync, 24 * 60 * 60);
    }
};

TEST_F(ClockSyncTest, NotWhileTheLastSyncIsFresh)
{
    EXPECT_TRUE(clock_sync_due()) << "never set";
    periodic_tasks_check_and_run();
    EXPECT_FALSE(clock_sync_due());
    // Without an external RTC every boot forces the next sync
    periodic_tasks_force_run(SNTP_TASK_NAME);
    EXPECT_FALSE(clock_sync_due());
}

// A wake that joined WiFi for the clock must set it: the task alone would wait
// for its full day
TEST_F(ClockSyncTest, AWakeThatIsDueRunsTheSync)
{
    StoredAgo(SNTP_TASK_NAME, 21 * kHour);
    StoredAgo(kTry, 21 * kHour);
    ASSERT_TRUE(clock_sync_due());
    EXPECT_FALSE(periodic_tasks_should_run(SNTP_TASK_NAME));
    clock_sync_begin();
    EXPECT_TRUE(periodic_tasks_should_run(SNTP_TASK_NAME));
    periodic_tasks_check_and_run();
    EXPECT_FALSE(periodic_tasks_should_run(SNTP_TASK_NAME));
    EXPECT_FALSE(clock_sync_due());
}

// Out of range, a battery frame doesn't look for WiFi again on every rotation
TEST_F(ClockSyncTest, AFailedTryWaitsForTheNextDay)
{
    answers = false;
    StoredAgo(SNTP_TASK_NAME, 100 * kHour);
    StoredAgo(kTry, 100 * kHour);
    clock_sync_begin();
    periodic_tasks_check_and_run();
    EXPECT_FALSE(clock_sync_due());
    // The sync stays due for a wake that has WiFi anyway
    EXPECT_TRUE(periodic_tasks_should_run(SNTP_TASK_NAME));
}

// The try was stored with a clock that ran fast, or was never set
TEST_F(ClockSyncTest, CountsFromTheCorrectedTime)
{
    for (int64_t ago : {-kHour, 100 * kHour}) {
        clock_sync_begin();
        StoredAgo(kTry, ago);
        periodic_tasks_check_and_run();
        EXPECT_FALSE(clock_sync_due()) << ago;
    }
}

TEST_F(ClockSyncTest, ANewTimeServerIsTriedOnTheNextWake)
{
    clock_sync_begin();
    ASSERT_FALSE(clock_sync_due());
    clock_sync_forget_try();
    EXPECT_TRUE(clock_sync_due());
}
}  // namespace
