// A scheduled wake's handshake with installs (ota_wake.c, specs/ota/OtaWake.tla)
#include <gtest/gtest.h>

extern "C" {
#include "ota_wake.h"
}

TEST(OtaWake, WaitsForARunningInstallThenSleeps)
{
    EXPECT_EQ(ota_wake_wait_step(true, false, false), OTA_WAKE_WAIT);
    EXPECT_EQ(ota_wake_wait_step(true, true, false), OTA_WAKE_WAIT);
    EXPECT_EQ(ota_wake_wait_step(false, false, false), OTA_WAKE_DONE);
    EXPECT_EQ(ota_wake_wait_step(false, false, true), OTA_WAKE_DONE);
}

TEST(OtaWake, OutOfTimeCancelsUnlessFinishing)
{
    EXPECT_EQ(ota_wake_wait_step(true, false, true), OTA_WAKE_CANCEL);
    // Switching the boot partition always completes
    EXPECT_EQ(ota_wake_wait_step(true, true, true), OTA_WAKE_WAIT_FINISH);
}

// An install started after the wait could switch the boot partition while
// the wake notifies HA, and the frame would deep-sleep into new firmware
TEST(OtaWake, NoInstallStartsOnceTheWakeStopsWaiting)
{
    EXPECT_TRUE(ota_wake_admits(false, false));
    EXPECT_FALSE(ota_wake_admits(false, true));
    EXPECT_TRUE(ota_wake_admits(true, true));
}

TEST(OtaWake, OnlyTheRestartIntoTheInstallSleeps)
{
    EXPECT_TRUE(ota_wake_sleeps_after(true, true));
    // Power lost between writing the flag and the restart
    EXPECT_FALSE(ota_wake_sleeps_after(true, false));
    EXPECT_FALSE(ota_wake_sleeps_after(false, true));
}
