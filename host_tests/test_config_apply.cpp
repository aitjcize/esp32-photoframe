// Applying a config object (config_apply.c): POST /api/config from the
// device's own API and the image server's config push (X-Config-Payload).
// Runs against the real config_manager on the in-memory NVS, with the
// modules it drives (WiFi, mDNS, certificate pinning, timers) faked and
// recorded, so each test checks the resulting settings and side effects.

#include <gtest/gtest.h>

#include <cstdlib>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "cJSON.h"
#include "cert_pin.h"
#include "config.h"
#include "config_manager.h"
#include "debug_log.h"
#include "display_manager.h"
#include "http_auth.h"
#include "mdns_service.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "utils.h"
#include "wifi_manager.h"

extern bool test_storage_persistent;
}

// --- fakes of the modules apply_config_from_json drives ----------------------

namespace
{

struct Calls {
    int mdns_hostname = 0;
    int wifi_hostname = 0;
    std::vector<std::pair<std::string, std::string>> wifi_connects;
    std::deque<esp_err_t> wifi_results;
    std::vector<std::string> forced_tasks;
    int periodic_checks = 0;
    int paint_inits = 0;
    int rotate_timer_resets = 0;
    std::vector<std::string> pinned_urls;
    esp_err_t pin_result = ESP_OK;
    std::string pin_error;
    int pin_clears = 0;
    int limiter_resets = 0;
    std::vector<bool> debug_log;
};

Calls g;

}  // namespace

extern "C" {

esp_err_t mdns_service_update_hostname(void)
{
    g.mdns_hostname++;
    return ESP_OK;
}

esp_err_t wifi_manager_update_hostname(void)
{
    g.wifi_hostname++;
    return ESP_OK;
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    g.wifi_connects.emplace_back(ssid, password);
    if (g.wifi_results.empty()) {
        return ESP_OK;
    }
    esp_err_t r = g.wifi_results.front();
    g.wifi_results.pop_front();
    return r;
}

esp_err_t periodic_tasks_force_run(const char *task_name)
{
    g.forced_tasks.push_back(task_name);
    return ESP_OK;
}

esp_err_t periodic_tasks_check_and_run(void)
{
    g.periodic_checks++;
    return ESP_OK;
}

void display_manager_initialize_paint(void)
{
    g.paint_inits++;
}

void power_manager_reset_rotate_timer(void)
{
    g.rotate_timer_resets++;
}

void power_manager_set_deep_sleep_enabled(bool enabled)
{
    config_manager_set_deep_sleep_enabled(enabled);
}

esp_err_t cert_pin_fetch_and_store(const char *url, char *err_out, size_t err_out_len)
{
    g.pinned_urls.push_back(url);
    if (g.pin_result != ESP_OK) {
        snprintf(err_out, err_out_len, "%s", g.pin_error.c_str());
    }
    return g.pin_result;
}

void cert_pin_clear(void)
{
    g.pin_clears++;
}

void http_auth_limiter_reset(void)
{
    g.limiter_resets++;
}

void debug_log_set_enabled(bool enabled)
{
    g.debug_log.push_back(enabled);
}

}  // extern "C"

namespace
{

const std::string NS = NVS_NAMESPACE;

class ConfigApplyTest : public ::testing::Test
{
   protected:
    void SetUp() override
    {
        g = Calls();
        fake_nvs_reset();
        fake_nvs_put_str(NS, "unrelated", "x");
        test_storage_persistent = true;
        ASSERT_EQ(config_manager_init(), ESP_OK);
        // Known starting values for what the tests change
        config_manager_set_device_name("Frame");
        config_manager_set_wifi_ssid("HomeNet");
        config_manager_set_wifi_password("homepass");
        config_manager_set_image_url("http://srv/image");
        config_manager_set_ip_mode(IP_MODE_DHCP);
        config_manager_set_static_ip("");
        config_manager_set_static_netmask("");
        config_manager_set_static_gateway("");
        config_manager_set_dns_server("");
        config_manager_set_http_password("");
        config_manager_set_display_rotation_deg(0);
        config_manager_set_low_battery_threshold(10);
        // Live values init leaves alone when nothing is stored: without these
        // a test that turned them on would leak into the next one
        config_manager_set_auto_rotate(false);
        const char *rules[] = {"0 * *"};
        config_manager_set_cron_rules(rules, 1);
        utils_consume_config_error();
        utils_consume_cert_pin_error();
        g = Calls();
    }

    esp_err_t Apply(const char *json, bool from_remote = false)
    {
        cJSON *root = cJSON_Parse(json);
        EXPECT_NE(root, nullptr) << json;
        esp_err_t err = apply_config_from_json(root, from_remote);
        cJSON_Delete(root);
        return err;
    }

    std::string ConfigError()
    {
        return utils_consume_config_error();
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

TEST_F(ConfigApplyTest, EmptyObjectChangesNothing)
{
    EXPECT_EQ(Apply("{}"), ESP_OK);
    EXPECT_STREQ(config_manager_get_device_name(), "Frame");
    EXPECT_EQ(ConfigError(), "");
    EXPECT_TRUE(g.wifi_connects.empty());
}

TEST_F(ConfigApplyTest, DeviceNameChangeUpdatesHostnames)
{
    EXPECT_EQ(Apply(R"({"device_name":"Kitchen"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_device_name(), "Kitchen");
    EXPECT_EQ(g.mdns_hostname, 1);
    EXPECT_EQ(g.wifi_hostname, 1);

    // The same name again: nothing to announce
    EXPECT_EQ(Apply(R"({"device_name":"Kitchen"})"), ESP_OK);
    EXPECT_EQ(g.mdns_hostname, 1);
}

TEST_F(ConfigApplyTest, WrongTypesAreIgnored)
{
    EXPECT_EQ(Apply(R"({"device_name":5,"auto_rotate":"yes","display_rotation_deg":"180",
                        "low_battery_threshold":"20"})"),
              ESP_OK);
    EXPECT_STREQ(config_manager_get_device_name(), "Frame");
    EXPECT_FALSE(config_manager_get_auto_rotate());
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 0);
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 10);
}

TEST_F(ConfigApplyTest, TimezoneIsValidatedAndActivated)
{
    EXPECT_EQ(Apply(R"({"timezone":"CET-1CEST,M3.5.0,M10.5.0/3"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_timezone(), "CET-1CEST,M3.5.0,M10.5.0/3");
    EXPECT_STREQ(getenv("TZ"), "CET-1CEST,M3.5.0,M10.5.0/3");

    struct Case {
        std::string tz;
        const char *error;
    } cases[] = {
        {"", "Time zone must not be empty"},
        {"UTC\t0", "Time zone must be printable ASCII"},
        {"UTC\xC3\xA9", "Time zone must be printable ASCII"},
        {std::string(TIMEZONE_MAX_LEN, 'Z'), "Time zone is too long (max 63 characters)"},
    };
    for (const Case &c : cases) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "timezone", c.tz.c_str());
        EXPECT_EQ(apply_config_from_json(root, false), ESP_FAIL);
        cJSON_Delete(root);
        EXPECT_EQ(ConfigError(), c.error);
        EXPECT_STREQ(config_manager_get_timezone(), "CET-1CEST,M3.5.0,M10.5.0/3");
    }
}

TEST_F(ConfigApplyTest, NtpServerChangeForcesATimeSync)
{
    EXPECT_EQ(Apply(R"({"ntp_server":"time.lan"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_ntp_server(), "time.lan");
    EXPECT_EQ(g.forced_tasks, std::vector<std::string>{SNTP_TASK_NAME});
    EXPECT_EQ(g.periodic_checks, 1);
}

// Static addresses arrive on their own or together; a switch to static mode
// checks the effective set and is refused unless all three are usable
TEST_F(ConfigApplyTest, StaticIpNeedsAllThreeValidAddresses)
{
    EXPECT_EQ(Apply(R"({"ip_mode":"static"})"), ESP_FAIL);
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_DHCP);
    EXPECT_EQ(ConfigError(), "Invalid static gateway");  // the last message wins

    EXPECT_EQ(Apply(R"({"static_ip":"192.168.1.50","static_netmask":"255.255.255.0",
                        "static_gateway":"192.168.1.1","ip_mode":"static"})"),
              ESP_OK);
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_STATIC);
    EXPECT_STREQ(config_manager_get_static_gateway(), "192.168.1.1");

    // Already static: a single address can be edited on its own
    EXPECT_EQ(Apply(R"({"static_ip":"192.168.1.60"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_static_ip(), "192.168.1.60");

    EXPECT_EQ(Apply(R"({"ip_mode":"dhcp"})"), ESP_OK);
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_DHCP);
}

TEST_F(ConfigApplyTest, InvalidAddressesAreRejectedOthersStillApply)
{
    struct Case {
        const char *json;
        const char *error;
    } cases[] = {
        {R"({"static_ip":"192.168.1.256","device_name":"Next"})", "Invalid static IP address"},
        {R"({"static_netmask":"255.255.255"})", "Invalid static netmask"},
        {R"({"static_gateway":"gateway"})", "Invalid static gateway"},
        {R"({"dns_server":"1.1.1.1.1"})", "Invalid DNS server address"},
    };
    for (const Case &c : cases) {
        EXPECT_EQ(Apply(c.json), ESP_FAIL) << c.json;
        EXPECT_EQ(ConfigError(), c.error) << c.json;
    }
    EXPECT_STREQ(config_manager_get_static_ip(), "");
    EXPECT_STREQ(config_manager_get_dns_server(), "");
    // The independent field in the same request still applied
    EXPECT_STREQ(config_manager_get_device_name(), "Next");
}

// Remote sync mirrors back blank static fields on a DHCP device
TEST_F(ConfigApplyTest, EmptyAddressesClearTheSetting)
{
    EXPECT_EQ(Apply(R"({"dns_server":"9.9.9.9","static_ip":"10.0.0.2"})"), ESP_OK);
    EXPECT_EQ(Apply(R"({"dns_server":"","static_ip":"","static_netmask":"",
                        "static_gateway":""})"),
              ESP_OK);
    EXPECT_STREQ(config_manager_get_dns_server(), "");
    EXPECT_STREQ(config_manager_get_static_ip(), "");
}

TEST_F(ConfigApplyTest, StaticModeFailureNamesEachBadAddress)
{
    EXPECT_EQ(Apply(R"({"static_ip":"10.0.0.2","static_netmask":"255.0.0.0","ip_mode":"static"})"),
              ESP_FAIL);
    EXPECT_EQ(ConfigError(), "Invalid static gateway");
    EXPECT_EQ(Apply(R"({"static_gateway":"10.0.0.1","static_ip":"","ip_mode":"static"})"),
              ESP_FAIL);
    EXPECT_EQ(ConfigError(), "Invalid static IP address");
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_DHCP);
}

// New WiFi credentials are tried before they are saved
TEST_F(ConfigApplyTest, WifiChangeIsSavedOnlyAfterConnecting)
{
    EXPECT_EQ(Apply(R"({"wifi_ssid":"NewNet","wifi_password":"newpass"})"), ESP_OK);
    ASSERT_EQ(g.wifi_connects.size(), 1u);
    EXPECT_EQ(g.wifi_connects[0], std::make_pair(std::string("NewNet"), std::string("newpass")));
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "NewNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "newpass");
}

TEST_F(ConfigApplyTest, FailedWifiChangeReconnectsToTheOldNetwork)
{
    g.wifi_results = {ESP_ERR_TIMEOUT, ESP_OK};
    EXPECT_EQ(Apply(R"({"wifi_ssid":"BadNet","wifi_password":"wrong"})"), ESP_FAIL);
    ASSERT_EQ(g.wifi_connects.size(), 2u);
    EXPECT_EQ(g.wifi_connects[1], std::make_pair(std::string("HomeNet"), std::string("homepass")));
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "HomeNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "homepass");
    EXPECT_EQ(ConfigError(), "Failed to connect to WiFi network. Please check SSID and password.");
}

TEST_F(ConfigApplyTest, WifiSsidAloneKeepsTheStoredPassword)
{
    // Same SSID and no password: nothing to test
    EXPECT_EQ(Apply(R"({"wifi_ssid":"HomeNet","wifi_password":""})"), ESP_OK);
    EXPECT_TRUE(g.wifi_connects.empty());

    EXPECT_EQ(Apply(R"({"wifi_ssid":"OtherNet"})"), ESP_OK);
    ASSERT_EQ(g.wifi_connects.size(), 1u);
    EXPECT_EQ(g.wifi_connects[0].second, "homepass");
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "OtherNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "homepass");

    // A new password on the same network is tested too
    EXPECT_EQ(Apply(R"({"wifi_ssid":"OtherNet","wifi_password":"rotated"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_wifi_password(), "rotated");
}

// A hotspot frame joins no network from the settings form: it would drop the
// hotspot the request came over (#90)
TEST_F(ConfigApplyTest, HotspotFrameIgnoresAWifiChange)
{
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
    EXPECT_EQ(Apply(R"({"wifi_ssid":"NewNet","wifi_password":"newpass"})"), ESP_OK);
    EXPECT_TRUE(g.wifi_connects.empty());
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "HomeNet");
    EXPECT_STREQ(config_manager_get_wifi_password(), "homepass");
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);
}

TEST_F(ConfigApplyTest, DisplaySettings)
{
    EXPECT_EQ(Apply(R"({"display_orientation":"portrait","display_rotation_deg":180})"), ESP_OK);
    EXPECT_EQ(config_manager_get_display_orientation(), DISPLAY_ORIENTATION_PORTRAIT);
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 180);
    EXPECT_EQ(g.paint_inits, 1);

    // Anything but "portrait" is landscape
    EXPECT_EQ(Apply(R"({"display_orientation":"sideways"})"), ESP_OK);
    EXPECT_EQ(config_manager_get_display_orientation(), DISPLAY_ORIENTATION_LANDSCAPE);
}

TEST_F(ConfigApplyTest, OnlyHalfTurnRotationsAreAccepted)
{
    for (int deg : {90, 270, 45, -180}) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddNumberToObject(root, "display_rotation_deg", deg);
        EXPECT_EQ(apply_config_from_json(root, false), ESP_FAIL) << deg;
        cJSON_Delete(root);
        EXPECT_EQ(ConfigError(), "Display rotation must be 0 or 180 degrees");
    }
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 0);
    EXPECT_EQ(g.paint_inits, 0);
}

TEST_F(ConfigApplyTest, AutoRotateAndScheduleResetTheRotationTimer)
{
    EXPECT_EQ(Apply(R"({"auto_rotate":true,"rotate_cron":["0 8 *","30 18 1-5"]})"), ESP_OK);
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "30 18 1-5"}));
    EXPECT_EQ(g.rotate_timer_resets, 2);
}

// Every rule is checked before any is applied
TEST_F(ConfigApplyTest, BadScheduleLeavesTheOldOneInPlace)
{
    std::string too_many = "[";
    for (int i = 0; i <= MAX_CRON_RULES; i++) {
        too_many += std::string(i ? "," : "") + "\"0 1 *\"";
    }
    too_many += "]";
    struct Case {
        std::string rules;
        std::string error;
    } cases[] = {
        {"[]", "Schedule must contain at least one rule"},
        {too_many, "Too many schedule rules (max 7)"},
        {R"(["0 8 *", 5])", "Schedule rule must be a string"},
        {R"(["0 8 *", "nonsense"])", "Invalid cron expression: nonsense"},
        {"[\"" + std::string(CRON_RULE_MAX_LEN, '1') + "\"]", "Cron expression too long"},
    };
    for (const Case &c : cases) {
        std::string json = R"({"rotate_cron":)" + c.rules + "}";
        EXPECT_EQ(Apply(json.c_str()), ESP_FAIL) << json;
        EXPECT_EQ(ConfigError(), c.error) << json;
        EXPECT_EQ(CronRules(), std::vector<std::string>{"0 * *"});
    }
    EXPECT_EQ(g.rotate_timer_resets, 0);
}

TEST_F(ConfigApplyTest, LegacyIntervalOnlyWithoutCronArray)
{
    EXPECT_EQ(Apply(R"({"rotate_interval":7200})"), ESP_OK);
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 */2 *"});
    // A cron array wins over the interval sent next to it
    EXPECT_EQ(Apply(R"({"rotate_interval":3600,"rotate_cron":["15 * *"]})"), ESP_OK);
    EXPECT_EQ(CronRules(), std::vector<std::string>{"15 * *"});
}

TEST_F(ConfigApplyTest, RotationModesAndAliases)
{
    struct Case {
        const char *mode;
        rotation_mode_t expected;
    } cases[] = {
        {"url", ROTATION_MODE_URL},          {"storage", ROTATION_MODE_STORAGE},
        {"sdcard", ROTATION_MODE_STORAGE},   {"url", ROTATION_MODE_URL},
        {"anything", ROTATION_MODE_STORAGE},
    };
    for (const Case &c : cases) {
        std::string json = std::string(R"({"rotation_mode":")") + c.mode + "\"}";
        EXPECT_EQ(Apply(json.c_str()), ESP_OK);
        EXPECT_EQ(config_manager_get_rotation_mode(), c.expected) << c.mode;
    }
    EXPECT_EQ(Apply(R"({"sd_rotation_mode":"sequential"})"), ESP_OK);
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_SEQUENTIAL);
    EXPECT_EQ(Apply(R"({"sd_rotation_mode":"shuffle"})"), ESP_OK);
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_RANDOM);
}

// An https image URL is pinned before it is accepted
TEST_F(ConfigApplyTest, HttpsImageUrlIsPinnedFirst)
{
    EXPECT_EQ(Apply(R"({"image_url":"https://srv:9607/image"})"), ESP_OK);
    EXPECT_EQ(g.pinned_urls, std::vector<std::string>{"https://srv:9607/image"});
    EXPECT_STREQ(config_manager_get_image_url(), "https://srv:9607/image");

    // Unchanged: no new pin
    EXPECT_EQ(Apply(R"({"image_url":"https://srv:9607/image"})"), ESP_OK);
    EXPECT_EQ(g.pinned_urls.size(), 1u);
}

TEST_F(ConfigApplyTest, FailedPinRejectsTheUrl)
{
    g.pin_result = ESP_FAIL;
    g.pin_error = "certificate expired";
    EXPECT_EQ(Apply(R"({"image_url":"https://bad/image"})"), ESP_FAIL);
    EXPECT_STREQ(config_manager_get_image_url(), "http://srv/image");
    EXPECT_STREQ(utils_consume_cert_pin_error(), "certificate expired");
    EXPECT_STREQ(utils_consume_cert_pin_error(), "");  // consumed
}

TEST_F(ConfigApplyTest, LeavingHttpsDropsThePin)
{
    EXPECT_EQ(Apply(R"({"image_url":"https://srv/image"})"), ESP_OK);
    EXPECT_EQ(Apply(R"({"image_url":"http://srv/image"})"), ESP_OK);
    EXPECT_EQ(g.pin_clears, 1);
    EXPECT_STREQ(config_manager_get_image_url(), "http://srv/image");
    // http -> http needs no pin work
    EXPECT_EQ(Apply(R"({"image_url":"http://other/image"})"), ESP_OK);
    EXPECT_EQ(g.pin_clears, 1);
    EXPECT_EQ(g.pinned_urls.size(), 1u);
}

TEST_F(ConfigApplyTest, DevicePasswordFromTheOwner)
{
    EXPECT_EQ(Apply(R"({"http_password":"letmein"})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_http_password(), "letmein");
    EXPECT_EQ(g.limiter_resets, 1);

    std::string json = R"({"http_password":")" + std::string(HTTP_PASSWORD_MAX_LEN, 'p') + "\"}";
    EXPECT_EQ(Apply(json.c_str()), ESP_FAIL);
    EXPECT_EQ(ConfigError(), "Device password is too long (max 63 bytes)");
    EXPECT_STREQ(config_manager_get_http_password(), "letmein");

    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_EQ(Apply(R"({"http_password":"other"})"), ESP_FAIL);
    EXPECT_EQ(ConfigError(), "Failed to save the device password");
    fake_nvs_fail_commit(ESP_OK);
    EXPECT_EQ(g.limiter_resets, 1);

    EXPECT_EQ(Apply(R"({"http_password":""})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_http_password(), "");
}

// The image server's push sets what that server manages and nothing the
// owner has to decide on the frame itself
TEST_F(ConfigApplyTest, ServerPushCannotTouchOwnerOnlySettings)
{
    EXPECT_EQ(Apply(R"({
        "wifi_ssid":"Evil","wifi_password":"x","ip_mode":"static","static_ip":"6.6.6.6",
        "static_netmask":"255.0.0.0","static_gateway":"6.6.6.1","dns_server":"6.6.6.6",
        "ntp_server":"evil.ntp","ha_url":"http://evil","http_password":"lockout",
        "device_name":"Pushed","rotate_cron":["0 6 *"]
    })",
                    true),
              ESP_OK);
    EXPECT_TRUE(g.wifi_connects.empty());
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "HomeNet");
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_DHCP);
    EXPECT_STREQ(config_manager_get_static_ip(), "");
    EXPECT_STREQ(config_manager_get_dns_server(), "");
    EXPECT_STRNE(config_manager_get_ntp_server(), "evil.ntp");
    EXPECT_STRNE(config_manager_get_ha_url(), "http://evil");
    EXPECT_STREQ(config_manager_get_http_password(), "");
    EXPECT_TRUE(g.forced_tasks.empty());
    // What the server manages still applies
    EXPECT_STREQ(config_manager_get_device_name(), "Pushed");
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 6 *"});
}

// Key matching is case-insensitive, so case doesn't get around the filter
TEST_F(ConfigApplyTest, ServerPushFilterIgnoresKeyCase)
{
    EXPECT_EQ(Apply(R"({"WIFI_SSID":"Evil","Dns_Server":"6.6.6.6"})", true), ESP_OK);
    EXPECT_TRUE(g.wifi_connects.empty());
    EXPECT_STREQ(config_manager_get_dns_server(), "");
}

TEST_F(ConfigApplyTest, OwnerCanSetWhatTheServerCannot)
{
    EXPECT_EQ(Apply(R"({"ha_url":"http://ha:8123/","ntp_server":"ntp.lan"})", false), ESP_OK);
    EXPECT_STREQ(config_manager_get_ha_url(), "http://ha:8123");
    EXPECT_STREQ(config_manager_get_ntp_server(), "ntp.lan");
}

TEST_F(ConfigApplyTest, RemainingStringAndBoolSettings)
{
    EXPECT_EQ(Apply(R"({
        "access_token":"tok","http_header_key":"X-Api","http_header_value":"v",
        "save_downloaded_images":true,"openai_api_key":"sk","google_api_key":"gk",
        "deep_sleep_enabled":false,"low_battery_indicator":false,
        "low_battery_threshold":35,"debug_log_enabled":true,"auto_update":true
    })"),
              ESP_OK);
    EXPECT_STREQ(config_manager_get_access_token(), "tok");
    EXPECT_STREQ(config_manager_get_http_header_key(), "X-Api");
    EXPECT_STREQ(config_manager_get_http_header_value(), "v");
    EXPECT_TRUE(config_manager_get_save_downloaded_images());
    EXPECT_STREQ(config_manager_get_openai_api_key(), "sk");
    EXPECT_STREQ(config_manager_get_google_api_key(), "gk");
    EXPECT_FALSE(config_manager_get_deep_sleep_enabled());
    EXPECT_FALSE(config_manager_get_low_battery_indicator());
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 35);
    EXPECT_EQ(g.debug_log, std::vector<bool>{true});
    EXPECT_TRUE(config_manager_get_auto_update());
}

TEST_F(ConfigApplyTest, BatteryThresholdOutOfRangeIsRejected)
{
    for (int pct : {LOW_BATTERY_THRESHOLD_MIN - 1, LOW_BATTERY_THRESHOLD_MAX + 1}) {
        cJSON *root = cJSON_CreateObject();
        cJSON_AddNumberToObject(root, "low_battery_threshold", pct);
        EXPECT_EQ(apply_config_from_json(root, false), ESP_FAIL);
        cJSON_Delete(root);
        EXPECT_EQ(ConfigError(), "Low battery threshold must be between 5 and 50 percent");
    }
    EXPECT_EQ(config_manager_get_low_battery_threshold(), 10);
}

// --- the error slots the HTTP handler reports from -----------------------------

TEST(ConfigErrorSlots, ConsumeReturnsTheLastMessageOnce)
{
    utils_set_config_error("first");
    utils_set_config_error("second");
    EXPECT_STREQ(utils_consume_config_error(), "second");
    EXPECT_STREQ(utils_consume_config_error(), "");
    utils_set_config_error("x");
    utils_set_config_error(nullptr);
    EXPECT_STREQ(utils_consume_config_error(), "");

    std::string long_msg(400, 'm');
    utils_set_cert_pin_error(long_msg.c_str());
    EXPECT_EQ(std::string(utils_consume_cert_pin_error()), std::string(255, 'm'));
    utils_set_cert_pin_error("y");
    utils_set_cert_pin_error(nullptr);
    EXPECT_STREQ(utils_consume_cert_pin_error(), "");
}

}  // namespace
