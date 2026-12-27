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
#include "cJSON.h"
#include "config.h"
#include "config_manager.h"
#include "download_name.h"
#include "pin_store.h"

extern bool test_storage_persistent;
extern int test_semaphore_create_fails;
}

namespace
{

std::string StatusUrl()
{
    char url[STATUS_URL_MAX_LEN];
    bool set = config_manager_copy_status_url(url);
    EXPECT_EQ(set, url[0] != '\0');
    return url;
}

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

    // rotate_schedules as the API takes it, against the current ones
    void SetSchedules(const char *json, esp_err_t want = ESP_OK)
    {
        std::vector<schedule_t> cur(MAX_CRON_RULES);
        int cur_n = config_manager_copy_schedules(cur.data());
        std::vector<schedule_t> out(MAX_CRON_RULES);
        cJSON *arr = cJSON_Parse(json);
        char err[128];
        int n = schedules_from_json(arr, cur.data(), cur_n, out.data(), MAX_CRON_RULES, err,
                                    sizeof(err));
        cJSON_Delete(arr);
        ASSERT_GT(n, 0) << err;
        ASSERT_EQ(config_manager_set_schedules(out.data(), n), want);
    }

    // A copy of schedule i
    schedule_t S(int i)
    {
        schedule_t s = {};
        EXPECT_TRUE(config_manager_copy_schedule(i, &s));
        return s;
    }

    int Count()
    {
        return config_manager_get_schedule_count();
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

TEST_F(ConfigManagerTest, BoardWithoutBluetoothWakeIgnoresStoredPins)
{
    fake_nvs_put_u8(NS, NVS_BT_WAKE_KEY, 0x8e);
    Init();
    size_t count;
    EXPECT_EQ(config_manager_bt_wake_pins(&count), nullptr);
    EXPECT_EQ(count, 0u);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, -1);
    const int pin = 14;
    EXPECT_EQ(config_manager_update_bt_wake(nullptr, &pin, nullptr, nullptr),
              ESP_ERR_NOT_SUPPORTED);
}

TEST_F(ConfigManagerTest, EmptyNamespaceLoadsDefaults)
{
    SeedNamespace();
    Init();
    EXPECT_STREQ(config_manager_get_device_name(), DEFAULT_DEVICE_NAME);
    EXPECT_EQ(config_manager_get_display_orientation(), DISPLAY_ORIENTATION_LANDSCAPE);
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_DISPLAY_ORIENTATION_KEY));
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
    // Older firmware's ETag goes: it may validate another picture than the
    // panel's (TLA+)
    EXPECT_STREQ(config_manager_get_image_etag("https://srv/image"), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    EXPECT_STREQ(config_manager_get_ha_url(), "http://ha:8123");
    EXPECT_STREQ(config_manager_get_openai_api_key(), "sk-openai");
    EXPECT_STREQ(config_manager_get_google_api_key(), "g-key");
    EXPECT_FALSE(config_manager_get_deep_sleep_enabled());
    EXPECT_FALSE(config_manager_get_low_battery_indicator());
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 25);
    EXPECT_TRUE(config_manager_get_debug_log_enabled());
    EXPECT_EQ(config_manager_get_config_last_updated(), 1700000000);

    // Firmware before schedules: one schedule takes it all, its server may
    // push config as before, and the ETag and pin are its URL's
    ASSERT_EQ(Count(), 1);
    EXPECT_STREQ(S(0).id, "00000000");
    EXPECT_EQ(S(0).n_rules, 2);
    EXPECT_TRUE(S(0).manage_config);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://srv/thumb/1"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://other/image"));
    EXPECT_EQ(StoredStr(NVS_CA_CERT_SERVER_KEY), "https://srv/image");
    EXPECT_EQ(StoredStr(NVS_ROTATE_SCHEDULES_KEY),
              R"([{"id":"00000000","cron":["0 8 *","30 18 1-5"],"source":"url",)"
              R"("order":"sequential","url":"https://srv/image","access_token":"tok",)"
              R"("http_header_key":"X-Key","http_header_value":"val",)"
              R"("save_downloaded_images":true,"manage_config":true}])");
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

// Every touch counts, two in the same second too (specs/sync)
TEST_F(ConfigManagerTest, EveryTouchCountsAsAnEdit)
{
    SeedNamespace();
    Init();
    uint32_t before = config_manager_get_config_edits();
    config_manager_touch_config();
    config_manager_touch_config();
    EXPECT_EQ(config_manager_get_config_edits(), before + 2);
}

// The fetch's own touch (a dropped pin) keeps its payload; an edit's doesn't
TEST_F(ConfigManagerTest, TouchFollowingMovesTheAskedCountIfItWasCurrent)
{
    SeedNamespace();
    Init();
    uint32_t asked = config_manager_get_config_edits();
    config_manager_touch_config_following(&asked);
    EXPECT_EQ(asked, config_manager_get_config_edits());

    uint32_t stale = asked;
    config_manager_touch_config();
    config_manager_touch_config_following(&stale);
    EXPECT_EQ(stale, asked);
    EXPECT_NE(stale, config_manager_get_config_edits());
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

// Schedules (#180) are stored as the API's JSON, defaults left out, with the
// first one's settings and every rule under the older keys for a rollback
TEST_F(ConfigManagerTest, SchedulesPersist)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url",
        "url":"http://ha.local/dash.png","access_token":"tok","manage_config":true},
        {"id":"","cron":["0 7 *","30 12 *"],"order":"sequential"}])");
    ASSERT_EQ(Count(), 2);
    EXPECT_STREQ(S(0).id, "3f9a12c4");
    EXPECT_TRUE(schedule_id_valid(S(1).id));
    std::string second = S(1).id;
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"*/15 7-9 1-5", "0 7 *", "30 12 *"}));
    EXPECT_EQ(StoredStr(NVS_ROTATE_SCHEDULES_KEY),
              R"([{"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url",)"
              R"("url":"http://ha.local/dash.png","access_token":"tok","manage_config":true},)"
              R"({"id":")" +
                  second + R"(","cron":["0 7 *","30 12 *"],"order":"sequential"}])");
    EXPECT_EQ(StoredStr(NVS_ROTATE_CRON_KEY), "*/15 7-9 1-5\n0 7 *\n30 12 *");
    EXPECT_EQ(StoredStr(NVS_IMAGE_URL_KEY), "http://ha.local/dash.png");
    EXPECT_EQ(StoredStr(NVS_ACCESS_TOKEN_KEY), "tok");
    uint8_t mode = 0xff;
    ASSERT_TRUE(fake_nvs_get_u8_value(NS, NVS_ROTATION_MODE_KEY, &mode));
    EXPECT_EQ(mode, ROTATION_MODE_URL);

    Init();
    ASSERT_EQ(Count(), 2);
    EXPECT_STREQ(S(0).id, "3f9a12c4");
    EXPECT_STREQ(S(1).id, second.c_str());
    EXPECT_STREQ(S(0).access_token, "tok");
    EXPECT_TRUE(S(1).sequential);
    // The first schedule's, for clients that don't know schedules
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
    EXPECT_STREQ(config_manager_get_image_url(), "http://ha.local/dash.png");

    schedule_t none = {};
    EXPECT_EQ(config_manager_set_schedules(&none, 0), ESP_ERR_INVALID_ARG);
    EXPECT_EQ(config_manager_set_schedules(&none, 1), ESP_ERR_INVALID_ARG);  // no rules
    schedule_t copy;
    EXPECT_TRUE(config_manager_copy_schedule(1, &copy));
    EXPECT_STREQ(copy.id, second.c_str());
    EXPECT_FALSE(config_manager_copy_schedule(2, &copy));
}

// Config pushes follow the server: every schedule on it must allow them
TEST_F(ConfigManagerTest, MayManageFollowsTheServer)
{
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"http://srv:9607/image/a",
                      "manage_config":true},
                     {"cron":["0 9 *"],"source":"url","url":"http://srv:9607/image/b",
                      "manage_config":true}])");
    EXPECT_TRUE(config_manager_may_manage("http://srv:9607/image/a"));
    EXPECT_FALSE(config_manager_may_manage("http://other/image"));

    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"http://srv:9607/image/a",
                      "manage_config":true},
                     {"cron":["0 9 *"],"source":"url","url":"http://srv:9607/image/b"}])");
    EXPECT_FALSE(config_manager_may_manage("http://srv:9607/image/a"));
}

// Seven schedules with long tokens and headers don't fit NVS: refused, and
// nothing changes
TEST_F(ConfigManagerTest, SchedulesTooLargeForNvsAreRefused)
{
    SeedNamespace();
    Init();
    std::string token(ACCESS_TOKEN_MAX_LEN - 1, 't');
    std::string json = "[";
    for (int i = 0; i < MAX_CRON_RULES; i++) {
        json += std::string(i ? "," : "") + R"({"cron":["0 )" + std::to_string(i) +
                R"( *"],"access_token":")" + token + R"(","http_header_value":")" +
                std::string(200, 'v') + R"("})";
    }
    json += "]";
    SetSchedules(json.c_str(), ESP_ERR_INVALID_SIZE);
    EXPECT_EQ(Count(), 1);
    EXPECT_STREQ(S(0).access_token, "");

    // The same through the older API's token
    SetSchedules(R"([{"cron":["0 1 *"]},{"cron":["0 2 *"]},{"cron":["0 3 *"]},
        {"cron":["0 4 *"]},{"cron":["0 5 *"]},{"cron":["0 6 *"]},{"cron":["0 7 *"]}])");
    EXPECT_EQ(config_manager_set_http_header_value(std::string(200, 'v').c_str()), ESP_OK);
    EXPECT_EQ(config_manager_set_access_token(token.c_str()), ESP_ERR_INVALID_SIZE);
    EXPECT_STREQ(S(6).access_token, "");
    EXPECT_EQ(config_manager_set_access_token("short"), ESP_OK);
    EXPECT_STREQ(S(6).access_token, "short");
}

// The older API's settings are the first schedule's to read and every
// schedule's to write (Home Assistant, the app)
TEST_F(ConfigManagerTest, OlderSettingsSetEverySchedule)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"cron":["0 9 *"],"url":"http://b/2","http_header_key":"K"}])");
    config_manager_set_image_url("http://c/3");
    config_manager_set_access_token("tok");
    config_manager_set_http_header_key("X-Key");
    config_manager_set_http_header_value("v");
    config_manager_set_save_downloaded_images(true);
    config_manager_set_sd_rotation_mode(SD_ROTATION_SEQUENTIAL);
    config_manager_set_rotation_mode(ROTATION_MODE_URL);
    for (int i = 0; i < 2; i++) {
        EXPECT_STREQ(S(i).url, "http://c/3");
        EXPECT_STREQ(S(i).access_token, "tok");
        EXPECT_STREQ(S(i).header_key, "X-Key");
        EXPECT_STREQ(S(i).header_value, "v");
        EXPECT_TRUE(S(i).save_downloaded);
        EXPECT_TRUE(S(i).sequential);
        EXPECT_EQ(S(i).source, RULE_SOURCE_URL);
    }
    EXPECT_STREQ(config_manager_get_access_token(), "tok");
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_SEQUENTIAL);
    EXPECT_TRUE(config_manager_get_save_downloaded_images());
}

// A client that only knows rotate_cron: unchanged rules keep their schedule,
// new ones join the first, and a schedule left without rules goes
TEST_F(ConfigManagerTest, RulesWithoutSchedulesKeepThemByText)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url","url":"http://ha/d"},
        {"id":"b71e0a55","cron":["0 */2 *"]},{"id":"c0ffee00","cron":["0 21 *"]}])");
    const char *edited[] = {"0 */2 *", "0\t12 *", "*/15 7-9 1-5"};
    config_manager_set_cron_rules(edited, 3);
    ASSERT_EQ(Count(), 2);
    EXPECT_STREQ(S(0).id, "3f9a12c4");
    ASSERT_EQ(S(0).n_rules, 2);
    EXPECT_STREQ(S(0).rules[1], "0 12 *");
    EXPECT_STREQ(S(0).url, "http://ha/d");
    EXPECT_STREQ(S(1).id, "b71e0a55");
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"*/15 7-9 1-5", "0 12 *", "0 */2 *"}));

    // No usable rule changes nothing
    config_manager_set_cron_rules(nullptr, 0);
    EXPECT_EQ(Count(), 2);
}

// After a rollback, a firmware without schedules changed the older keys:
// the next boot takes the change like an older client's write
TEST_F(ConfigManagerTest, SettingsAnOlderFirmwareChangedAreTaken)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"url","url":"http://b/2"}])");
    // Unchanged older keys change nothing
    Init();
    EXPECT_STREQ(S(1).url, "http://b/2");

    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 20 *\n0 9 *");
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://c/3");
    Init();
    ASSERT_EQ(Count(), 2);
    EXPECT_STREQ(S(0).id, "3f9a12c4");
    EXPECT_STREQ(S(0).rules[0], "0 9 *");  // 0 8 * went, 0 9 * joined the first
    EXPECT_STREQ(S(1).id, "b71e0a55");
    EXPECT_STREQ(S(0).url, "http://c/3");
    EXPECT_STREQ(S(1).url, "http://c/3");
    // and is stored that way
    Init();
    EXPECT_STREQ(S(1).url, "http://c/3");
    EXPECT_EQ(StoredStr(NVS_ROTATE_CRON_KEY), "0 9 *\n0 20 *");
}

// After a rollback, an older firmware edited the first schedule's rule: a
// storage schedule stays on storage (seen on the E1002)
TEST_F(ConfigManagerTest, RuleAnOlderFirmwareEditedKeepsOtherSources)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"00000000","cron":["0 6-22/2 *"],"source":"url","url":"http://srv/image",
        "access_token":"t","manage_config":true},
        {"id":"5ca1ab1e","cron":["30 23 *"],"order":"sequential"}])");
    // Its save rewrites every older key, the others as it read them
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 7-21/2 *\n30 23 *");
    fake_nvs_put_u8(NS, NVS_ROTATION_MODE_KEY, ROTATION_MODE_URL);
    fake_nvs_put_u8(NS, NVS_SD_ROTATION_MODE_KEY, SD_ROTATION_RANDOM);
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://srv/image");
    fake_nvs_put_str(NS, NVS_ACCESS_TOKEN_KEY, "t");
    fake_nvs_put_str(NS, NVS_HTTP_HEADER_KEY_KEY, "");
    fake_nvs_put_str(NS, NVS_HTTP_HEADER_VALUE_KEY, "");
    fake_nvs_put_u8(NS, NVS_SAVE_DOWNLOADED_KEY, 0);
    Init();
    ASSERT_EQ(Count(), 2);
    EXPECT_STREQ(S(0).rules[0], "0 7-21/2 *");
    EXPECT_EQ(S(1).source, RULE_SOURCE_STORAGE);
    EXPECT_STREQ(S(1).url, "");
    EXPECT_TRUE(S(1).sequential);
}

// After a rollback, an older firmware dropped the first schedule's only rule
// and changed nothing else: the others keep their settings (codex review)
TEST_F(ConfigManagerTest, RulesAnOlderFirmwareDroppedLeaveTheRestAlone)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"url","url":"http://b/2",
         "access_token":"tok"}])");
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 20 *");
    Init();
    ASSERT_EQ(Count(), 1);
    EXPECT_STREQ(S(0).id, "b71e0a55");
    EXPECT_STREQ(S(0).url, "http://b/2");
    EXPECT_STREQ(S(0).access_token, "tok");
}

// A write NVS refuses is reported, and changes nothing: not the schedules
// in use, nor the older keys a reboot would take for an older firmware's
// edits (codex review)
TEST_F(ConfigManagerTest, SchedulesNvsRefusesChangeNothing)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"}])");
    fake_nvs_fail_open(ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    std::vector<schedule_t> next(1, S(0));
    snprintf(next[0].url, sizeof(next[0].url), "http://b/2");
    EXPECT_NE(config_manager_set_schedules(next.data(), 1), ESP_OK);
    fake_nvs_fail_open(ESP_OK);
    EXPECT_STREQ(S(0).url, "http://a/1");
    Init();
    EXPECT_STREQ(S(0).url, "http://a/1");
}

// A power cut anywhere in a save leaves the old schedules or the new ones,
// never the older keys taken for an older firmware's edits (codex review)
TEST_F(ConfigManagerTest, PowerCutDuringASaveKeepsOneWholeVersion)
{
    const char *before = R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"url","url":"http://b/2"}])";
    const char *after = R"([{"id":"3f9a12c4","cron":["0 9 *"],"source":"url","url":"http://c/3"},
        {"id":"b71e0a55","cron":["0 21 *"],"source":"url","url":"http://b/2"}])";
    for (int writes = 0; writes < 14; writes++) {
        SCOPED_TRACE(writes);
        fake_nvs_reset();
        SeedNamespace();
        Init();
        SetSchedules(before);
        config_manager_set_image_etag("\"a\"", "http://a/1");
        fake_nvs_lose_power_after(writes);
        SetSchedules(after);
        fake_nvs_lose_power_after(-1);
        Init();
        ASSERT_EQ(Count(), 2);
        std::string first = S(0).url, second = S(1).url;
        bool old_ones = first == "http://a/1" && second == "http://b/2" &&
                        std::string(S(0).rules[0]) == "0 8 *";
        bool new_ones = first == "http://c/3" && second == "http://b/2" &&
                        std::string(S(0).rules[0]) == "0 9 *";
        EXPECT_TRUE(old_ones || new_ones) << first << " " << second << " " << S(0).rules[0];
        // and the older keys are whole again; the ETag stays its URL's
        EXPECT_EQ(StoredStr(NVS_IMAGE_URL_KEY), first);
        EXPECT_STREQ(config_manager_get_image_etag("http://a/1"), "\"a\"");
        EXPECT_STREQ(config_manager_get_image_etag("http://c/3"), "");
        EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_MIRROR_PENDING_KEY));
    }
}

// After a rollback an older firmware moved the image URL to another
// self-signed server and pinned it: the pin is that server's now
TEST_F(ConfigManagerTest, PinAnOlderFirmwareTookIsItsUrls)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    const uint8_t der[] = {1, 2, 3};
    config_manager_set_ca_cert_der(der, sizeof(der), "https://a/1");
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "https://b/2");
    fake_nvs_put_blob(NS, NVS_CA_CERT_KEY, {9, 9});
    Init();
    EXPECT_STREQ(S(0).url, "https://b/2");
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
    EXPECT_EQ(StoredStr(NVS_CA_CERT_SERVER_KEY), "https://b/2");
    EXPECT_FALSE(config_manager_ca_cert_covers("https://a/1"));  // no schedule's any more
}

// Stored schedules NVS can't read this boot are left alone, not replaced
// by a schedule rebuilt from the older keys (codex review)
TEST_F(ConfigManagerTest, UnreadableStoredSchedulesAreKept)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"url":"http://b/2"}])");
    std::string stored = StoredStr(NVS_ROTATE_SCHEDULES_KEY);
    fake_nvs_fail_get_str(NVS_ROTATE_SCHEDULES_KEY, ESP_FAIL);
    Init();
    EXPECT_EQ(Count(), 1);  // running on the older keys
    fake_nvs_fail_get_str(nullptr, ESP_OK);
    EXPECT_EQ(StoredStr(NVS_ROTATE_SCHEDULES_KEY), stored);
    Init();
    EXPECT_EQ(Count(), 2);
}

// An older firmware clears the URL by erasing its key
TEST_F(ConfigManagerTest, UrlAnOlderFirmwareClearedStaysCleared)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"url":"http://b/2"}])");
    nvs_handle_t h;
    ASSERT_EQ(nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h), ESP_OK);
    nvs_erase_key(h, NVS_IMAGE_URL_KEY);
    nvs_commit(h);
    nvs_close(h);
    Init();
    EXPECT_STREQ(S(0).url, "");
    EXPECT_STREQ(S(1).url, "");
}

// Unreadable stored schedules fall back to the older keys, which hold the
// first schedule
TEST_F(ConfigManagerTest, UnreadableSchedulesFallBackToTheOlderKeys)
{
    SeedNamespace();
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 8 *\n0 20 *");
    fake_nvs_put_u8(NS, NVS_ROTATION_MODE_KEY, ROTATION_MODE_STORAGE);
    fake_nvs_put_str(NS, NVS_ROTATE_SCHEDULES_KEY, "[{\"id\":\"3f9a12c4\"");
    Init();
    ASSERT_EQ(Count(), 1);
    EXPECT_STREQ(S(0).id, "00000000");
    EXPECT_EQ(S(0).n_rules, 2);
    EXPECT_FALSE(S(0).manage_config);  // no image URL
    // Kept, not saved over: no memory to parse it looks the same (codex review)
    EXPECT_EQ(StoredStr(NVS_ROTATE_SCHEDULES_KEY), "[{\"id\":\"3f9a12c4\"");
}

// Unreadable schedules aren't a migration: the older image URL's server gets
// no say over the frame's settings (codex review)
TEST_F(ConfigManagerTest, UnreadableSchedulesDontLetTheServerManage)
{
    SeedNamespace();
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 8 *");
    fake_nvs_put_u8(NS, NVS_ROTATION_MODE_KEY, ROTATION_MODE_URL);
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://srv/image");
    fake_nvs_put_str(NS, NVS_ROTATE_SCHEDULES_KEY, "[{\"id\":");
    Init();
    ASSERT_EQ(Count(), 1);
    EXPECT_STREQ(S(0).url, "http://srv/image");
    EXPECT_FALSE(S(0).manage_config);
    EXPECT_FALSE(config_manager_may_manage("http://srv/image"));
}

// A fresh frame's schedule isn't stored, but its id never changes
TEST_F(ConfigManagerTest, DefaultScheduleHasAFixedId)
{
    SeedNamespace();
    Init();
    ASSERT_EQ(CronRules(), std::vector<std::string>{DEFAULT_ROTATE_CRON});
    EXPECT_STREQ(S(0).id, "00000000");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_CRON_KEY));
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ROTATE_SCHEDULES_KEY));
    SetSchedules(R"([{"id":"00000000","cron":["0 */12 *"],"source":"url"}])");
    Init();
    EXPECT_STREQ(S(0).id, "00000000");
    EXPECT_EQ(S(0).source, RULE_SOURCE_URL);
}

// The backoff spares the slots that rotate from storage, so the rules are
// split by the source their slots run
TEST_F(ConfigManagerTest, RulesBySource)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url"},{"cron":["0 9 *","0 10 *"]}])");
    cron_rule_t url[MAX_CRON_RULES], storage[MAX_CRON_RULES];
    int n_url, n_storage;
    config_manager_get_rules_by_source(url, &n_url, storage, &n_storage);
    EXPECT_EQ(n_url, 1);
    EXPECT_EQ(n_storage, 2);

    // The hotspot fetches nothing
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
    config_manager_get_rules_by_source(url, &n_url, storage, &n_storage);
    EXPECT_EQ(n_url, 0);
    EXPECT_EQ(n_storage, 3);
}

// A rotation uses the schedule with the latest slot (#180)
TEST_F(ConfigManagerTest, ScheduleAtFollowsTheLatestSlot)
{
    setenv("TZ", "UTC0", 1);
    tzset();
    SeedNamespace();
    Init();
    config_manager_set_auto_rotate(true);
    SetSchedules(
        R"([{"cron":["*/15 7-9 1-5"],"source":"url"},{"cron":["0 */2 *"],"order":"sequential"}])");

    // Monday 2026-12-21
    const time_t monday = 1797811200;
    int index = -2;
    EXPECT_EQ(config_manager_get_rotation_mode_at(monday + 8 * 3600, &index), ROTATION_MODE_URL);
    EXPECT_EQ(index, 0);
    EXPECT_EQ(config_manager_get_rotation_mode_at(monday + 10 * 3600 + 1800, &index),
              ROTATION_MODE_STORAGE);
    EXPECT_EQ(index, 1);
    EXPECT_TRUE(config_manager_get_schedule_sequential(index));
    EXPECT_FALSE(config_manager_get_schedule_sequential(5));
    // A wake a few seconds before 07:00 rotates for 07:00
    EXPECT_EQ(config_manager_get_schedule_at(monday + 7 * 3600 - 3), 0);
    EXPECT_EQ(config_manager_get_schedule_at(monday + 7 * 3600 - 30), 1);

    // The hotspot has no network to fetch from
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
    EXPECT_EQ(config_manager_get_rotation_mode_at(monday + 8 * 3600, nullptr),
              ROTATION_MODE_STORAGE);
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);

    // With auto-rotate off, the first schedule
    config_manager_set_auto_rotate(false);
    EXPECT_EQ(config_manager_get_schedule_at(monday + 10 * 3600 + 1800), 0);
}

// A storage schedule on a frame without storage fetches its URL
TEST_F(ConfigManagerTest, StorageSourceNeedsStorage)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 * *"],"source":"storage"}])");
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_STORAGE);
    test_storage_persistent = false;
    EXPECT_EQ(config_manager_get_rotation_mode(), ROTATION_MODE_URL);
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

// One ETag, for the URL it came from: another server's may name another
// picture (codex review)
TEST_F(ConfigManagerTest, EtagIsItsUrls)
{
    SeedNamespace();
    Init();
    config_manager_set_image_etag("\"v1\"", "https://a/img");
    EXPECT_STREQ(config_manager_get_image_etag("https://a/img"), "\"v1\"");
    EXPECT_STREQ(config_manager_get_image_etag("https://b/img"), "");
    EXPECT_STREQ(config_manager_get_image_etag(nullptr), "");
    EXPECT_EQ(StoredStr(NVS_ETAG_URL_KEY), "https://a/img\n\"v1\"");
    Init();
    EXPECT_STREQ(config_manager_get_image_etag("https://a/img"), "\"v1\"");

    config_manager_clear_image_etag();
    EXPECT_STREQ(config_manager_get_image_etag("https://a/img"), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ETAG_URL_KEY));
}

// Older firmware reads image_etag for its image URL, the first schedule's:
// another schedule's ETag never lands there (codex review)
TEST_F(ConfigManagerTest, OlderEtagKeyHoldsOnlyTheFirstSchedulesEtag)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://b/2"}])");
    config_manager_set_image_etag("\"b\"", "http://b/2");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    Init();
    EXPECT_STREQ(config_manager_get_image_etag("http://b/2"), "\"b\"");

    config_manager_set_image_etag("\"a\"", "http://a/1");
    EXPECT_EQ(StoredStr(NVS_IMAGE_ETAG_KEY), "\"a\"");
    // The first schedule moves elsewhere: its old ETag leaves the key
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://c/3"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://b/2"}])");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    Init();
    EXPECT_STREQ(config_manager_get_image_etag("http://a/1"), "\"a\"");
}

// After a rollback an older firmware re-trusted its image URL's server,
// the URL unchanged: the pin is that URL's now (codex review)
TEST_F(ConfigManagerTest, PinAnOlderFirmwareReplacedIsItsUrls)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t der[] = {1, 2, 3};
    config_manager_set_ca_cert_der(der, sizeof(der), "https://b/2");
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));  // still this one's
    fake_nvs_put_blob(NS, NVS_CA_CERT_KEY, {7, 7, 7});
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));  // its own pin stays
}

// After a reset older firmware may have shown another picture without a
// trace; only the first schedule's ETag, which it keeps, survives
TEST_F(ConfigManagerTest, AResetForgetsTheEtag)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://b/2"}])");
    // Even the first schedule's: the reset may have come after its picture was
    // replaced and before the ETag was (TLA+)
    config_manager_set_image_etag("\"a\"", "http://a/1");
    config_manager_note_reset_boot();
    EXPECT_STREQ(config_manager_get_image_etag("http://a/1"), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_ETAG_URL_KEY));
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
}

// After a rollback an older firmware fetched its image URL and kept that
// ETag: which picture it validates is unknown (that firmware kept it past
// other pictures), so it goes, as does the one stored before (TLA+)
TEST_F(ConfigManagerTest, EtagAnOlderFirmwareTookGoes)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://b/2"}])");
    config_manager_set_image_etag("\"b\"", "http://b/2");
    fake_nvs_put_str(NS, NVS_IMAGE_ETAG_KEY, "\"a\"");
    Init();
    EXPECT_STREQ(config_manager_get_image_etag("http://b/2"), "");
    EXPECT_STREQ(config_manager_get_image_etag("http://a/1"), "");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
}

// ca_cert_sum as config_manager.c computes it (FNV-1a)
static uint32_t CertSum(std::vector<uint8_t> der)
{
    uint32_t h = 2166136261u;
    for (uint8_t c : der) {
        h = (h ^ c) * 16777619u;
    }
    return h;
}

// A pin per server, each for the server it was taken from; one goes when no
// schedule's URL is on its server any more, the others stay
TEST_F(ConfigManagerTest, PinsArePerServer)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"https://srv:8443/image"},
        {"cron":["0 9 *"],"source":"url","url":"https://nas.lan/photo"},
        {"cron":["0 10 *"],"source":"url","url":"https://ha.local/d.png"}])");
    const uint8_t a[] = {1, 2, 3}, b[] = {4, 5};
    ASSERT_EQ(config_manager_set_ca_cert_der(a, sizeof(a), "https://srv:8443/image"), ESP_OK);
    ASSERT_EQ(config_manager_set_ca_cert_der(b, sizeof(b), "https://nas.lan/photo"), ESP_OK);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://SRV:8443/thumb/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://nas.lan/other"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://ha.local/d.png"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://srv/image"));  // another port
    size_t len = 0;
    uint32_t gen = 0;
    uint8_t *copy = config_manager_copy_ca_cert_der("https://nas.lan/x", &len, &gen);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(std::vector<uint8_t>(copy, copy + len), std::vector<uint8_t>(b, b + 2));
    free(copy);
    EXPECT_EQ(config_manager_copy_ca_cert_der("https://ha.local/d.png", &len, &gen), nullptr);
    EXPECT_EQ(len, 0u);

    char servers[PIN_STORE_MAX][IMAGE_URL_MAX_LEN];
    ASSERT_EQ(config_manager_get_ca_cert_servers(servers, PIN_STORE_MAX), 2);
    // And after a reboot
    Init();
    ASSERT_EQ(config_manager_get_ca_cert_servers(servers, PIN_STORE_MAX), 2);
    EXPECT_STREQ(servers[0], "https://srv:8443/image");
    EXPECT_STREQ(servers[1], "https://nas.lan/photo");

    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"https://ha.local/d.png"},
        {"cron":["0 9 *"],"source":"url","url":"https://nas.lan/photo"}])");
    EXPECT_FALSE(config_manager_ca_cert_covers("https://srv:8443/image"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://nas.lan/photo"));
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"https://ha.local/d.png"}])");
    EXPECT_FALSE(config_manager_has_ca_cert());
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_CA_PINS_KEY));
}

// ca_cert, which firmware before schedules reads, holds the first schedule's
// server's pin, following the schedules
TEST_F(ConfigManagerTest, OlderKeyHoldsTheFirstSchedulesPin)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2, 2};
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_CA_CERT_KEY));
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    std::vector<uint8_t> stored;
    ASSERT_TRUE(fake_nvs_get_blob_value(NS, NVS_CA_CERT_KEY, &stored));
    EXPECT_EQ(stored, std::vector<uint8_t>(a, a + 2));
    EXPECT_EQ(StoredStr(NVS_CA_CERT_SERVER_KEY), "https://a/1");

    SetSchedules(R"([{"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"},
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    ASSERT_TRUE(fake_nvs_get_blob_value(NS, NVS_CA_CERT_KEY, &stored));
    EXPECT_EQ(stored, std::vector<uint8_t>(b, b + 3));
    EXPECT_EQ(StoredStr(NVS_CA_CERT_SERVER_KEY), "https://b/2");
    // A reboot isn't an older firmware's change
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
}

// After a rollback an older firmware cleared its image URL's pin: that
// server's pin goes, the others stay
TEST_F(ConfigManagerTest, PinAnOlderFirmwareErasedGoes)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    fake_nvs_erase(NS, NVS_CA_CERT_KEY);
    Init();
    EXPECT_FALSE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
}

// An older key that fails to read isn't an older firmware's change: the
// schedules keep their URLs (codex review)
TEST_F(ConfigManagerTest, UnreadableOlderUrlKeepsTheSchedulesUrls)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://b/2"}])");
    fake_nvs_fail_get_str(NVS_IMAGE_URL_KEY, ESP_FAIL);
    Init();
    EXPECT_STREQ(S(0).url, "http://a/1");
    EXPECT_STREQ(S(1).url, "http://b/2");
    fake_nvs_fail_get_str(nullptr, ESP_OK);
    Init();
    EXPECT_STREQ(S(1).url, "http://b/2");
}

// Schedules that can't be read at boot run on the first one's settings: the
// other servers' pins stay for when they read again (codex review)
TEST_F(ConfigManagerTest, UnreadableSchedulesKeepThePins)
{
    SeedNamespace();
    Init();
    std::string list = R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])";
    SetSchedules(list.c_str());
    const uint8_t a[] = {1}, b[] = {2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    std::string stored = StoredStr(NVS_ROTATE_SCHEDULES_KEY);
    fake_nvs_put_str(NS, NVS_ROTATE_SCHEDULES_KEY, "[{\"id\":");
    Init();
    ASSERT_EQ(Count(), 1);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
    fake_nvs_put_str(NS, NVS_ROTATE_SCHEDULES_KEY, stored);
    Init();
    ASSERT_EQ(Count(), 2);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
}

// ca_cert that fails to read isn't one an older firmware erased: its
// server's pin stays (codex review)
TEST_F(ConfigManagerTest, UnreadableOlderPinIsKept)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    const uint8_t a[] = {1, 1};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    fake_nvs_fail_get_blob(NVS_CA_CERT_KEY, ESP_FAIL);
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
}

// ca_pins that fails to read is kept: ca_cert is used meanwhile, and no
// other server's pin is lost (codex review)
TEST_F(ConfigManagerTest, UnreadablePinsAreKept)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    fake_nvs_fail_get_blob(NVS_CA_PINS_KEY, ESP_FAIL);
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));  // from ca_cert
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
}

// A save keeps every pin until its schedules are stored: a reset in between
// leaves the old schedules with their pins (codex review)
TEST_F(ConfigManagerTest, PinsOutliveASaveCutShort)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    const char *next[] = {"https://b/2"};
    config_manager_keep_pins_for(next, 1);
    ASSERT_EQ(config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2"), ESP_OK);
    Init();  // the power went before the schedules were stored
    EXPECT_STREQ(S(0).url, "https://a/1");
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://b/2"));  // pruned at boot
}

// A reset anywhere in moving ca_cert to another server never looks like an
// older firmware's edit: a pin still used stays (TLA+)
TEST_F(ConfigManagerTest, OlderKeyMovedMidwayKeepsThePins)
{
    auto setup = [&] {
        fake_nvs_reset();
        SeedNamespace();
        Init();
        SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
            {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
        const uint8_t a[] = {1, 1}, b[] = {2, 2};
        config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
        config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    };
    // The first schedule moves to a public server; a stays in use
    const char *moved = R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://pub/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://a/1"}])";
    setup();
    int before = fake_nvs_writes();
    SetSchedules(moved);
    int writes = fake_nvs_writes() - before;
    ASSERT_GT(writes, 0);
    for (int k = 0; k <= writes; k++) {
        setup();
        fake_nvs_lose_power_after(k);
        SetSchedules(moved);
        fake_nvs_lose_power_after(-1);
        Init();
        EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1")) << "power lost after " << k;
    }
}

// While ca_pins doesn't read, a pin change reads it again first, and is
// refused rather than saving over the other servers' pins (TLA+)
TEST_F(ConfigManagerTest, NoPinChangeOverUnreadablePins)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2}, b2[] = {3, 3};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    fake_nvs_fail_get_blob(NVS_CA_PINS_KEY, ESP_FAIL);
    Init();
    EXPECT_EQ(config_manager_set_ca_cert_der(b2, sizeof(b2), "https://b/2"), ESP_ERR_INVALID_STATE);
    // Read again: the change goes through, over every pin
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    EXPECT_EQ(config_manager_set_ca_cert_der(b2, sizeof(b2), "https://b/2"), ESP_OK);
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
}

// After a rollback an older firmware moved its URL to b, pinning it, then
// dropped that pin: ca_cert_srv still names a, whose pin stays (TLA+)
TEST_F(ConfigManagerTest, PinAnOlderFirmwareDroppedIsItsUrls)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://a/2"}])");
    const uint8_t a[] = {1, 1};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "https://b/1");
    fake_nvs_erase(NS, NVS_CA_CERT_KEY);
    Init();
    EXPECT_STREQ(S(0).url, "https://b/1");
    EXPECT_FALSE(config_manager_ca_cert_covers("https://b/1"));
}

// A power cut while the boot stores an older firmware's edit loses nothing:
// the next boot takes the edit again (TLA+)
TEST_F(ConfigManagerTest, OlderEditsSurviveACutWhileTakingThem)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"}])");
    int before = fake_nvs_writes();
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://b/2");
    Init();
    int writes = fake_nvs_writes() - before;
    for (int k = 0; k <= writes; k++) {
        fake_nvs_reset();
        SeedNamespace();
        Init();
        SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"}])");
        fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://b/2");
        fake_nvs_lose_power_after(k);
        Init();
        fake_nvs_lose_power_after(-1);
        Init();
        EXPECT_STREQ(S(0).url, "http://b/2") << "power lost after " << k;
    }
}

// Older firmware dropped a's pin while ca_pins didn't read at the return:
// once the pins read again, a's is gone and ca_cert rewritten, so a later
// change of the image URL can't make the next boot drop another's (TLA+)
TEST_F(ConfigManagerTest, DroppedPinIsTakenOnceThePinsRead)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2}, c[] = {3, 3};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    fake_nvs_erase(NS, NVS_CA_CERT_KEY);  // older firmware dropped a's pin
    fake_nvs_fail_get_blob(NVS_CA_PINS_KEY, ESP_FAIL);
    Init();
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    ASSERT_EQ(config_manager_set_ca_cert_der(c, sizeof(c), "https://c/3"), ESP_OK);
    EXPECT_FALSE(config_manager_ca_cert_covers("https://a/1"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
    // The schedules swap: a reboot drops nothing more
    SetSchedules(R"([{"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"},
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://c/3"}])");
    Init();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://c/3"));
}

// ca_cert left by a move of it cut short is this firmware's copy (its
// checksum matches): a boot whose pins don't read gives it to nobody, not to
// the image URL's server (TLA+)
TEST_F(ConfigManagerTest, CopyCutShortIsNobodysPin)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2");
    // The schedules swapped; ca_cert still holds a's, its server erased first
    // by the move, when the power went
    SetSchedules(R"([{"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"},
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    fake_nvs_put_blob(NS, NVS_CA_CERT_KEY, {1, 1});
    fake_nvs_put_u32(NS, NVS_CA_CERT_SUM_KEY, CertSum({1, 1}));
    fake_nvs_erase(NS, NVS_CA_CERT_SERVER_KEY);
    fake_nvs_fail_get_blob(NVS_CA_PINS_KEY, ESP_FAIL);
    Init();
    size_t len = 0;
    uint32_t gen = 0;
    EXPECT_EQ(config_manager_copy_ca_cert_der("https://b/2", &len, &gen), nullptr);
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    Init();
    uint8_t *got = config_manager_copy_ca_cert_der("https://b/2", &len, &gen);
    ASSERT_NE(got, nullptr);
    EXPECT_EQ(std::vector<uint8_t>(got, got + len), std::vector<uint8_t>(b, b + 2));
    free(got);
}

// Moving to schedules records the image URL's server: Downloads copies saved
// before scopes are its (codex review)
TEST_F(ConfigManagerTest, MigrationRecordsTheDownloadsServer)
{
    SeedNamespace();
    fake_nvs_put_str(NS, NVS_ROTATE_CRON_KEY, "0 8 *");
    fake_nvs_put_str(NS, NVS_IMAGE_URL_KEY, "http://photos.lan:9607/image");
    Init();
    char want[DOWNLOAD_SCOPE_LEN + 1];
    download_scope_of("http://photos.lan:9607/image", want);
    EXPECT_STREQ(config_manager_get_legacy_download_scope(), want);
    // Kept across boots, and not moved by a later URL
    SetSchedules(R"([{"id":"00000000","cron":["0 8 *"],"source":"url","url":"http://nas/x"}])");
    Init();
    EXPECT_STREQ(config_manager_get_legacy_download_scope(), want);
}

// A pin that can't be stored isn't kept in memory only: the change fails, and
// the pins stay as they were (codex review)
TEST_F(ConfigManagerTest, PinNotStoredIsRefused)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, b[] = {2, 2};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    fake_nvs_fail_set_blob(NVS_CA_PINS_KEY, ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    EXPECT_EQ(config_manager_set_ca_cert_der(b, sizeof(b), "https://b/2"),
              ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    EXPECT_FALSE(config_manager_ca_cert_covers("https://b/2"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a/1"));
    fake_nvs_fail_set_blob(nullptr, ESP_OK);
}

// A renewal that can't be stored puts ca_cert back as well, so older
// firmware doesn't trust what this one refused (codex review)
TEST_F(ConfigManagerTest, FailedRenewalPutsTheOlderCopyBack)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a/1"}])");
    const uint8_t old_der[] = {1, 1}, new_der[] = {9, 9};
    ASSERT_EQ(config_manager_set_ca_cert_der(old_der, sizeof(old_der), "https://a/1"), ESP_OK);
    fake_nvs_fail_set_blob(NVS_CA_PINS_KEY, ESP_ERR_NVS_NOT_ENOUGH_SPACE);
    EXPECT_NE(config_manager_set_ca_cert_der(new_der, sizeof(new_der), "https://a/1"), ESP_OK);
    fake_nvs_fail_set_blob(nullptr, ESP_OK);
    std::vector<uint8_t> blob;
    ASSERT_TRUE(fake_nvs_get_blob_value(NS, NVS_CA_CERT_KEY, &blob));
    EXPECT_EQ(blob, std::vector<uint8_t>(old_der, old_der + 2));
    uint32_t sum = 0;
    ASSERT_TRUE(fake_nvs_get_u32_value(NS, NVS_CA_CERT_SUM_KEY, &sum));
    EXPECT_EQ(sum, CertSum({1, 1}));
}

// A failed change puts every pin back as it was
TEST_F(ConfigManagerTest, PinSnapshotRestoresEveryPin)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"https://a/1"},
        {"cron":["0 9 *"],"source":"url","url":"https://b/2"}])");
    const uint8_t a[] = {1, 1}, a2[] = {3, 3}, c[] = {4};
    config_manager_set_ca_cert_der(a, sizeof(a), "https://a/1");
    uint32_t gen = 0;
    void *snap = config_manager_pins_snapshot(&gen);
    ASSERT_NE(snap, nullptr);
    config_manager_set_ca_cert_der(a2, sizeof(a2), "https://a/1");
    config_manager_set_ca_cert_der(c, sizeof(c), "https://b/2");
    config_manager_pins_settle(snap, gen, true);
    size_t len = 0;
    uint8_t *copy = config_manager_copy_ca_cert_der("https://a/1", &len, &gen);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(std::vector<uint8_t>(copy, copy + len), std::vector<uint8_t>(a, a + 2));
    free(copy);
    EXPECT_FALSE(config_manager_ca_cert_covers("https://b/2"));

    // A change that went through keeps its pins
    snap = config_manager_pins_snapshot(&gen);
    config_manager_set_ca_cert_der(c, sizeof(c), "https://b/2");
    config_manager_pins_settle(snap, gen, false);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b/2"));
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
    config_manager_set_image_etag("\"a\"", "http://a/");
    // Remove it behind the setter's back: an unchanged value isn't rewritten
    fake_nvs_reset();
    SeedNamespace();
    config_manager_set_image_etag("\"a\"", "http://a/");
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_IMAGE_ETAG_KEY));
    config_manager_set_image_etag(nullptr, "http://a/");
    EXPECT_STREQ(config_manager_get_image_etag("http://a/"), "");
}

TEST_F(ConfigManagerTest, CaCertCopyAndGenerationGuardedClear)
{
    SeedNamespace();
    Init();
    SetSchedules(R"([{"cron":["0 8 *"],"source":"url","url":"https://srv/"}])");
    const uint8_t der[] = {1, 2, 3, 4};
    config_manager_set_ca_cert_der(der, sizeof(der), "https://srv/");
    EXPECT_TRUE(config_manager_has_ca_cert());
    std::vector<uint8_t> stored;
    ASSERT_TRUE(fake_nvs_get_blob_value(NS, NVS_CA_CERT_KEY, &stored));
    EXPECT_EQ(stored, std::vector<uint8_t>(der, der + 4));

    size_t len = 0;
    uint32_t gen = 0;
    uint8_t *copy = config_manager_copy_ca_cert_der("https://srv/", &len, &gen);
    ASSERT_NE(copy, nullptr);
    EXPECT_EQ(std::vector<uint8_t>(copy, copy + len), std::vector<uint8_t>(der, der + 4));
    free(copy);

    // Replaced since the copy was taken: a clear against the old generation
    // must not drop the new certificate
    const uint8_t der2[] = {9, 9};
    config_manager_set_ca_cert_der(der2, sizeof(der2), "https://srv/");
    EXPECT_FALSE(config_manager_clear_ca_cert_der_if_unchanged("https://srv/", gen));
    EXPECT_TRUE(config_manager_has_ca_cert());

    uint32_t gen2 = 0;
    free(config_manager_copy_ca_cert_der("https://srv/", &len, &gen2));
    EXPECT_NE(gen2, gen);
    EXPECT_TRUE(config_manager_clear_ca_cert_der_if_unchanged("https://srv/", gen2));
    EXPECT_FALSE(config_manager_has_ca_cert());
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_CA_CERT_KEY));
    EXPECT_EQ(config_manager_copy_ca_cert_der("https://srv/", &len, &gen2), nullptr);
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

TEST_F(ConfigManagerTest, StatusUrlIsAnHttpUrlOrEmpty)
{
    SeedNamespace();
    Init();
    EXPECT_EQ(StatusUrl(), "");
    const char *url = "https://nas.local:9607/api/frame-status?key=1";
    EXPECT_EQ(config_manager_set_status_url(url), ESP_OK);
    std::string longest = "http://" + std::string(STATUS_URL_MAX_LEN - 7, 'a');
    for (const char *bad : {"nas.local/x", "ftp://nas/x", "http://", "http:///x", "http://nas/a b",
                            "http://nas/\r\nX: y", longest.c_str()}) {
        EXPECT_EQ(config_manager_set_status_url(bad), ESP_ERR_INVALID_ARG) << bad;
    }
    EXPECT_EQ(StatusUrl(), url);
    Init();
    EXPECT_EQ(StatusUrl(), url);
    EXPECT_EQ(config_manager_set_status_url(""), ESP_OK);
    EXPECT_EQ(StoredStr(NVS_STATUS_URL_KEY), "");
}

// Setters still update the live value when NVS can't be opened; the
// schedules don't, as they would be gone after a reboot
TEST_F(ConfigManagerTest, SettersKeepWorkingWhenNvsIsUnavailable)
{
    SeedNamespace();
    Init();
    fake_nvs_fail_open(ESP_ERR_NVS_NOT_INITIALIZED);
    config_manager_set_device_name("Offline");
    config_manager_set_auto_rotate(true);
    const char *rules[] = {"0 3 *"};
    EXPECT_EQ(config_manager_set_cron_rules(rules, 1), ESP_ERR_NVS_NOT_INITIALIZED);
    EXPECT_STREQ(config_manager_get_device_name(), "Offline");
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(CronRules(), std::vector<std::string>{DEFAULT_ROTATE_CRON});
    fake_nvs_fail_open(ESP_OK);
    EXPECT_EQ(StoredStr(NVS_DEVICE_NAME_KEY), "<missing>");
}
}  // namespace
