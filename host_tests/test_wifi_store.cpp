// wifi_store.c and config_manager_set_wifi_credentials: the saved WiFi setup's
// multi-key changes, with power cut after every NVS write (specs/wifi).

#include <gtest/gtest.h>

#include <string>

#include "fake_nvs.h"

extern "C" {
#include "config.h"
#include "config_manager.h"
#include "wifi_store.h"
}

namespace
{

const std::string NS = NVS_NAMESPACE;

class WifiStoreTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
    }

    // A frame on network H, or in hotspot mode with H still saved
    void Seed(bool hotspot)
    {
        fake_nvs_reset();
        fake_nvs_put_str(NS, NVS_WIFI_SSID_KEY, "H");
        fake_nvs_put_str(NS, NVS_WIFI_PASS_KEY, "hpass");
        fake_nvs_put_str(NS, NVS_SETUP_PASS_KEY, "abcdefghjkmn");
        fake_nvs_put_str(NS, NVS_HOTSPOT_PASS_KEY, "23456789abcd");
        fake_nvs_put_u8(NS, NVS_WIFI_OP_MODE_KEY,
                        hotspot ? WIFI_OP_MODE_HOTSPOT : WIFI_OP_MODE_STA);
        ASSERT_EQ(config_manager_init(), ESP_OK);
    }

    std::string Str(const char *key)
    {
        std::string v;
        return fake_nvs_get_str_value(NS, key, &v) ? v : "";
    }

    uint8_t U8(const char *key)
    {
        uint8_t v = 0;
        return fake_nvs_get_u8_value(NS, key, &v) ? v : 0;
    }

    // What the next boot does with the NVS as it stands
    std::string Boot()
    {
        if (U8(NVS_WIFI_OP_MODE_KEY) == WIFI_OP_MODE_HOTSPOT) {
            return "hotspot";
        }
        if (Str(NVS_WIFI_SSID_KEY).empty() || !fake_nvs_has(NS.c_str(), NVS_WIFI_PASS_KEY)) {
            return "setup";
        }
        return "sta " + Str(NVS_WIFI_SSID_KEY) + "/" + Str(NVS_WIFI_PASS_KEY);
    }

    // Writes op() makes with power on throughout
    template <typename Op>
    int WritesOf(bool hotspot, Op op)
    {
        Seed(hotspot);
        int before = fake_nvs_writes();
        op();
        return fake_nvs_writes() - before;
    }
};

// A power loss mid-change leaves the old pair, the new one or none (setup),
// never one network with the other's password
TEST_F(WifiStoreTest, CredentialsChangeAsAPair)
{
    auto change = [] { config_manager_set_wifi_credentials("N", "npass"); };
    int writes = WritesOf(false, change);
    ASSERT_GT(writes, 0);
    for (int cut = 0; cut <= writes; cut++) {
        SCOPED_TRACE(cut);
        Seed(false);
        fake_nvs_lose_power_after(cut);
        change();
        std::string boot = Boot();
        EXPECT_TRUE(boot == "sta H/hpass" || boot == "sta N/npass" || boot == "setup") << boot;
    }
    EXPECT_EQ(Boot(), "sta N/npass");
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "N");
    EXPECT_STREQ(config_manager_get_wifi_password(), "npass");
}

TEST_F(WifiStoreTest, CredentialsMayBeSavedOverThemselves)
{
    Seed(false);
    ASSERT_EQ(config_manager_set_wifi_credentials(config_manager_get_wifi_ssid(),
                                                  config_manager_get_wifi_password()),
              ESP_OK);
    EXPECT_EQ(Boot(), "sta H/hpass");
}

// The hold, cut short anywhere, leaves the frame as it was or opens setup
TEST_F(WifiStoreTest, HoldLeavesTheFrameAsItWasOrInSetup)
{
    for (bool hotspot : {false, true}) {
        int writes = WritesOf(hotspot, wifi_store_forget);
        for (int cut = 0; cut <= writes; cut++) {
            SCOPED_TRACE(std::string(hotspot ? "hotspot " : "sta ") + std::to_string(cut));
            Seed(hotspot);
            std::string before = Boot();
            fake_nvs_lose_power_after(cut);
            wifi_store_forget();
            std::string boot = Boot();
            EXPECT_TRUE(boot == before || boot == "setup") << boot;
            if (boot == "setup") {
                EXPECT_FALSE(wifi_store_sd_import_allowed());
                EXPECT_EQ(Str(NVS_SETUP_PASS_KEY), "");
            }
        }
        EXPECT_EQ(Boot(), "setup");
    }
}

// The owner asked for setup: wifi.txt waits until setup is done
TEST_F(WifiStoreTest, HoldSkipsWifiTxtUntilSetupIsDone)
{
    Seed(false);
    EXPECT_TRUE(wifi_store_sd_import_allowed());
    wifi_store_forget();
    EXPECT_FALSE(wifi_store_sd_import_allowed());

    wifi_store_setup_done();
    EXPECT_TRUE(wifi_store_sd_import_allowed());
    EXPECT_EQ(U8(NVS_SETUP_COMPLETE_KEY), 1);
    EXPECT_FALSE(fake_nvs_has(NS.c_str(), NVS_SETUP_PASS_KEY));
    EXPECT_STREQ(config_manager_get_setup_password(), "");
}

struct Reply {
    bool ok = true;
    int calls = 0;
    uint8_t mode_then = 0xff;
    std::string hotspot_pass_then;
};

bool reply(void *ctx)
{
    Reply *r = static_cast<Reply *>(ctx);
    r->calls++;
    uint8_t mode = WIFI_OP_MODE_STA;
    fake_nvs_get_u8_value(NS, NVS_WIFI_OP_MODE_KEY, &mode);
    r->mode_then = mode;
    fake_nvs_get_str_value(NS, NVS_HOTSPOT_PASS_KEY, &r->hotspot_pass_then);
    return r->ok;
}

// The reply carries the hotspot's password, so it goes out before the mode
// is saved: a frame that lost power in between is still on its network
TEST_F(WifiStoreTest, HotspotSwitchRepliesBeforeSavingTheMode)
{
    Seed(false);
    Reply r;
    EXPECT_TRUE(wifi_store_switch_mode(WIFI_OP_MODE_HOTSPOT, "mnpqrstuvwxy", reply, &r));
    EXPECT_EQ(r.calls, 1);
    EXPECT_EQ(r.mode_then, WIFI_OP_MODE_STA);
    EXPECT_EQ(r.hotspot_pass_then, "mnpqrstuvwxy");
    EXPECT_EQ(Boot(), "hotspot");
    EXPECT_EQ(Str(NVS_HOTSPOT_PASS_KEY), "mnpqrstuvwxy");
    EXPECT_EQ(U8(NVS_HOTSPOT_QR_KEY), 1);
}

TEST_F(WifiStoreTest, UnsentReplySwitchesNothing)
{
    Seed(false);
    Reply r;
    r.ok = false;
    EXPECT_FALSE(wifi_store_switch_mode(WIFI_OP_MODE_HOTSPOT, "mnpqrstuvwxy", reply, &r));
    EXPECT_EQ(Boot(), "sta H/hpass");
    EXPECT_EQ(config_manager_get_wifi_op_mode(), WIFI_OP_MODE_STA);
}

TEST_F(WifiStoreTest, StaSwitchShowsWhereToFindTheFrame)
{
    Seed(true);
    Reply r;
    EXPECT_TRUE(wifi_store_switch_mode(WIFI_OP_MODE_STA, "", reply, &r));
    EXPECT_EQ(r.mode_then, WIFI_OP_MODE_HOTSPOT);
    EXPECT_EQ(Boot(), "sta H/hpass");
    EXPECT_EQ(U8(NVS_SETUP_COMPLETE_KEY), 1);
    EXPECT_EQ(Str(NVS_HOTSPOT_PASS_KEY), "23456789abcd");
}

}  // namespace
