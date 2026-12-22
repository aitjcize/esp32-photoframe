// The trial of new firmware (ota_trial.c) on the fake NVS: what each boot
// writes, and in what order against the partition switch, which is what
// specs/ota/OtaUpdate.tla proves safe against power loss.

#include <gtest/gtest.h>

#include <string>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "config.h"
#include "ota_trial.h"
}

namespace
{

const char *kNs = "ota";

struct Frame {
    bool invalid = false;
    bool boot_ok = true;
    std::vector<std::string> calls;
    // What NVS held when the partition was switched or the image confirmed
    std::string rolled_back_at_switch;
    bool trial_at_switch = false;
    bool trial_at_confirm = false;
};
Frame g;

bool Has(const char *key)
{
    return fake_nvs_has(kNs, key);
}

std::string Str(const char *key)
{
    std::string v;
    return fake_nvs_get_str_value(kNs, key, &v) ? v : "<none>";
}

bool HasInvalid(void)
{
    return g.invalid;
}

bool SetBoot(const char *label)
{
    g.calls.push_back(std::string("set_boot ") + label);
    g.rolled_back_at_switch = Str("rolled_back");
    g.trial_at_switch = Has("trial_from");
    return g.boot_ok;
}

void Confirm(void)
{
    g.calls.push_back("confirm");
    g.trial_at_confirm = Has("trial_from");
}

void Restart(void)
{
    g.calls.push_back("restart");
}

void Boot(const char *label, const char *version, bool crash = false)
{
    const ota_trial_boot_t boot = {label, version, crash, HasInvalid, SetBoot, Confirm, Restart};
    ota_trial_boot(&boot);
}

class OtaTrialBoot : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        g = Frame();
        // v2.0.0 on ota_0 installed v2.1.0 into ota_1
        ASSERT_EQ(ota_trial_start("ota_0", "v2.0.0", "v2.1.0"), ESP_OK);
    }
};

TEST_F(OtaTrialBoot, StartRecordsTheTrial)
{
    EXPECT_EQ(Str("trial_from"), "ota_0");
    EXPECT_EQ(Str("trial_from_ver"), "v2.0.0");
    EXPECT_EQ(Str("trial_ver"), "v2.1.0");
    uint8_t crashes = 9;
    EXPECT_TRUE(fake_nvs_get_u8_value(kNs, "trial_crashes", &crashes));
    EXPECT_EQ(crashes, 0);
    EXPECT_FALSE(ota_trial_pending());
}

TEST_F(OtaTrialBoot, NewFirmwareIsOnTrialUntilHealthy)
{
    Boot("ota_1", "v2.1.0");
    EXPECT_TRUE(ota_trial_pending());
    EXPECT_TRUE(ota_trial_awaits_health("v2.1.0"));
    EXPECT_TRUE(g.calls.empty());
    EXPECT_TRUE(ota_trial_mark_healthy("v2.1.0"));
    EXPECT_FALSE(ota_trial_pending());
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_FALSE(Has("trial_crashes"));
    EXPECT_FALSE(Has("trial_ran"));
    // Once only
    EXPECT_FALSE(ota_trial_mark_healthy("v2.1.0"));
}

TEST_F(OtaTrialBoot, RollingBackRemembersTheVersionBeforeSwitching)
{
    for (int i = 0; i < OTA_TRIAL_MAX_CRASHES - 1; i++) {
        Boot("ota_1", "v2.1.0", true);
    }
    EXPECT_TRUE(g.calls.empty());
    Boot("ota_1", "v2.1.0", true);

    EXPECT_EQ(g.calls, (std::vector<std::string>{"set_boot ota_0", "restart"}));
    EXPECT_EQ(g.rolled_back_at_switch, "v2.1.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.1.0");
    // Kept for the previous firmware to drop, so a reset that undoes the switch
    // finds the trial again
    EXPECT_TRUE(Has("trial_from"));
}

TEST_F(OtaTrialBoot, ThePreviousFirmwareConfirmsItselfThenDropsTheTrial)
{
    for (int i = 0; i < OTA_TRIAL_MAX_CRASHES; i++) {
        Boot("ota_1", "v2.1.0", true);
    }
    g.calls.clear();
    Boot("ota_0", "v2.0.0");

    EXPECT_EQ(g.calls, (std::vector<std::string>{"confirm"}));
    EXPECT_TRUE(g.trial_at_confirm);
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_EQ(Str("rolled_back"), "v2.1.0");
    EXPECT_FALSE(ota_trial_pending());
}

TEST_F(OtaTrialBoot, AResetUndoingTheSwitchCountsOnFromTheTrial)
{
    for (int i = 0; i < OTA_TRIAL_MAX_CRASHES; i++) {
        Boot("ota_1", "v2.1.0", true);
    }
    // Power lost before v2.0.0 confirmed itself: the bootloader went back to
    // v2.1.0, which still has its trial and rolls back at its next crash
    g.calls.clear();
    Boot("ota_1", "v2.1.0");
    EXPECT_TRUE(ota_trial_pending());
    Boot("ota_1", "v2.1.0", true);
    EXPECT_EQ(g.calls, (std::vector<std::string>{"set_boot ota_0", "restart"}));
}

TEST_F(OtaTrialBoot, NothingToGoBackToKeepsTheFirmware)
{
    g.boot_ok = false;
    for (int i = 0; i < OTA_TRIAL_MAX_CRASHES; i++) {
        Boot("ota_1", "v2.1.0", true);
    }
    EXPECT_EQ(g.calls, (std::vector<std::string>{"set_boot ota_0"}));
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_FALSE(Has("rolled_back"));
    EXPECT_STREQ(ota_trial_rolled_back(false), "");
}

TEST_F(OtaTrialBoot, NothingToGoBackToKeepsTheVersionRememberedBefore)
{
    // A newer release that crashed before; v2.1.0 went on by hand
    fake_nvs_put_str(kNs, "rolled_back", "v2.2.0");
    g.boot_ok = false;
    for (int i = 0; i < OTA_TRIAL_MAX_CRASHES; i++) {
        Boot("ota_1", "v2.1.0", true);
    }
    EXPECT_EQ(g.rolled_back_at_switch, "v2.1.0");
    EXPECT_EQ(Str("rolled_back"), "v2.2.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.2.0");
}

TEST_F(OtaTrialBoot, MigratesOldDevRollbackBeforeRecordingARelease)
{
    fake_nvs_put_str(kNs, "rolled_back", "dev-abcdef0");
    g.invalid = true;
    Boot("ota_0", "v2.0.0");
    Boot("ota_0", "v2.0.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.1.0");
    EXPECT_STREQ(ota_trial_rolled_back(true), "dev-abcdef0");
    Boot("ota_0", "v2.2.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "");
    EXPECT_STREQ(ota_trial_rolled_back(true), "dev-abcdef0");
}

TEST_F(OtaTrialBoot, LegacyDevRollbackIsNewerThanAnExistingDevSlot)
{
    fake_nvs_put_str(kNs, "dev_rollback", "dev-aaaaaaa");
    fake_nvs_put_str(kNs, "rolled_back", "dev-bbbbbbb");
    Boot("ota_0", "v2.0.0");
    EXPECT_EQ(Str("dev_rollback"), "dev-bbbbbbb");
    EXPECT_FALSE(Has("rolled_back"));
    Boot("ota_0", "v2.0.0");
    EXPECT_STREQ(ota_trial_rolled_back(true), "dev-bbbbbbb");
}

TEST_F(OtaTrialBoot, ExcludesBothFailuresIncludingAReleaseServedOnDev)
{
    fake_nvs_put_str(kNs, "rolled_back", "v2.1.0");
    fake_nvs_put_str(kNs, "dev_rollback", "dev-abcdef0");
    Boot("ota_0", "v2.0.0");
    auto install = [](bool dev, const char *latest) {
        return ota_trial_should_auto_install(true, "v2.0.0", dev, true, latest);
    };
    EXPECT_FALSE(install(false, "v2.1.0"));
    EXPECT_FALSE(install(true, "v2.1.0"));
    EXPECT_FALSE(install(true, "dev-abcdef0"));
    EXPECT_TRUE(install(true, "dev-abcdef1"));
    EXPECT_TRUE(install(false, "v2.2.0"));
}

TEST_F(OtaTrialBoot, DevRollbackPreservesFailedRelease)
{
    g.invalid = true;
    Boot("ota_0", "v2.0.0");
    ASSERT_EQ(Str("rolled_back"), "v2.1.0");
    ASSERT_EQ(ota_trial_start("ota_0", "v2.0.0", "dev-abcdef0"), ESP_OK);
    Boot("ota_0", "v2.0.0");
    Boot("ota_0", "v2.0.0");
    EXPECT_EQ(Str("rolled_back"), "v2.1.0");
    EXPECT_EQ(Str("dev_rollback"), "dev-abcdef0");
    Boot("ota_1", "dev-abcdef0");
    EXPECT_TRUE(ota_trial_awaits_health("dev-abcdef0"));
    ota_trial_mark_healthy("dev-abcdef0");
    EXPECT_FALSE(Has("dev_rollback"));
    EXPECT_EQ(Str("rolled_back"), "v2.1.0");
}

TEST_F(OtaTrialBoot, BootloaderRollbackIsRemembered)
{
    g.invalid = true;
    Boot("ota_0", "v2.0.0", true);
    EXPECT_EQ(g.calls, (std::vector<std::string>{"confirm"}));
    EXPECT_EQ(Str("rolled_back"), "v2.1.0");
    EXPECT_FALSE(Has("trial_from"));
}

// The install was cut off before its switch: the old firmware boots again
TEST_F(OtaTrialBoot, InstallThatNeverSwitchedDropsTheTrial)
{
    Boot("ota_0", "v2.0.0");
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_FALSE(Has("rolled_back"));
    EXPECT_FALSE(ota_trial_pending());
}

TEST_F(OtaTrialBoot, CancelForgetsTheTrial)
{
    ota_trial_cancel();
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_FALSE(Has("trial_ver"));
    Boot("ota_1", "v2.1.0");
    EXPECT_FALSE(ota_trial_pending());
}

TEST_F(OtaTrialBoot, StartEndsTheRunningFirmwaresTrial)
{
    Boot("ota_1", "v2.1.0");
    ASSERT_TRUE(ota_trial_pending());
    ASSERT_EQ(ota_trial_start("ota_1", "v2.1.0", "v2.2.0"), ESP_OK);
    EXPECT_FALSE(ota_trial_pending());
    EXPECT_EQ(Str("trial_ver"), "v2.2.0");
}

TEST(OtaTrialStart, AFailedWriteLeavesNoTrial)
{
    fake_nvs_reset();
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(ota_trial_start("ota_0", "v2.0.0", "v2.1.0"), ESP_FAIL);
    fake_nvs_fail_commit(ESP_OK);
    EXPECT_FALSE(fake_nvs_has(kNs, "trial_from"));
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

// The bootloader reverted it, but power was lost while it rewrote otadata, so
// no partition reads as invalid: the trial firmware's mark still tells
TEST_F(OtaTrialBoot, BackFromATrialThatRanIsRememberedWithoutTheBootloadersRecord)
{
    Boot("ota_1", "v2.1.0");
    EXPECT_TRUE(Has("trial_ran"));
    Boot("ota_0", "v2.0.0", true);
    EXPECT_EQ(Str("rolled_back"), "v2.1.0");
    EXPECT_FALSE(Has("trial_from"));
    EXPECT_FALSE(Has("trial_ran"));
}

TEST_F(OtaTrialBoot, ANewTrialClearsAnOldMark)
{
    fake_nvs_put_u8(kNs, "trial_ran", 1);
    ASSERT_EQ(ota_trial_start("ota_0", "v2.0.0", "v2.1.0"), ESP_OK);
    EXPECT_FALSE(Has("trial_ran"));
    // Cut off before the switch: never ran, so not a rollback
    Boot("ota_0", "v2.0.0");
    EXPECT_FALSE(Has("rolled_back"));
}

TEST(OtaTrialBootRolledBack, ForgottenOnceRunningNewer)
{
    fake_nvs_reset();
    fake_nvs_put_str(kNs, "rolled_back", "v2.1.0");
    Boot("ota_0", "v2.0.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.1.0");
    Boot("ota_1", "v2.2.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "");
    EXPECT_FALSE(fake_nvs_has(kNs, "rolled_back"));
}

// Installed again by hand: kept until it proves healthy, or a power loss
// sending the frame back before then would leave nothing to stop an
// automatic update installing it once more
TEST(OtaTrialBootRolledBack, RunningItAgainForgetsItOnlyOnceHealthy)
{
    fake_nvs_reset();
    fake_nvs_put_str(kNs, "rolled_back", "v2.1.0");
    Boot("ota_1", "v2.1.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.1.0");
    EXPECT_TRUE(fake_nvs_has(kNs, "rolled_back"));
    // Flashed over USB, no trial: the health timer still runs for it
    EXPECT_FALSE(ota_trial_pending());
    EXPECT_TRUE(ota_trial_awaits_health("v2.1.0"));
    EXPECT_FALSE(ota_trial_mark_healthy("v2.1.0"));
    EXPECT_FALSE(ota_trial_awaits_health("v2.1.0"));
    EXPECT_STREQ(ota_trial_rolled_back(false), "");
    EXPECT_FALSE(fake_nvs_has(kNs, "rolled_back"));
}

TEST(OtaTrialBootRolledBack, HealthyOtherFirmwareKeepsIt)
{
    fake_nvs_reset();
    fake_nvs_put_str(kNs, "rolled_back", "v2.1.0");
    Boot("ota_0", "v2.0.0");
    EXPECT_FALSE(ota_trial_awaits_health("v2.0.0"));
    ota_trial_mark_healthy("v2.0.0");
    EXPECT_STREQ(ota_trial_rolled_back(false), "v2.1.0");
    EXPECT_TRUE(fake_nvs_has(kNs, "rolled_back"));
}

}  // namespace
