#include <gtest/gtest.h>

#include <cstring>

#include "fake_nvs.h"
extern "C" {
#include "ota_store.h"
}

namespace
{
ota_status_t boot(const char *current = "v2.26.0")
{
    ota_status_t status = {};
    strcpy(status.current_version, current);
    ota_store_load(&status);
    return status;
}

TEST(OtaStore, LegacyOfferIsStableAndBusyStatesCannotSurviveABoot)
{
    fake_nvs_reset();
    EXPECT_FALSE(boot().dev_channel);
    fake_nvs_put_str("ota", "latest_ver", "v2.27.0");
    fake_nvs_put_u8("ota", "state", OTA_STATE_UPDATE_AVAILABLE);
    EXPECT_EQ(boot().state, OTA_STATE_UPDATE_AVAILABLE);
    EXPECT_EQ(boot("v2.27.0").state, OTA_STATE_IDLE);
    fake_nvs_put_u8("ota", "state", OTA_STATE_CHECKING);
    EXPECT_EQ(boot().state, OTA_STATE_IDLE);
    fake_nvs_put_u8("ota", "dev_channel", 2);
    EXPECT_FALSE(boot().dev_channel);
}

TEST(OtaStore, SwitchClearsPreviousOffersAndCachesOnlyForThisChannel)
{
    fake_nvs_reset();
    fake_nvs_put_str("ota", "latest_ver", "v2.27.0");
    ASSERT_EQ(ota_store_switch(true), ESP_OK);
    ota_status_t status = boot();
    EXPECT_TRUE(status.dev_channel);
    EXPECT_STREQ(status.latest_version, "");
    status.state = OTA_STATE_UPDATE_AVAILABLE;
    strcpy(status.latest_version, "dev-0000001");
    ASSERT_EQ(ota_store_save_offer(&status), ESP_OK);
    EXPECT_EQ(boot("dev-fffffff").state, OTA_STATE_UPDATE_AVAILABLE);
    EXPECT_EQ(boot("dev-0000001").state, OTA_STATE_IDLE);
    ASSERT_EQ(ota_store_switch(false), ESP_OK);
    EXPECT_FALSE(boot().dev_channel);
    EXPECT_STREQ(boot().latest_version, "");
    ASSERT_EQ(ota_store_switch(true), ESP_OK);
    EXPECT_EQ(boot().state, OTA_STATE_IDLE);
    EXPECT_STREQ(boot().latest_version, "");
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

TEST(OtaStore, PowerLossCannotRestoreAnOfferFromBeforeTheSwitch)
{
    for (int writes = 0; writes <= 2; writes++) {
        fake_nvs_reset();
        fake_nvs_put_str("ota", "latest_ver", "v2.27.0");
        fake_nvs_put_str("ota", "dev_latest", "dev-1111111");
        fake_nvs_put_u8("ota", "dev_state", OTA_STATE_UPDATE_AVAILABLE);
        fake_nvs_lose_power_after(writes);
        ota_store_switch(true);
        fake_nvs_lose_power_after(-1);
        auto status = boot();
        EXPECT_STREQ(status.latest_version, status.dev_channel ? "" : "v2.27.0");
    }
}

TEST(OtaStore, FailedSettingsWritesAreReported)
{
    fake_nvs_reset();
    fake_nvs_fail_open(ESP_FAIL);
    EXPECT_EQ(ota_store_switch(true), ESP_FAIL);
    fake_nvs_reset();
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(ota_store_switch(true), ESP_FAIL);
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}
}  // namespace
