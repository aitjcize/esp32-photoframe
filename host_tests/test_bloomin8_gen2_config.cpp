#include <gtest/gtest.h>

#include "fake_nvs.h"

extern "C" {
#include "board_hal.h"
#include "config_manager.h"
}

// A board whose default is portrait
static display_orientation_t boot()
{
    EXPECT_EQ(config_manager_init(), ESP_OK);
    return config_manager_get_display_orientation();
}

TEST(PortraitBoard, NewFrameStaysInPortraitOnceSetUp)
{
    fake_nvs_reset();
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_PORTRAIT);
    fake_nvs_put_str(NVS_NAMESPACE, NVS_WIFI_SSID_KEY, "home");
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_PORTRAIT);
}

TEST(PortraitBoard, SavedChoiceWins)
{
    fake_nvs_reset();
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_PORTRAIT);
    config_manager_set_display_orientation(DISPLAY_ORIENTATION_LANDSCAPE);
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_LANDSCAPE);
}

TEST(PortraitBoard, UpdateKeepsAFrameAlreadyOnWifiInLandscape)
{
    fake_nvs_reset();
    fake_nvs_put_str(NVS_NAMESPACE, NVS_WIFI_SSID_KEY, "home");
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_LANDSCAPE);
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_LANDSCAPE);
}

TEST(PortraitBoard, UpdateKeepsAHotspotFrameInLandscape)
{
    fake_nvs_reset();
    fake_nvs_put_u8(NVS_NAMESPACE, NVS_WIFI_OP_MODE_KEY, WIFI_OP_MODE_HOTSPOT);
    EXPECT_EQ(boot(), DISPLAY_ORIENTATION_LANDSCAPE);
}
