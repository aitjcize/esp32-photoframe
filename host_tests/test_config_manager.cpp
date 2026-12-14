// config_manager.c against an in-memory NVS: what a boot loads, the defaults
// and migrations it applies, and what each setter persists.
//
// config_manager keeps its settings in file-scope variables that only
// config_manager_init() and the setters write, so each test seeds NVS and
// runs init, and only checks values that init or the test itself sets.

#include <gtest/gtest.h>

#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include "fake_nvs.h"
#include "nvs.h"

extern "C" {
#include "config.h"
#include "config_manager.h"

extern bool test_storage_persistent;
extern int test_semaphore_create_fails;
}

namespace
{

const std::string NS = NVS_NAMESPACE;

class ConfigManagerTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        fake_nvs_reset();
        test_storage_persistent = true;
        test_semaphore_create_fails = 0;
    }

    // The namespace exists once anything was saved; seed one unrelated key
    void SeedNamespace()
    {
        fake_nvs_put_str(NS, "setup_complete_x", "1");
    }

    void Init()
    {
        ASSERT_EQ(config_manager_init(), ESP_OK);
    }

    std::string StoredStr(const char *key)
    {
        std::string v;
        return fake_nvs_get_str_value(NS, key, &v) ? v : "<missing>";
    }

    std::vector<std::string> CronRules()
    {
        std::vector<std::string> out;
        for (int i = 0; i < config_manager_get_cron_rule_count(); i++) {
            out.push_back(config_manager_get_cron_rule(i));
        }
        return out;
    }
};

// --- boot: defaults ---------------------------------------------------------

TEST_F(ConfigManagerTest, EmptyNamespaceLoadsDefaults)
{
    SeedNamespace();
    Init();
    EXPECT_STREQ(config_manager_get_device_name(), DEFAULT_DEVICE_NAME);
    EXPECT_STREQ(config_manager_get_timezone(), DEFAULT_TIMEZONE);
    EXPECT_STREQ(config_manager_get_ntp_server(), DEFAULT_NTP_SERVER);
    // No WiFi network or image URL is made up
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "");
    EXPECT_STREQ(config_manager_get_wifi_password(), "");
    EXPECT_STREQ(config_manager_get_image_url(), "");
    EXPECT_STREQ(config_manager_get_ha_url(), "");
    EXPECT_STREQ(config_manager_get_http_password(), "");
    EXPECT_EQ(CronRules(), std::vector<std::string>{DEFAULT_ROTATE_CRON});
    // The seeded default is not written until the user saves a schedule
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_CRON_KEY));
    EXPECT_STREQ(getenv("TZ"), DEFAULT_TIMEZONE);
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

TEST_F(ConfigManagerTest, RotationModeDefaultsToStorageWithPersistentStorage)
{
    SeedNamespace();
    test_storage_persistent = true;
    Init();
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_STORAGE);
}

// Without persistent storage and no saved mode, the frame rotates from the
// image URL: storage mode has nothing to rotate there and can't be selected.
TEST_F(ConfigManagerTest, NoStorageWithoutSavedModeDefaultsToUrl)
{
    SeedNamespace();
    test_storage_persistent = true;
    Init();
    config_manager_set_rotation_mode(ROTATION_MODE_STORAGE);
    fake_nvs_reset();
    SeedNamespace();

    test_storage_persistent = false;
    Init();
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
}

// The same on a fresh frame, whose settings namespace doesn't exist yet
TEST_F(ConfigManagerTest, FreshFrameRotationModeFollowsTheStorage)
{
    test_storage_persistent = false;
    Init();
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);

    test_storage_persistent = true;
    Init();
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_STORAGE);
}

// The standalone hotspot (#90): STA unless saved, kept across a boot, and the
// rotation it runs is always local storage, the saved one kept for STA
TEST_F(ConfigManagerTest, WifiModeDefaultsToStaAndPersists)
{
    SeedNamespace();
    Init();
    EXPECT_EQ(config_manager_get_wifi_op_mode(), WIFI_OP_MODE_STA);

    config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
    Init();
    EXPECT_EQ(config_manager_get_wifi_op_mode(), WIFI_OP_MODE_HOTSPOT);

    // A later load without the key (a factory reset) is back to STA
    fake_nvs_reset();
    SeedNamespace();
    Init();
    EXPECT_EQ(config_manager_get_wifi_op_mode(), WIFI_OP_MODE_STA);
}

TEST_F(ConfigManagerTest, UnknownStoredWifiModeIsSta)
{
    SeedNamespace();
    fake_nvs_put_u8(NS, NVS_WIFI_OP_MODE_KEY, 7);
    Init();
    EXPECT_EQ(config_manager_get_wifi_op_mode(), WIFI_OP_MODE_STA);
}

TEST_F(ConfigManagerTest, HotspotRotatesFromStorageAndKeepsTheSavedMode)
{
    SeedNamespace();
    fake_nvs_put_u8(NS, NVS_ROTATION_MODE_KEY, ROTATION_MODE_URL);
    fake_nvs_put_u8(NS, NVS_WIFI_OP_MODE_KEY, WIFI_OP_MODE_HOTSPOT);
    Init();
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_STORAGE);

    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
}

TEST_F(ConfigManagerTest, HotspotPasswordIsKeptAcrossBoots)
{
    SeedNamespace();
    Init();
    EXPECT_STREQ(config_manager_get_hotspot_password(), "");

    config_manager_set_hotspot_password("abcdefghjkmn");
    EXPECT_EQ(StoredStr(NVS_HOTSPOT_PASS_KEY), "abcdefghjkmn");
    Init();
    EXPECT_STREQ(config_manager_get_hotspot_password(), "abcdefghjkmn");

    // Dropped, for the next hotspot start to draw a new one
    config_manager_set_hotspot_password("");
    EXPECT_STREQ(config_manager_get_hotspot_password(), "");
    EXPECT_EQ(StoredStr(NVS_HOTSPOT_PASS_KEY), "<missing>");
}

TEST_F(ConfigManagerTest, SetupPasswordIsKeptUntilCleared)
{
    SeedNamespace();
    Init();
    EXPECT_STREQ(config_manager_get_setup_password(), "");

    config_manager_set_setup_password("abcdefghjkmn");
    EXPECT_EQ(StoredStr(NVS_SETUP_PASS_KEY), "abcdefghjkmn");
    Init();
    EXPECT_STREQ(config_manager_get_setup_password(), "abcdefghjkmn");
    // Separate from the standalone hotspot's
    EXPECT_STREQ(config_manager_get_hotspot_password(), "");

    config_manager_set_setup_password("");
    EXPECT_EQ(StoredStr(NVS_SETUP_PASS_KEY), "<missing>");
    Init();
    EXPECT_STREQ(config_manager_get_setup_password(), "");

    config_manager_set_setup_password("short");
    EXPECT_STREQ(config_manager_get_setup_password(), "");
}

TEST_F(ConfigManagerTest, HotspotQrPendingIsKeptUntilShown)
{
    SeedNamespace();
    Init();
    EXPECT_FALSE(config_manager_get_hotspot_qr_pending());
    config_manager_set_hotspot_qr_pending(true);
    Init();
    EXPECT_TRUE(config_manager_get_hotspot_qr_pending());
    config_manager_set_hotspot_qr_pending(false);
    uint8_t stored = 0;
    EXPECT_FALSE(fake_nvs_get_u8_value(NS, NVS_HOTSPOT_QR_KEY, &stored));
    Init();
    EXPECT_FALSE(config_manager_get_hotspot_qr_pending());
}

// A password of any other length is neither saved nor loaded: the hotspot
// draws a new one rather than running on a short password
TEST_F(ConfigManagerTest, HotspotPasswordOfTheWrongLengthIsDropped)
{
    SeedNamespace();
    Init();
    config_manager_set_hotspot_password("short");
    EXPECT_STREQ(config_manager_get_hotspot_password(), "");
    EXPECT_EQ(StoredStr(NVS_HOTSPOT_PASS_KEY), "<missing>");

    fake_nvs_put_str(NS, NVS_HOTSPOT_PASS_KEY, "abcdefgh");
    Init();
    EXPECT_STREQ(config_manager_get_hotspot_password(), "");
}

// Nothing saved yet: the namespace doesn't exist and the read-only open
// fails, so no stored value is read. The getters with a fallback still
// answer it; the default schedule is seeded either way.
TEST_F(ConfigManagerTest, MissingNamespaceStillSeedsScheduleAndFallbacks)
{
    Init();
    EXPECT_STREQ(config_manager_get_ntp_server(), DEFAULT_NTP_SERVER);
    EXPECT_EQ(CronRules(), std::vector<std::string>{DEFAULT_ROTATE_CRON});
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "");
    EXPECT_STREQ(config_manager_get_image_url(), "");
}

TEST_F(ConfigManagerTest, InitFailsWithoutAMutex)
{
    test_semaphore_create_fails = 1;
    EXPECT_EQ(config_manager_init(), ESP_ERR_NO_MEM);
    test_semaphore_create_fails = 0;
}

// --- boot: stored values ----------------------------------------------------

TEST_F(ConfigManagerTest, LoadsEveryStoredSetting)
{
    fake_nvs_put_str(NS, NVS_DEVICE_NAME_KEY, "Kitchen");
    fake_nvs_put_str(NS, NVS_TIMEZONE_KEY, "CET-1CEST,M3.5.0,M10.5.0/3");
    fake_nvs_put_str(NS, NVS_HTTP_PASSWORD_KEY, "s3cret");
    fake_nvs_put_str(NS, NVS_NTP_SERVER_KEY, "time.lan");
    fake_nvs_put_u8(NS, NVS_IP_MODE_KEY, IP_MODE_STATIC);
    fake_nvs_put_str(NS, NVS_STATIC_IP_KEY, "192.168.1.50");
    fake_nvs_put_str(NS, NVS_STATIC_NETMASK_KEY, "255.255.255.0");
    fake_nvs_put_str(NS, NVS_STATIC_GATEWAY_KEY, "192.168.1.1");
    fake_nvs_put_str(NS, NVS_DNS_SERVER_KEY, "1.1.1.1");
    fake_nvs_put_u8(NS, NVS_DISPLAY_ORIENTATION_KEY, DISPLAY_ORIENTATION_PORTRAIT);
    fake_nvs_put_i32(NS, NVS_DISPLAY_ROTATION_DEG_KEY, 0);
    fake_nvs_put_u8(NS, NVS_AUTO_UPDATE_KEY, 1);
    fake_nvs_put_str(NS, NVS_WIFI_SSID_KEY, "HomeNet");
    fake_nvs_put_str(NS, NVS_WIFI_PASS_KEY, "wifipass");
    fake_nvs_put_u8(NS, NVS_AUTO_ROTATE_KEY, 1);
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 8 *\n30 18 1-5");
    fake_nvs_put_u8(NS, NVS_ROTATION_MODE_KEY, ROTATION_MODE_URL);
    fake_nvs_put_u8(NS, NVS_SD_ROTATION_MODE_KEY, SD_ROTATION_SEQUENTIAL);
    fake_nvs_put_i32(NS, NVS_LAST_INDEX_KEY, 42);
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "https://srv/image");
    fake_nvs_put_blob(NS, NVS_CA_CERT_KEY, {0x30, 0x82, 0x01});
    fake_nvs_put_str(NS, NVS_ACCESS_TOKEN_KEY, "tok");
    fake_nvs_put_str(NS, NVS_HTTP_HEADER_KEY_KEY, "X-Key");
    fake_nvs_put_str(NS, NVS_HTTP_HEADER_VALUE_KEY, "val");
    fake_nvs_put_u8(NS, NVS_SAVE_DOWNLOADED_KEY, 1);
    fake_nvs_put_str(NS, NVS_IMAGE_ETAG_KEY, "\"etag1\"");
    fake_nvs_put_str(NS, NVS_HA_URL_KEY, "http://ha:8123");
    fake_nvs_put_str(NS, NVS_OPENAI_API_KEY_KEY, "sk-openai");
    fake_nvs_put_str(NS, NVS_GOOGLE_API_KEY_KEY, "g-key");
    fake_nvs_put_u8(NS, NVS_DEEP_SLEEP_KEY, 0);
    fake_nvs_put_u8(NS, NVS_LOW_BATT_IND_KEY, 0);
    fake_nvs_put_u8(NS, NVS_LOW_BATT_THR_KEY, 25);
    fake_nvs_put_u8(NS, NVS_DEBUG_LOG_KEY, 1);
    fake_nvs_put_i64(NS, "cfg_updated", 1700000000);
    Init();

    EXPECT_STREQ(config_manager_get_device_name(), "Kitchen");
    EXPECT_STREQ(config_manager_get_timezone(), "CET-1CEST,M3.5.0,M10.5.0/3");
    EXPECT_STREQ(getenv("TZ"), "CET-1CEST,M3.5.0,M10.5.0/3");
    EXPECT_STREQ(config_manager_get_http_password(), "s3cret");
    EXPECT_STREQ(config_manager_get_ntp_server(), "time.lan");
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_STATIC);
    EXPECT_STREQ(config_manager_get_static_ip(), "192.168.1.50");
    EXPECT_STREQ(config_manager_get_static_netmask(), "255.255.255.0");
    EXPECT_STREQ(config_manager_get_static_gateway(), "192.168.1.1");
    EXPECT_STREQ(config_manager_get_dns_server(), "1.1.1.1");
    EXPECT_EQ(config_manager_get_display_orientation(), DISPLAY_ORIENTATION_PORTRAIT);
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 0);
    EXPECT_TRUE(config_manager_get_auto_update());
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "HomeNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "wifipass");
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "30 18 1-5"}));
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_SEQUENTIAL);
    EXPECT_EQ(config_manager_get_last_index(), 42);
    EXPECT_STREQ(config_manager_get_image_url(), "https://srv/image");
    EXPECT_TRUE(config_manager_has_ca_cert());
    EXPECT_STREQ(config_manager_get_access_token(), "tok");
    EXPECT_STREQ(config_manager_get_http_header_key(), "X-Key");
    EXPECT_STREQ(config_manager_get_http_header_value(), "val");
    EXPECT_TRUE(config_manager_get_save_downloaded_images());
    EXPECT_STREQ(config_manager_get_image_etag(), "\"etag1\"");
    EXPECT_STREQ(config_manager_get_ha_url(), "http://ha:8123");
    EXPECT_STREQ(config_manager_get_openai_api_key(), "sk-openai");
    EXPECT_STREQ(config_manager_get_google_api_key(), "g-key");
    EXPECT_FALSE(config_manager_get_deep_sleep_enabled());
    EXPECT_FALSE(config_manager_get_low_battery_indicator());
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 25);
    EXPECT_TRUE(config_manager_get_debug_log_enabled());
    EXPECT_EQ(config_manager_get_config_last_updated(), 1700000000);
}

// Only 0 and 180 are drawable; a legacy 90/270 keeps the board's own value
TEST_F(ConfigManagerTest, UnsupportedStoredRotationKeepsBoardDefault)
{
    fake_nvs_put_i32(NS, NVS_DISPLAY_ROTATION_DEG_KEY, 0);
    Init();
    ASSERT_EQ(config_manager_get_display_rotation_deg(), 0);

    config_manager_set_display_rotation_deg(BOARD_HAL_DISPLAY_ROTATION_DEG);
    for (int deg : {90, 270, -180, 360}) {
        fake_nvs_put_i32(NS, NVS_DISPLAY_ROTATION_DEG_KEY, deg);
        Init();
        EXPECT_EQ(config_manager_get_display_rotation_deg(), BOARD_HAL_DISPLAY_ROTATION_DEG) << deg;
    }
}

TEST_F(ConfigManagerTest, OutOfRangeStoredBatteryThresholdIsIgnored)
{
    fake_nvs_put_u8(NS, NVS_LOW_BATT_THR_KEY, 20);
    Init();
    ASSERT_EQ(config_manager_get_low_battery_threshold(), 20);
    for (int bad : {0, LOW_BATTERY_THRESHOLD_MIN - 1, LOW_BATTERY_THRESHOLD_MAX + 1, 255}) {
        fake_nvs_put_u8(NS, NVS_LOW_BATT_THR_KEY, static_cast<uint8_t>(bad));
        Init();
        EXPECT_EQ(config_manager_get_low_battery_threshold(), 20) << bad;
    }
}

// A password that can't be read leaves the API open rather than locking the
// owner out of the routes that could repair it
TEST_F(ConfigManagerTest, UnreadablePasswordTurnsAuthOff)
{
    fake_nvs_put_str(NS, NVS_HTTP_PASSWORD_KEY, "s3cret");
    fake_nvs_fail_get_str(NVS_HTTP_PASSWORD_KEY, ESP_ERR_NVS_INVALID_LENGTH);
    Init();
    EXPECT_STREQ(config_manager_get_http_password(), "");
    fake_nvs_fail_get_str(nullptr, ESP_OK);
}

TEST_F(ConfigManagerTest, StoredCronSkipsEmptyAndOverlongRulesAndCaps)
{
    std::string joined = "0 1 *\n\n" + std::string(CRON_RULE_MAX_LEN, '5') + "\n0 2 *";
    for (int i = 3; i <= 10; i++) {
        joined += "\n0 " + std::to_string(i) + " *";
    }
    // The stored string is read into a buffer of MAX_CRON_RULES rules
    ASSERT_LT(joined.size(), static_cast<size_t>(MAX_CRON_RULES * CRON_RULE_MAX_LEN));
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, joined);
    Init();
    std::vector<std::string> expected;
    for (int i = 1; i <= MAX_CRON_RULES; i++) {
        expected.push_back("0 " + std::to_string(i) + " *");
    }
    EXPECT_EQ(CronRules(), expected);
}

// A frame updated from the interval-based firmware gets the equivalent cron
// rule, saved so the migration happens once
TEST_F(ConfigManagerTest, LegacyIntervalMigratesToCron)
{
    struct Case {
        int seconds;
        const char *rule;
    } cases[] = {
        {3600, "0 * *"},   {7200, "0 */2 *"},  {43200, "0 */12 *"}, {86400, "0 0 *"},
        {172800, "0 0 *"}, {1800, "*/30 * *"}, {900, "*/15 * *"},   {60, "*/1 * *"},
        {5400, "0 * *"},   {45, "0 * *"},      {0, "0 * *"},        {3601, "0 * *"},
    };
    for (const Case &c : cases) {
        SCOPED_TRACE(c.seconds);
        fake_nvs_reset();
        fake_nvs_put_i32(NS, NVS_ROTATE_INTERVAL_KEY, c.seconds);
        Init();
        EXPECT_EQ(CronRules(), std::vector<std::string>{c.rule});
        EXPECT_EQ(StoredStr(NVS_ROTATE_CRON_KEY), c.rule);
    }
}

TEST_F(ConfigManagerTest, StoredCronWinsOverLegacyInterval)
{
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "5 5 *");
    fake_nvs_put_i32(NS, NVS_ROTATE_INTERVAL_KEY, 3600);
    Init();
    EXPECT_EQ(CronRules(), std::vector<std::string>{"5 5 *"});
}

// The quiet-hours feature's keys are dropped at boot
TEST_F(ConfigManagerTest, LegacySleepScheduleKeysAreErased)
{
    fake_nvs_put_u8(NS, NVS_SLEEP_SCHEDULE_ENABLED_KEY, 1);
    fake_nvs_put_i32(NS, NVS_SLEEP_SCHEDULE_START_KEY, 1320);
    fake_nvs_put_i32(NS, NVS_SLEEP_SCHEDULE_END_KEY, 420);
    Init();
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_SLEEP_SCHEDULE_ENABLED_KEY));
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_SLEEP_SCHEDULE_START_KEY));
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_SLEEP_SCHEDULE_END_KEY));
}

// --- setters persist ----------------------------------------------------------

TEST_F(ConfigManagerTest, StringSettersPersistAndSurviveReboot)
{
    SeedNamespace();
    Init();
    config_manager_set_device_name("Hall");
    config_manager_set_ntp_server("ntp.example");
    config_manager_set_static_ip("10.0.0.2");
    config_manager_set_static_netmask("255.0.0.0");
    config_manager_set_static_gateway("10.0.0.1");
    config_manager_set_dns_server("10.0.0.53");
    ASSERT_EQ(config_manager_set_wifi_credentials("Net2", "pw2"), ESP_OK);
    config_manager_set_access_token("token2");
    config_manager_set_http_header_key("Authorization");
    config_manager_set_http_header_value("Bearer x");
    config_manager_set_openai_api_key("sk2");
    config_manager_set_google_api_key("g2");
    EXPECT_EQ(StoredStr(NVS_DEVICE_NAME_KEY), "Hall");
    EXPECT_EQ(StoredStr(NVS_STATIC_IP_KEY), "10.0.0.2");

    Init();
    EXPECT_STREQ(config_manager_get_device_name(), "Hall");
    EXPECT_STREQ(config_manager_get_ntp_server(), "ntp.example");
    EXPECT_STREQ(config_manager_get_static_ip(), "10.0.0.2");
    EXPECT_STREQ(config_manager_get_static_netmask(), "255.0.0.0");
    EXPECT_STREQ(config_manager_get_static_gateway(), "10.0.0.1");
    EXPECT_STREQ(config_manager_get_dns_server(), "10.0.0.53");
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "Net2");
    EXPECT_STREQ(config_manager_get_wifi_password(), "pw2");
    EXPECT_STREQ(config_manager_get_access_token(), "token2");
    EXPECT_STREQ(config_manager_get_http_header_key(), "Authorization");
    EXPECT_STREQ(config_manager_get_http_header_value(), "Bearer x");
    EXPECT_STREQ(config_manager_get_openai_api_key(), "sk2");
    EXPECT_STREQ(config_manager_get_google_api_key(), "g2");
}

TEST_F(ConfigManagerTest, NullStringsAreIgnoredExceptForAddresses)
{
    SeedNamespace();
    Init();
    config_manager_set_device_name("Keep");
    ASSERT_EQ(config_manager_set_wifi_credentials("KeepNet", "keeppass"), ESP_OK);
    config_manager_set_ntp_server("keep.ntp");
    config_manager_set_access_token("keeptok");
    config_manager_set_http_header_key("X-Keep");
    config_manager_set_http_header_value("keepval");
    config_manager_set_openai_api_key("sk-keep");
    config_manager_set_google_api_key("g-keep");
    config_manager_set_ha_url("http://keep:8123");
    config_manager_set_device_name(nullptr);
    EXPECT_EQ(config_manager_set_wifi_credentials(nullptr, "x"), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(config_manager_set_wifi_credentials("x", nullptr), ESP_ERR_INVALID_ARG);
    config_manager_set_ntp_server(nullptr);
    config_manager_set_access_token(nullptr);
    config_manager_set_http_header_key(nullptr);
    config_manager_set_http_header_value(nullptr);
    config_manager_set_openai_api_key(nullptr);
    config_manager_set_google_api_key(nullptr);
    config_manager_set_ha_url(nullptr);
    EXPECT_STREQ(config_manager_get_device_name(), "Keep");
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "KeepNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "keeppass");
    EXPECT_STREQ(config_manager_get_ntp_server(), "keep.ntp");
    EXPECT_STREQ(config_manager_get_access_token(), "keeptok");
    EXPECT_STREQ(config_manager_get_http_header_key(), "X-Keep");
    EXPECT_STREQ(config_manager_get_http_header_value(), "keepval");
    EXPECT_STREQ(config_manager_get_openai_api_key(), "sk-keep");
    EXPECT_STREQ(config_manager_get_google_api_key(), "g-keep");
    EXPECT_STREQ(config_manager_get_ha_url(), "http://keep:8123");
    EXPECT_EQ(StoredStr(NVS_DEVICE_NAME_KEY), "Keep");
    EXPECT_EQ(config_manager_set_timezone(nullptr), ESP_ERR_INVALID_ARG);

    // An address set to NULL clears it
    config_manager_set_static_ip("1.2.3.4");
    config_manager_set_static_ip(nullptr);
    EXPECT_STREQ(config_manager_get_static_ip(), "");
    EXPECT_EQ(StoredStr(NVS_STATIC_IP_KEY), "");
}

TEST_F(ConfigManagerTest, StringSettersTruncateToTheirBuffers)
{
    SeedNamespace();
    Init();
    config_manager_set_device_name(std::string(100, 'd').c_str());
    EXPECT_EQ(std::string(config_manager_get_device_name()),
              std::string(DEVICE_NAME_MAX_LEN - 1, 'd'));
    ASSERT_EQ(config_manager_set_wifi_credentials(std::string(40, 's').c_str(), "p"), ESP_OK);
    EXPECT_EQ(strlen(config_manager_get_wifi_ssid()), static_cast<size_t>(WIFI_SSID_MAX_LEN - 1));
    config_manager_set_static_ip("255.255.255.255.255");
    EXPECT_STREQ(config_manager_get_static_ip(), "255.255.255.255");
}

// A truncated time zone rule would silently be another zone
TEST_F(ConfigManagerTest, OverlongTimezoneIsRefusedNotTruncated)
{
    SeedNamespace();
    Init();
    ASSERT_EQ(config_manager_set_timezone("EST5EDT"), ESP_OK);
    EXPECT_EQ(config_manager_set_timezone(std::string(TIMEZONE_MAX_LEN, 'Z').c_str()),
              ESP_ERR_INVALID_SIZE);
    EXPECT_STREQ(config_manager_get_timezone(), "EST5EDT");
    EXPECT_EQ(StoredStr(NVS_TIMEZONE_KEY), "EST5EDT");
    ASSERT_EQ(config_manager_set_timezone(std::string(TIMEZONE_MAX_LEN - 1, 'Y').c_str()), ESP_OK);
}

TEST_F(ConfigManagerTest, EmptyTimezoneAndNtpServerReadAsDefaults)
{
    SeedNamespace();
    Init();
    ASSERT_EQ(config_manager_set_timezone(""), ESP_OK);
    EXPECT_STREQ(config_manager_get_timezone(), "UTC0");
    config_manager_set_ntp_server("");
    EXPECT_STREQ(config_manager_get_ntp_server(), DEFAULT_NTP_SERVER);
}

TEST_F(ConfigManagerTest, HttpPasswordIsSavedBeforeItTakesEffect)
{
    SeedNamespace();
    Init();
    ASSERT_EQ(config_manager_set_http_password("first"), ESP_OK);
    EXPECT_EQ(StoredStr(NVS_HTTP_PASSWORD_KEY), "first");

    // Too long: refused, the old one stays
    EXPECT_EQ(config_manager_set_http_password(std::string(HTTP_PASSWORD_MAX_LEN, 'p').c_str()),
              ESP_ERR_INVALID_SIZE);
    EXPECT_STREQ(config_manager_get_http_password(), "first");
    EXPECT_EQ(config_manager_set_http_password(nullptr), ESP_ERR_INVALID_ARG);

    // Not saved: not applied either
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(config_manager_set_http_password("second"), ESP_FAIL);
    EXPECT_STREQ(config_manager_get_http_password(), "first");
    fake_nvs_fail_commit(ESP_OK);

    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_EQ(config_manager_set_http_password("third"), ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_STREQ(config_manager_get_http_password(), "first");
    fake_nvs_fail_open(ESP_OK);

    ASSERT_EQ(config_manager_set_http_password(""), ESP_OK);
    EXPECT_STREQ(config_manager_get_http_password(), "");
}

TEST_F(ConfigManagerTest, BoolAndNumberSettersPersist)
{
    SeedNamespace();
    Init();
    config_manager_set_ip_mode(IP_MODE_STATIC);
    config_manager_set_display_orientation(DISPLAY_ORIENTATION_PORTRAIT);
    config_manager_set_display_rotation_deg(0);
    config_manager_set_auto_update(true);
    config_manager_set_auto_rotate(true);
    config_manager_set_sd_rotation_mode(SD_ROTATION_SEQUENTIAL);
    config_manager_set_last_index(7);
    config_manager_set_save_downloaded_images(true);
    config_manager_set_deep_sleep_enabled(false);
    config_manager_set_low_battery_indicator(false);
    config_manager_set_low_battery_threshold(30);
    config_manager_set_debug_log_enabled(true);
    config_manager_set_config_last_updated(1234);
    int32_t i32 = 0;
    ASSERT_TRUE(fake_nvs_get_i32_value(NS, NVS_LAST_INDEX_KEY, &i32));
    EXPECT_EQ(i32, 7);

    Init();
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_STATIC);
    EXPECT_EQ(config_manager_get_display_orientation(), DISPLAY_ORIENTATION_PORTRAIT);
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 0);
    EXPECT_TRUE(config_manager_get_auto_update());
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_SEQUENTIAL);
    EXPECT_EQ(config_manager_get_last_index(), 7);
    EXPECT_TRUE(config_manager_get_save_downloaded_images());
    EXPECT_FALSE(config_manager_get_deep_sleep_enabled());
    EXPECT_FALSE(config_manager_get_low_battery_indicator());
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 30);
    EXPECT_TRUE(config_manager_get_debug_log_enabled());
    EXPECT_EQ(config_manager_get_config_last_updated(), 1234);

    config_manager_set_auto_update(false);
    config_manager_set_auto_rotate(false);
    config_manager_set_save_downloaded_images(false);
    config_manager_set_deep_sleep_enabled(true);
    config_manager_set_low_battery_indicator(true);
    config_manager_set_debug_log_enabled(false);
    Init();
    EXPECT_FALSE(config_manager_get_auto_update());
    EXPECT_FALSE(config_manager_get_auto_rotate());
    EXPECT_FALSE(config_manager_get_save_downloaded_images());
    EXPECT_TRUE(config_manager_get_deep_sleep_enabled());
    EXPECT_TRUE(config_manager_get_low_battery_indicator());
    EXPECT_FALSE(config_manager_get_debug_log_enabled());
}

TEST_F(ConfigManagerTest, BatteryThresholdSetterIgnoresOutOfRange)
{
    SeedNamespace();
    Init();
    config_manager_set_low_battery_threshold(LOW_BATTERY_THRESHOLD_MIN);
    EXPECT_EQ(config_manager_get_low_battery_threshold(), LOW_BATTERY_THRESHOLD_MIN);
    config_manager_set_low_battery_threshold(LOW_BATTERY_THRESHOLD_MAX);
    EXPECT_EQ(config_manager_get_low_battery_threshold(), LOW_BATTERY_THRESHOLD_MAX);
    config_manager_set_low_battery_threshold(LOW_BATTERY_THRESHOLD_MIN - 1);
    config_manager_set_low_battery_threshold(LOW_BATTERY_THRESHOLD_MAX + 1);
    EXPECT_EQ(config_manager_get_low_battery_threshold(), LOW_BATTERY_THRESHOLD_MAX);
}

TEST_F(ConfigManagerTest, TouchConfigStampsTheCurrentTime)
{
    SeedNamespace();
    Init();
    time_t before = time(nullptr);
    config_manager_touch_config();
    int64_t stamped = config_manager_get_config_last_updated();
    EXPECT_GE(stamped, before);
    EXPECT_LE(stamped, time(nullptr));
    int64_t stored = 0;
    ASSERT_TRUE(fake_nvs_get_i64_value(NS, "cfg_updated", &stored));
    EXPECT_EQ(stored, stamped);
}

// Without persistent storage, storage rotation can't be selected
TEST_F(ConfigManagerTest, StorageRotationNeedsPersistentStorage)
{
    SeedNamespace();
    test_storage_persistent = true;
    Init();
    config_manager_set_rotation_mode(ROTATION_MODE_URL);
    test_storage_persistent = false;
    config_manager_set_rotation_mode(ROTATION_MODE_STORAGE);
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
    uint8_t stored = 0xff;
    ASSERT_TRUE(fake_nvs_get_u8_value(NS, NVS_ROTATION_MODE_KEY, &stored));
    EXPECT_EQ(stored, ROTATION_MODE_URL);

    test_storage_persistent = true;
    config_manager_set_rotation_mode(ROTATION_MODE_STORAGE);
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_STORAGE);
}

// --- cron rules ---------------------------------------------------------------

TEST_F(ConfigManagerTest, SetCronRulesFiltersAndPersistsJoined)
{
    SeedNamespace();
    Init();
    std::string overlong(CRON_RULE_MAX_LEN, '1');
    const char *rules[] = {"0 8 *", "", nullptr, overlong.c_str(), "*/15 9-17 1-5"};
    config_manager_set_cron_rules(rules, 5);
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "*/15 9-17 1-5"}));
    EXPECT_EQ(StoredStr(NVS_ROTATE_CRON_KEY), "0 8 *\n*/15 9-17 1-5");
    EXPECT_EQ(config_manager_get_cron_rule(-1), nullptr);
    EXPECT_EQ(config_manager_get_cron_rule(2), nullptr);

    Init();
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "*/15 9-17 1-5"}));
}

TEST_F(ConfigManagerTest, SetCronRulesCapsAtMaxRules)
{
    SeedNamespace();
    Init();
    std::vector<std::string> storage;
    for (int i = 0; i < MAX_CRON_RULES + 3; i++) {
        storage.push_back("0 " + std::to_string(i) + " *");
    }
    std::vector<const char *> rules;
    for (const auto &s : storage) {
        rules.push_back(s.c_str());
    }
    config_manager_set_cron_rules(rules.data(), static_cast<int>(rules.size()));
    EXPECT_EQ(config_manager_get_cron_rule_count(), MAX_CRON_RULES);
    EXPECT_STREQ(config_manager_get_cron_rule(MAX_CRON_RULES - 1),
                 storage[MAX_CRON_RULES - 1].c_str());
}

// No rules left: the stored schedule is erased, and the next boot seeds the
// default again
TEST_F(ConfigManagerTest, EmptyCronRulesEraseTheStoredSchedule)
{
    SeedNamespace();
    Init();
    const char *one[] = {"0 8 *"};
    config_manager_set_cron_rules(one, 1);
    ASSERT_TRUE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_CRON_KEY));
    config_manager_set_cron_rules(nullptr, -5);
    EXPECT_EQ(config_manager_get_cron_rule_count(), 0);
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_CRON_KEY));
    Init();
    EXPECT_EQ(CronRules(), std::vector<std::string>{DEFAULT_ROTATE_CRON});
}

TEST_F(ConfigManagerTest, SetCronRulesFromIntervalUsesTheLegacyMapping)
{
    SeedNamespace();
    Init();
    config_manager_set_cron_rules_from_interval(10800);
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 */3 *"});
    config_manager_set_cron_rules_from_interval(600);
    EXPECT_EQ(CronRules(), std::vector<std::string>{"*/10 * *"});
}

// Rules that don't parse are skipped when compiling, not fatal
TEST_F(ConfigManagerTest, CompiledCronRulesSkipUnparseableOnes)
{
    SeedNamespace();
    Init();
    const char *rules[] = {"0 8 *", "not a rule", "30 */2 *"};
    config_manager_set_cron_rules(rules, 3);
    ASSERT_EQ(config_manager_get_cron_rule_count(), 3);
    cron_rule_t compiled[MAX_CRON_RULES];
    EXPECT_EQ(config_manager_get_compiled_cron_rules(compiled, MAX_CRON_RULES), 2);
    EXPECT_EQ(config_manager_get_compiled_cron_rules(compiled, 1), 1);
}

// --- image URL, ETag and CA certificate --------------------------------------

TEST_F(ConfigManagerTest, ChangingImageUrlForgetsTheEtag)
{
    SeedNamespace();
    Init();
    config_manager_set_image_url("https://a/img");
    config_manager_set_image_etag("\"v1\"");
    ASSERT_EQ(StoredStr(NVS_IMAGE_ETAG_KEY), "\"v1\"");

    // Same URL again: the ETag stays
    config_manager_set_image_url("https://a/img");
    EXPECT_STREQ(config_manager_get_image_etag(), "\"v1\"");

    config_manager_set_image_url("https://b/img");
    EXPECT_STREQ(config_manager_get_image_etag(), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
}

TEST_F(ConfigManagerTest, EmptyImageUrlIsErasedAndStaysEmptyAfterBoot)
{
    SeedNamespace();
    Init();
    config_manager_set_image_url("https://a/img");
    config_manager_set_image_url(nullptr);
    EXPECT_STREQ(config_manager_get_image_url(), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_URL_KEY));
    Init();
    EXPECT_STREQ(config_manager_get_image_url(), "");
}

TEST_F(ConfigManagerTest, EtagSetterSkipsUnchangedValues)
{
    SeedNamespace();
    Init();
    config_manager_set_image_etag("\"a\"");
    // Remove it behind the setter's back: an unchanged value isn't rewritten
    fake_nvs_reset();
    SeedNamespace();
    config_manager_set_image_etag("\"a\"");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    config_manager_set_image_etag(nullptr);
    EXPECT_STREQ(config_manager_get_image_etag(), "");
}

TEST_F(ConfigManagerTest, CaCertCopyAndGenerationGuardedClear)
{
    SeedNamespace();
    Init();
    const uint8_t der[] = {1, 2, 3, 4};
    config_manager_set_ca_cert_der(der, sizeof(der));
    EXPECT_TRUE(config_manager_has_ca_cert());
    std::vector<uint8_t> stored;
    ASSERT_TRUE(fake_nvs_get_blob_value(NS, NVS_CA_CERT_KEY, &stored));
    EXPECT_EQ(stored, std::vector<uint8_t>(der, der + 4));

    size_t len = 0;
    uint32_t gen = 0;
    uint8_t *copy = config_manager_copy_ca_cert_der(&len, &gen);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(std::vector<uint8_t>(copy, copy + len), std::vector<uint8_t>(der, der + 4));
    free(copy);

    // Replaced since the copy was taken: a clear against the old generation
    // must not drop the new certificate
    const uint8_t der2[] = {9, 9};
    config_manager_set_ca_cert_der(der2, sizeof(der2));
    EXPECT_FALSE(config_manager_clear_ca_cert_der_if_unchanged(gen));
    EXPECT_TRUE(config_manager_has_ca_cert());

    uint32_t gen2 = 0;
    free(config_manager_copy_ca_cert_der(&len, &gen2));
    EXPECT_NE(gen2, gen);
    EXPECT_TRUE(config_manager_clear_ca_cert_der_if_unchanged(gen2));
    EXPECT_FALSE(config_manager_has_ca_cert());
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_CA_CERT_KEY));
    EXPECT_EQ(config_manager_copy_ca_cert_der(&len, &gen2), nullptr);
    EXPECT_EQ(len, 0u);
}

// Trailing slashes would make "<url>/api/..." a different path to HA
TEST_F(ConfigManagerTest, HaUrlLosesTrailingSlashes)
{
    SeedNamespace();
    Init();
    config_manager_set_ha_url("http://ha:8123///");
    EXPECT_STREQ(config_manager_get_ha_url(), "http://ha:8123");
    EXPECT_EQ(StoredStr(NVS_HA_URL_KEY), "http://ha:8123");
    config_manager_set_ha_url("/");
    EXPECT_STREQ(config_manager_get_ha_url(), "");
}

// Setters still update the live value when NVS can't be opened
TEST_F(ConfigManagerTest, SettersKeepWorkingWhenNvsIsUnavailable)
{
    SeedNamespace();
    Init();
    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    config_manager_set_device_name("Offline");
    config_manager_set_auto_rotate(true);
    const char *rules[] = {"0 3 *"};
    config_manager_set_cron_rules(rules, 1);
    EXPECT_STREQ(config_manager_get_device_name(), "Offline");
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 3 *"});
    fake_nvs_fail_open(ESP_OK);
    EXPECT_EQ(StoredStr(NVS_DEVICE_NAME_KEY), "<missing>");
}

}  // namespace
