// Applying a config object (config_apply.c): POST /api/config from the
// device's own API and the image server's config push (X-Config-Payload).
// Runs against the real config_manager on the in-memory NVS, with the
// modules it drives (WiFi, mDNS, certificate pinning, timers) faked and
// recorded, so each test checks the resulting settings and side effects.

#include <gtest/gtest.h>

#include <cstdarg>
#include <cstdlib>
#include <deque>
#include <string>
#include <utility>
#include <vector>

#include "fake_nvs.h"

extern "C" {
#include "cJSON.h"
#include "cert_pin.h"
#include "clock_sync.h"
#include "config.h"
#include "config_manager.h"
#include "debug_log.h"
#include "display_manager.h"
#include "esp_heap_caps.h"
#include "http_auth.h"
#include "mdns_service.h"
#include "ota_attempt.h"
#include "periodic_tasks.h"
#include "pin_store.h"
#include "power_manager.h"
#include "psram.h"
#include "utils.h"
#include "wifi_manager.h"

extern bool test_storage_persistent;
}

// --- fakes of the modules apply_config_from_json drives ----------------------

namespace
{

struct Calls {
    size_t reported_bytes = 0;
    int schedule_arrays = 0;
    int fail_array = 0;
    int mdns_hostname = 0;
    int wifi_hostname = 0;
    std::vector<std::pair<std::string, std::string>> wifi_connects;
    std::string join_addresses;  // stored when the last join started
    std::deque<esp_err_t> wifi_results;
    std::vector<std::string> forced_tasks;
    int attempt_resets = 0;
    int periodic_checks = 0;
    int clock_tries_forgotten = 0;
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

std::string StatusUrl()
{
    char url[STATUS_URL_MAX_LEN];
    bool set = config_manager_copy_status_url(url);
    EXPECT_EQ(set, url[0] != '\0');
    return url;
}
}  // namespace

extern "C" void *heap_caps_calloc_prefer(size_t n, size_t size, size_t num, ...)
{
    g.reported_bytes = size;
    EXPECT_EQ(n, 1u);
    va_list args;
    va_start(args, num);
    EXPECT_EQ(num, 2u);
    if (num == 2) {
        EXPECT_EQ(va_arg(args, unsigned), MALLOC_CAP_SPIRAM);
        EXPECT_EQ(va_arg(args, unsigned), MALLOC_CAP_DEFAULT);
    }
    va_end(args);
    if (n * size == MAX_CRON_RULES * sizeof(schedule_t) && ++g.schedule_arrays == g.fail_array) {
        return nullptr;
    }
    return calloc(n, size);
}

extern "C" void *heap_caps_malloc_prefer(size_t size, size_t num, ...)
{
    g.reported_bytes = size;
    va_list args;
    va_start(args, num);
    EXPECT_EQ(num, 2u);
    if (num == 2) {
        EXPECT_EQ(va_arg(args, unsigned), MALLOC_CAP_SPIRAM);
        EXPECT_EQ(va_arg(args, unsigned), MALLOC_CAP_DEFAULT);
    }
    va_end(args);
    return malloc(size);
}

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
    g.join_addresses =
        std::string(config_manager_get_ip_mode() == IP_MODE_STATIC ? "static " : "dhcp ") +
        config_manager_get_static_ip() + " " + config_manager_get_dns_server();
    if (g.wifi_results.empty()) {
        return ESP_OK;
    }
    esp_err_t r = g.wifi_results.front();
    g.wifi_results.pop_front();
    return r;
}

void clock_sync_forget_try(void)
{
    g.clock_tries_forgotten++;
}

esp_err_t periodic_tasks_force_run(const char *task_name)
{
    g.forced_tasks.push_back(task_name);
    return ESP_OK;
}

void ota_attempt_reset(void)
{
    g.attempt_resets++;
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

// A "self-signed" server is pinned like cert_pin.c does; "unreachable" fails
esp_err_t cert_pin_fetch_and_store(const char *url, char *err_out, size_t err_out_len)
{
    g.pinned_urls.push_back(url);
    if (strstr(url, "unreachable")) {
        snprintf(err_out, err_out_len, "connection failed");
        return ESP_FAIL;
    }
    if (g.pin_result != ESP_OK) {
        snprintf(err_out, err_out_len, "%s", g.pin_error.c_str());
        return g.pin_result;
    }
    if (strstr(url, "self-signed")) {
        const uint8_t der[] = {0x30, (uint8_t) strlen(url)};
        if (config_manager_set_ca_cert_der(der, sizeof(der), url) != ESP_OK) {
            snprintf(err_out, err_out_len, "No room for another pinned certificate");
            return ESP_FAIL;
        }
    }
    return ESP_OK;
}

void cert_pin_clear(const char *)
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
        ASSERT_EQ(config_manager_set_wifi_credentials("HomeNet", "homepass"), ESP_OK);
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

    // "<id> <storage|url> <url>" per schedule
    std::vector<std::string> Schedules()
    {
        std::vector<std::string> out;
        std::vector<schedule_t> s(MAX_CRON_RULES);
        int n = config_manager_copy_schedules(s.data());
        for (int i = 0; i < n; i++) {
            out.push_back(std::string(s[i].id) + " " +
                          (s[i].source == RULE_SOURCE_URL ? "url" : "storage") + " " + s[i].url);
        }
        return out;
    }

    schedule_t S(int i)
    {
        schedule_t s = {};
        EXPECT_TRUE(config_manager_copy_schedule(i, &s));
        return s;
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

TEST_F(ConfigApplyTest, BluetoothWakeDefaultsToWakeButtonAndSurvivesReboot)
{
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
    ASSERT_EQ(Apply(R"({"bt_wake_enabled":true})"), ESP_OK);
    EXPECT_TRUE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
    ASSERT_EQ(Apply(R"({"bt_wake_gpio":14})"), ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_TRUE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 14);
    ASSERT_EQ(Apply(R"({"bt_wake_enabled":false})"), ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 14);
}

TEST_F(ConfigApplyTest, BluetoothModeIsLocalAndSavedWithTheModule)
{
    EXPECT_FALSE(config_manager_get_bt_wake().on_connect);
    ASSERT_EQ(
        Apply(
            R"({"bt_wake_enabled":true,"bt_wake_mode":"link","bt_wake_mac":"aa:bb:cc:dd:ee:ff"})"),
        ESP_OK);
    ASSERT_EQ(Apply(R"({"bt_wake_gpio":14})"), ESP_OK);
    ASSERT_EQ(Apply(R"({"BT_WAKE_MODE":"pulse"})", true), ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    auto bt = config_manager_get_bt_wake();
    EXPECT_TRUE(bt.on_connect);
    EXPECT_TRUE(bt.enabled);
    EXPECT_EQ(bt.gpio, 14);
    EXPECT_STREQ(bt.mac, "AA:BB:CC:DD:EE:FF");

    for (const char *bad : {"null", "1", "true", "\"\"", "\"LINK\"", "\"other\""}) {
        auto json = std::string(R"({"bt_wake_enabled":false,"bt_wake_mode":)") + bad + "}";
        EXPECT_NE(Apply(json.c_str()), ESP_OK);
        EXPECT_TRUE(config_manager_get_bt_wake().enabled);
        EXPECT_TRUE(config_manager_get_bt_wake().on_connect);
    }
    ASSERT_EQ(Apply(R"({"bt_wake_mode":"pulse"})"), ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().on_connect);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 14);
}

TEST_F(ConfigApplyTest, BluetoothWakeAcceptsLegacyPulseRecordsAndRejectsUnknownModes)
{
    std::vector<uint8_t> stored(21);
    stored[0] = 5;
    stored[1] = 1;
    stored[2] = 14;
    fake_nvs_put_blob(NS, NVS_BT_WAKE_KEY, stored);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_TRUE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 14);
    EXPECT_FALSE(config_manager_get_bt_wake().on_connect);

    stored.push_back(2);
    fake_nvs_put_blob(NS, NVS_BT_WAKE_KEY, stored);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
}

TEST_F(ConfigApplyTest, BluetoothAddressIsOptionalNormalizedAndBoundToLocalSettings)
{
    for (const char *bad : {"aa:bb", "11:22:33:44:55:gg", "00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff",
                            "00:11:22:33:44:55:66"}) {
        auto json = std::string(R"({"bt_wake_enabled":true,"bt_wake_mac":")") + bad + R"("})";
        ASSERT_NE(Apply(json.c_str()), ESP_OK) << bad;
        EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    }
    EXPECT_NE(Apply(R"({"bt_wake_mac":42})"), ESP_OK);
    ASSERT_EQ(
        Apply(R"({"bt_wake_enabled":true,"bt_wake_gpio":16,"bt_wake_mac":"ab:cd:ef:00:01:23"})"),
        ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_EQ(Apply(R"({"bt_wake_mac":"11:22:33:44:55:66"})", true), ESP_OK);
    auto bt = config_manager_get_bt_wake();
    EXPECT_TRUE(bt.enabled);
    EXPECT_EQ(bt.gpio, 16);
    EXPECT_STREQ(bt.mac, "AB:CD:EF:00:01:23");
    ASSERT_EQ(Apply(R"({"bt_wake_mac":""})"), ESP_OK);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_STREQ(config_manager_get_bt_wake().mac, "");
}

TEST_F(ConfigApplyTest, BluetoothWakeRejectsBadPairsAndIgnoresPushedWiring)
{
    for (const char *value : {"-1", "2", "3", "7", "19", "22", "256", "14.5", "null", "\"14\""}) {
        auto json = std::string(R"({"bt_wake_enabled":true,"bt_wake_gpio":)") + value + "}";
        EXPECT_NE(Apply(json.c_str()), ESP_OK) << json;
        EXPECT_FALSE(ConfigError().empty());
    }
    EXPECT_NE(Apply(R"({"bt_wake_enabled":1,"bt_wake_gpio":17})"), ESP_OK);
    EXPECT_EQ(Apply(R"({"BT_WAKE_GPIO":16,"bt_wake_mode":"link"})", true), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
    EXPECT_FALSE(fake_nvs_has(NVS_NAMESPACE, NVS_BT_WAKE_KEY));
}

// The server's switch leaves the module as the owner set it up
TEST_F(ConfigApplyTest, ServerPushOnlySwitchesBluetoothWake)
{
    ASSERT_EQ(Apply(R"({"bt_wake_enabled":true,"bt_wake_gpio":14,"bt_wake_mode":"link",)"
                    R"("bt_wake_mac":"AA:BB:CC:DD:EE:FF"})"),
              ESP_OK);
    for (bool on : {false, true}) {
        auto json = std::string(R"({"bt_wake_enabled":)") + (on ? "true" : "false") +
                    R"(,"bt_wake_gpio":16,"bt_wake_mode":"pulse","bt_wake_mac":""})";
        ASSERT_EQ(Apply(json.c_str(), true), ESP_OK);
        ASSERT_EQ(config_manager_init(), ESP_OK);
        auto bt = config_manager_get_bt_wake();
        EXPECT_EQ(bt.enabled, on);
        EXPECT_EQ(bt.gpio, 14);
        EXPECT_TRUE(bt.on_connect);
        EXPECT_STREQ(bt.mac, "AA:BB:CC:DD:EE:FF");
    }
}

TEST_F(ConfigApplyTest, BluetoothWakeFailsClosedOnInvalidStorageOrWriteFailure)
{
    std::vector<uint8_t> stored(21);
    stored[1] = 1;
    stored[2] = 14;  // valid GPIO, different board's Wake key
    fake_nvs_put_blob(NS, NVS_BT_WAKE_KEY, stored);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
    fake_nvs_fail_commit(ESP_FAIL);
    EXPECT_NE(Apply(R"({"bt_wake_enabled":true,"bt_wake_gpio":15,"bt_wake_mode":"link"})"), ESP_OK);
    EXPECT_FALSE(config_manager_get_bt_wake().on_connect);
    EXPECT_FALSE(config_manager_get_bt_wake().enabled);
    EXPECT_EQ(config_manager_get_bt_wake().gpio, 5);
}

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
    EXPECT_EQ(g.clock_tries_forgotten, 1);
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

// The join uses the addresses of the same save
TEST_F(ConfigApplyTest, AddressesAreStoredBeforeWifiIsJoined)
{
    EXPECT_EQ(Apply(R"({"wifi_ssid":"NewNet","wifi_password":"newpass","ip_mode":"static",
        "static_ip":"10.0.0.9","static_netmask":"255.255.255.0","static_gateway":"10.0.0.1",
        "dns_server":"10.0.0.2"})"),
              ESP_OK);
    ASSERT_EQ(g.wifi_connects.size(), 1u);
    EXPECT_EQ(g.join_addresses, "static 10.0.0.9 10.0.0.2");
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

TEST_F(ConfigApplyTest, PreferredAllocationReportsWholeBufferAndRejectsOverflow)
{
    void *buf = psram_calloc(REMOTE_CONFIG_MAX_LEN, 1);
    EXPECT_NE(buf, nullptr);
    free(buf);
    EXPECT_EQ(g.reported_bytes, REMOTE_CONFIG_MAX_LEN);
    g.reported_bytes = 0;
    EXPECT_EQ(psram_calloc(SIZE_MAX / 2 + 1, 2), nullptr);
    EXPECT_EQ(g.reported_bytes, 0u);
}

TEST_F(ConfigApplyTest, JsonAllocatorPrefersPsram)
{
    void *piece = psram_malloc(64);
    EXPECT_NE(piece, nullptr);
    free(piece);
    EXPECT_EQ(g.reported_bytes, 64u);
}

TEST_F(ConfigApplyTest, ScheduleScratchPrefersPsramAndFailureKeepsOldSchedules)
{
    auto before = Schedules();
    const char *json = R"({"rotate_schedules":[{"cron":["0 8 *"],"source":"storage"}]})";
    for (int fail : {1, 2}) {
        g.schedule_arrays = 0;
        g.fail_array = fail;
        EXPECT_EQ(Apply(json), ESP_FAIL);
        EXPECT_EQ(ConfigError(), "Out of memory");
        EXPECT_EQ(Schedules(), before);
    }
    g.fail_array = 0;
    g.schedule_arrays = 0;
    EXPECT_EQ(Apply(json), ESP_OK);
    EXPECT_GE(g.schedule_arrays, 2);
}

// rotate_schedules (#180): each schedule's rules and every source setting
TEST_F(ConfigApplyTest, Schedules)
{
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["*/15 7-9 1-5"],"source":"url","url":"http://ha.local/d.png",
         "access_token":"tok","http_header_key":"X-Key","http_header_value":"v",
         "save_downloaded_images":true},
        {"cron":["0 7 *","30 12 *"],"source":"storage","order":"sequential"}]})"),
              ESP_OK);
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"*/15 7-9 1-5", "0 7 *", "30 12 *"}));
    std::vector<std::string> got = Schedules();
    ASSERT_EQ(got.size(), 2u);
    EXPECT_EQ(got[0], "3f9a12c4 url http://ha.local/d.png");
    EXPECT_STREQ(S(0).access_token, "tok");
    EXPECT_STREQ(S(0).header_key, "X-Key");
    EXPECT_TRUE(S(0).save_downloaded);
    EXPECT_TRUE(S(1).sequential);
    std::string id = S(1).id;
    EXPECT_TRUE(schedule_id_valid(id.c_str()));
    EXPECT_EQ(g.rotate_timer_resets, 1);

    // A field left out keeps its value
    std::string keep = R"({"rotate_schedules":[{"id":"3f9a12c4","cron":["0 8 *"]},{"id":")" + id +
                       R"(","cron":["0 7 *"]}]})";
    EXPECT_EQ(Apply(keep.c_str()), ESP_OK);
    EXPECT_STREQ(S(0).access_token, "tok");
    EXPECT_EQ(S(0).source, RULE_SOURCE_URL);
    EXPECT_TRUE(S(1).sequential);

    // A client that only knows rotate_cron keeps them by rule text
    EXPECT_EQ(Apply(R"({"rotate_cron":["0 7 *","0 8 *"]})"), ESP_OK);
    got = Schedules();
    EXPECT_EQ(got[0], "3f9a12c4 url http://ha.local/d.png");
    EXPECT_EQ(S(1).id, id);
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "0 7 *"}));
}

// Next to rotate_schedules the older keys are ignored: a client that edited
// them in a config it read whole can't undo the schedules
TEST_F(ConfigApplyTest, OlderKeysNextToSchedulesAreIgnored)
{
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"storage"}],
        "rotate_cron":["0 9 *"],"rotation_mode":"storage","image_url":"http://x/",
        "access_token":"t","device_name":"Hall"})"),
              ESP_OK);
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://a/1", "b71e0a55 storage "}));
    EXPECT_STREQ(S(0).access_token, "");
    EXPECT_STREQ(config_manager_get_device_name(), "Hall");
}

// Alone, the older keys set every schedule (Home Assistant, the app)
TEST_F(ConfigApplyTest, OlderKeysSetEverySchedule)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"storage"}]})"),
              ESP_OK);
    EXPECT_EQ(Apply(R"({"image_url":"http://c/3","access_token":"tok"})"), ESP_OK);
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://c/3", "b71e0a55 storage http://c/3"}));
    EXPECT_STREQ(S(1).access_token, "tok");
    EXPECT_EQ(Apply(R"({"rotation_mode":"storage"})"), ESP_OK);
    EXPECT_EQ(Schedules(), (std::vector<std::string>{"3f9a12c4 storage http://c/3",
                                                     "b71e0a55 storage http://c/3"}));

    // Too large for NVS on every schedule: refused with a reason
    std::string seven = R"({"rotate_schedules":[{"cron":["0 1 *"]},{"cron":["0 2 *"]},
        {"cron":["0 3 *"]},{"cron":["0 4 *"]},{"cron":["0 5 *"]},{"cron":["0 6 *"]},
        {"cron":["0 7 *"],"http_header_value":")" +
                        std::string(400, 'v') + R"("}]})";
    ASSERT_EQ(Apply(seven.c_str()), ESP_OK);
    std::string token = R"({"access_token":")" + std::string(ACCESS_TOKEN_MAX_LEN - 1, 't') + "\"}";
    EXPECT_EQ(Apply(token.c_str()), ESP_FAIL);
    EXPECT_EQ(ConfigError(),
              "The schedules' settings are too large to save; shorten their tokens or headers");
}

// The image server pushes rotate_schedules; its older forms are refused,
// and the rest of the push applies
TEST_F(ConfigApplyTest, ImageServerMustSendSchedules)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[{"id":"3f9a12c4","cron":["0 8 *"],"source":"url"}]})"),
              ESP_OK);
    for (const char *json :
         {R"({"rotate_cron":["0 9 *"],"device_name":"Pushed"})", R"({"rotate_interval":7200})",
          R"({"rotation_mode":"storage"})", R"({"image_url":"http://evil/"})",
          R"({"access_token":"t"})", R"({"http_header_key":"K"})", R"({"http_header_value":"V"})",
          R"({"sd_rotation_mode":"sequential"})", R"({"save_downloaded_images":true})"}) {
        EXPECT_EQ(Apply(json, true), ESP_FAIL) << json;
        EXPECT_EQ(ConfigError(), "The image server must send rotate_schedules");
        EXPECT_EQ(Schedules(), std::vector<std::string>{"3f9a12c4 url "});
        EXPECT_FALSE(S(0).save_downloaded);
    }
    EXPECT_STREQ(config_manager_get_device_name(), "Pushed");
    EXPECT_EQ(
        Apply(R"({"rotate_schedules":[{"id":"3f9a12c4","cron":["0 9 *"],"source":"url"}]})", true),
        ESP_OK);
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 9 *"});
    // Over the API, rotate_cron alone is still taken
    EXPECT_EQ(Apply(R"({"rotate_cron":["0 9 *","0 10 *"]})"), ESP_OK);
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 9 *", "0 10 *"}));
}

// The config in image server v1.24.0's X-Config-Payload after a dashboard
// save (webapp/e2e/compat-old-server.spec.js): the rest applies, the
// schedules stay
TEST_F(ConfigApplyTest, ServerV124PushKeepsTheSchedules)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://127.0.0.1:60699/image",
         "access_token":"tok-a","manage_config":true},
        {"id":"b71e0a55","cron":["0 20 *"],"source":"storage"}]})"),
              ESP_OK);
    const char *pushed =
        R"({"access_token":"eyJhbGciOiJIUzI1NiIsInR5cCI6IkpXVCJ9.eyJ1c2VyX2lkIjoxLCJ1c2VybmFtZSI6ImFkbWluIiwia2V5X2lkIjoxLCJkZXZpY2VfaWQiOjEsInN1YiI6ImRldmljZSIsImV4cCI6MjExMzE0MDUzNiwiaWF0IjoxNzk3NzgwNTM2fQ.WCyD_hjBWQ1AL4JTqHTQe9URWUn8M3QhUW1utfopsCY",
        "auto_rotate":true,"auto_update":false,"deep_sleep_enabled":true,"device_name":"Hallway",
        "display_orientation":"landscape","display_rotation_deg":180,"google_api_key":"",
        "image_url":"http://127.0.0.1:60699/image","low_battery_indicator":true,
        "low_battery_threshold":10,"openai_api_key":"","rotate_cron":["0 8 *","0 20 *"],
        "rotation_mode":"url","save_downloaded_images":true,"timezone":"UTC0"})";
    EXPECT_EQ(Apply(pushed, true), ESP_FAIL);
    EXPECT_EQ(ConfigError(), "The image server must send rotate_schedules");
    EXPECT_EQ(Schedules(), (std::vector<std::string>{"3f9a12c4 url http://127.0.0.1:60699/image",
                                                     "b71e0a55 storage "}));
    EXPECT_STREQ(S(0).access_token, "tok-a");
    EXPECT_FALSE(S(1).save_downloaded);
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "0 20 *"}));
    EXPECT_STREQ(config_manager_get_device_name(), "Hallway");
    EXPECT_TRUE(config_manager_get_auto_rotate());
    EXPECT_EQ(config_manager_get_display_rotation_deg(), 180);
}

TEST_F(ConfigApplyTest, BadSchedulesChangeNothing)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[{"id":"3f9a12c4","cron":["0 8 *"],"source":"url"}]})"),
              ESP_OK);
    std::string too_many = R"([{"cron":["0 1 *","0 2 *","0 3 *","0 4 *"]},
                               {"cron":["0 5 *","0 6 *","0 7 *","0 8 *"]}])";
    struct Case {
        std::string schedules;
        const char *error;
    } cases[] = {
        {R"("0 8 *")", "rotate_schedules must be a non-empty array"},
        {"[]", "rotate_schedules must be a non-empty array"},
        {R"([{"cron":[]}])", "Schedule 1: needs at least one cron rule"},
        {R"([{"cron":"0 8 *"}])", "Schedule 1: needs at least one cron rule"},
        {R"([{"cron":["0 8 *"],"source":"sdcard"}])",
         "Schedule 1: source must be \"storage\" or \"url\""},
        {R"([{"cron":["0 8 *"],"id":5}])", "Schedule 1: id must be a string"},
        {R"([{"cron":["0 8 *"],"url":5}])", "Schedule 1: url must be a string"},
        {R"(["0 8 *"])", "Schedule 1: must be an object"},
        {R"([{"cron":["0 8 *"],"id":"3F9A12C4"}])",
         "Schedule 1: id must be 8 lowercase hex digits"},
        {R"([{"cron":["0 8 *"],"id":"3f9a12c4"},{"cron":["0 9 *"],"id":"3f9a12c4"}])",
         "Schedule 2: repeats another schedule's id"},
        {R"([{"cron":["0 8 *"],"url":"ftp://x/"}])",
         "Schedule 1: url must start with http:// or https://"},
        {R"([{"cron":["0 8 *"],"url":"http://)" + std::string(SCHEDULE_URL_MAX_LEN, 'a') + "\"}]",
         "Schedule 1: url is too long (max 255)"},
        {R"([{"cron":["nonsense"]}])", "Schedule 1: invalid cron rule"},
        {too_many, "At most 7 cron rules across all schedules"},
    };
    for (const Case &c : cases) {
        std::string json = R"({"rotate_schedules":)" + c.schedules + "}";
        EXPECT_EQ(Apply(json.c_str()), ESP_FAIL) << json;
        EXPECT_EQ(ConfigError(), c.error) << json;
        EXPECT_EQ(Schedules(), std::vector<std::string>{"3f9a12c4 url "}) << json;
    }

    // A frame without storage can't rotate from it
    test_storage_persistent = false;
    EXPECT_EQ(Apply(R"({"rotate_schedules":[{"cron":["0 8 *"],"source":"storage"}]})"), ESP_FAIL);
    EXPECT_EQ(ConfigError(), "This frame has no storage to rotate from");
    EXPECT_EQ(g.rotate_timer_resets, 1);
}

// A schedule's new HTTPS server gets the trust decision before anything
// changes; its old server, or the pinned one, doesn't
TEST_F(ConfigApplyTest, NewHttpsServersAreTrustedFirst)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://srv:9607/image"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://ha/d.png"}]})"),
              ESP_OK);
    EXPECT_EQ(g.pinned_urls, std::vector<std::string>{"https://srv:9607/image"});
    // Same server, another path: nothing to decide
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://srv:9607/image/2"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"http://ha/d.png"}]})"),
              ESP_OK);
    EXPECT_EQ(g.pinned_urls.size(), 1u);

    g.pin_result = ESP_FAIL;
    g.pin_error = "certificate expired";
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://srv:9607/image/2"},
        {"id":"b71e0a55","cron":["0 10 *"],"source":"url","url":"https://bad/d.png"}]})"),
              ESP_FAIL);
    EXPECT_STREQ(utils_consume_cert_pin_error(), "certificate expired");
    EXPECT_STREQ(S(1).url, "http://ha/d.png");
    EXPECT_EQ(CronRules(), (std::vector<std::string>{"0 8 *", "0 9 *"}));
}

// Schedules on two self-signed servers each keep their own server's pin
TEST_F(ConfigApplyTest, EachSelfSignedServerKeepsItsPin)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a.self-signed/image"},
        {"cron":["0 9 *"],"source":"url","url":"https://b.self-signed/image"}]})"),
              ESP_OK);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b.self-signed/image"));
}

// With every pin taken, moving a schedule to a new self-signed server makes
// room by dropping the pin of the server it leaves (codex review)
TEST_F(ConfigApplyTest, ReplacingAServerAtFullPinsFits)
{
    std::string list = R"({"rotate_schedules":[)";
    for (int i = 0; i < PIN_STORE_MAX; i++) {
        list += std::string(i ? "," : "") + R"({"cron":["0 )" + std::to_string(i) +
                R"( *"],"source":"url","url":"https://s)" + std::to_string(i) +
                R"(.self-signed/image"})";
    }
    ASSERT_EQ(Apply((list + "]}").c_str()), ESP_OK) << ConfigError();
    schedule_t s[MAX_CRON_RULES];
    int n = config_manager_copy_schedules(s);
    ASSERT_EQ(n, PIN_STORE_MAX);
    std::string moved = R"({"rotate_schedules":[)";
    for (int i = 0; i < n; i++) {
        std::string url = i == n - 1 ? "https://new.self-signed/image" : s[i].url;
        moved += std::string(i ? "," : "") + R"({"id":")" + s[i].id + R"(","cron":["0 )" +
                 std::to_string(i) + R"( *"],"source":"url","url":")" + url + R"("})";
    }
    ASSERT_EQ(Apply((moved + "]}").c_str()), ESP_OK) << ConfigError();
    EXPECT_TRUE(config_manager_ca_cert_covers("https://new.self-signed/image"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://s6.self-signed/image"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://s0.self-signed/image"));
}

// A pushed config applies only while its server may manage the frame, checked
// under the owners' lock (codex review)
TEST_F(ConfigApplyTest, ManagerApplyFollowsThePermission)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://srv/image",
         "manage_config":true}]})"),
              ESP_OK);
    int runs = 0;
    auto count = [](void *arg) {
        ++*static_cast<int *>(arg);
        return false;
    };
    EXPECT_EQ(config_apply_as_manager("http://srv/image", config_manager_get_config_edits(), count,
                                      &runs),
              MANAGER_APPLIED);
    EXPECT_EQ(config_apply_as_manager("http://other/image", config_manager_get_config_edits(),
                                      count, &runs),
              MANAGER_NOT_ALLOWED);
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://srv/image",
         "manage_config":false}]})"),
              ESP_OK);
    EXPECT_EQ(config_apply_as_manager("http://srv/image", config_manager_get_config_edits(), count,
                                      &runs),
              MANAGER_NOT_ALLOWED);
    EXPECT_EQ(runs, 1);
}

// A server's payload answers the config its request asked with: an edit on
// the frame while the picture downloads stays, even in the same second
// (specs/sync)
TEST_F(ConfigApplyTest, EditOnTheFrameBeatsAPayloadAskedBefore)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://srv/image",
         "manage_config":true}]})"),
              ESP_OK);
    uint32_t asked = config_manager_get_config_edits();
    int64_t stamp = config_manager_get_config_last_updated();
    ASSERT_EQ(Apply(R"({"device_name":"Edited"})"), ESP_OK);
    // Pinned to the asked stamp: a stamp can't tell an edit in that second
    config_manager_set_config_last_updated(stamp);

    int runs = 0;
    auto count = [](void *arg) {
        ++*static_cast<int *>(arg);
        return true;
    };
    EXPECT_EQ(config_apply_as_manager("http://srv/image", asked, count, &runs), MANAGER_SUPERSEDED);
    EXPECT_EQ(runs, 0);
}

// A local edit and an applied payload touch the config; a payload that
// changed nothing doesn't, nor does a refused edit
TEST_F(ConfigApplyTest, OnlyAChangeTouchesTheConfig)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://srv/image",
         "manage_config":true}]})"),
              ESP_OK);
    uint32_t edits = config_manager_get_config_edits();
    ASSERT_EQ(Apply(R"({"rotate_schedules":[{"id":"bad","cron":["nope"]}]})"), ESP_FAIL);
    EXPECT_EQ(config_manager_get_config_edits(), edits);
    ASSERT_EQ(Apply(R"({"device_name":"Edited"})"), ESP_OK);
    EXPECT_EQ(config_manager_get_config_edits(), ++edits);

    auto none = [](void *) { return false; };
    EXPECT_EQ(config_apply_as_manager("http://srv/image", edits, none, nullptr), MANAGER_APPLIED);
    EXPECT_EQ(config_manager_get_config_edits(), edits);

    auto some = [](void *) { return true; };
    EXPECT_EQ(config_apply_as_manager("http://srv/image", edits, some, nullptr), MANAGER_APPLIED);
    EXPECT_EQ(config_manager_get_config_edits(), edits + 1);
}

// ca_pins didn't read at boot; a list that then fails restores the pins
// whole, not the part the boot had (codex review)
TEST_F(ConfigApplyTest, FailedListAfterUnreadablePinsKeepsThemAll)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a.self-signed/image"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b.self-signed/image"}]})"),
              ESP_OK);
    fake_nvs_fail_get_blob(NVS_CA_PINS_KEY, ESP_FAIL);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    fake_nvs_fail_get_blob(nullptr, ESP_OK);
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a.self-signed/image"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"url","url":"https://b.self-signed/image"},
        {"cron":["0 10 *"],"source":"url","url":"https://c.self-signed/image"},
        {"cron":["0 11 *"],"source":"url","url":"https://d.unreachable/image"}]})"),
              ESP_FAIL);
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_TRUE(config_manager_ca_cert_covers("https://b.self-signed/image"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://c.self-signed/image"));
}

// A rejected list keeps the pin it found, though a server in it was pinned
// before another failed (codex review)
TEST_F(ConfigApplyTest, RejectedSchedulesKeepThePin)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a.self-signed/image"}]})"),
              ESP_OK);
    ASSERT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://a.self-signed/image"},
        {"cron":["0 9 *"],"source":"url","url":"https://b.self-signed/image"},
        {"cron":["0 10 *"],"source":"url","url":"https://c.unreachable/image"}]})"),
              ESP_FAIL);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_FALSE(config_manager_ca_cert_covers("https://b.self-signed/image"));

    // Pinned, then too large to save: the pin goes back too
    std::string big = R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://b.self-signed/image"})";
    for (int i = 1; i < MAX_CRON_RULES; i++) {
        big += R"(,{"cron":["0 )" + std::to_string(i) + R"( *"],"access_token":")" +
               std::string(ACCESS_TOKEN_MAX_LEN - 1, 't') + R"(","http_header_value":")" +
               std::string(200, 'v') + "\"}";
    }
    big += "]}";
    EXPECT_EQ(Apply(big.c_str()), ESP_FAIL);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_EQ(Schedules().size(), 1u);
}

// A new schedule starts from the previous one's URL: a server already in
// use isn't probed again, so an offline one doesn't block adding a storage
// schedule (codex review)
TEST_F(ConfigApplyTest, ServersAlreadyInUseAreNotProbedAgain)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://pub.example/a"}]})"),
              ESP_OK);
    ASSERT_EQ(g.pinned_urls.size(), 1u);
    g.pin_result = ESP_FAIL;  // the server is down now
    EXPECT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"https://pub.example/a"},
        {"cron":["0 9 *"],"source":"storage","url":"https://pub.example/a"}]})"),
              ESP_OK);
    EXPECT_EQ(g.pinned_urls.size(), 1u);
    EXPECT_EQ(Schedules().size(), 2u);
}

// An older client's HTTPS URL that is pinned but then doesn't fit NVS on
// every schedule leaves the old pin in place (codex review)
TEST_F(ConfigApplyTest, OlderUrlThatDoesNotFitKeepsThePin)
{
    std::string json = R"({"rotate_schedules":[
        {"cron":["0 0 *"],"source":"url","url":"https://a.self-signed/image"})";
    for (int i = 1; i < MAX_CRON_RULES; i++) {
        json += R"(,{"cron":["0 )" + std::to_string(i) + R"( *"],"http_header_value":")" +
                std::string(480, 'v') + "\"}";
    }
    json += "]}";
    ASSERT_EQ(Apply(json.c_str()), ESP_OK);
    ASSERT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    std::string url = "https://b.self-signed/" + std::string(200, 'p');
    EXPECT_EQ(Apply((R"({"image_url":")" + url + "\"}").c_str()), ESP_FAIL);
    EXPECT_EQ(g.pinned_urls.back(), url);
    EXPECT_TRUE(config_manager_ca_cert_covers("https://a.self-signed/image"));
    EXPECT_STREQ(S(0).url, "https://a.self-signed/image");
}

// An older client sends its whole form back: a setting equal to what GET
// reports (the first schedule's) changes nothing, so renaming the frame from
// image server v1.24.0's dashboard leaves the other schedules alone
TEST_F(ConfigApplyTest, OlderFormResentChangesNoSchedule)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1",
         "access_token":"tok","http_header_key":"X-Key","http_header_value":"v",
         "save_downloaded_images":true},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"storage","order":"sequential"}]})"),
              ESP_OK);
    EXPECT_EQ(Apply(R"({"device_name":"Hall","rotate_cron":["0 8 *","0 9 *"],
        "rotation_mode":"url","sd_rotation_mode":"random","image_url":"http://a/1",
        "access_token":"tok","http_header_key":"X-Key","http_header_value":"v",
        "save_downloaded_images":true})"),
              ESP_OK);
    EXPECT_STREQ(config_manager_get_device_name(), "Hall");
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://a/1", "b71e0a55 storage "}));
    EXPECT_STREQ(S(1).access_token, "");
    EXPECT_FALSE(S(1).save_downloaded);
    EXPECT_TRUE(S(1).sequential);
    EXPECT_TRUE(g.pinned_urls.empty());
    // A changed one still sets every schedule; a new URL takes its token along
    EXPECT_EQ(Apply(R"({"image_url":"http://b/2","access_token":"tok"})"), ESP_OK);
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://b/2", "b71e0a55 storage http://b/2"}));
    EXPECT_STREQ(S(1).access_token, "tok");
}

// Its form compares against the first schedule as GET reported it, even when
// its rules remove that schedule (codex review)
TEST_F(ConfigApplyTest, OlderFormRemovingTheFirstScheduleKeepsTheRest)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1","access_token":"tok"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"storage"}]})"),
              ESP_OK);
    EXPECT_EQ(Apply(R"({"rotate_cron":["0 9 *"],"rotation_mode":"url","image_url":"http://a/1",
        "access_token":"tok"})"),
              ESP_OK);
    EXPECT_EQ(Schedules(), (std::vector<std::string>{"b71e0a55 storage "}));
    EXPECT_STREQ(S(0).access_token, "");
}

// An older client's URL that the schedules can't hold is refused, not stored
// to make every schedule unreadable at the next boot (codex review)
TEST_F(ConfigApplyTest, OlderUrlWithoutSchemeIsRefused)
{
    ASSERT_EQ(Apply(R"({"rotate_schedules":[
        {"id":"3f9a12c4","cron":["0 8 *"],"source":"url","url":"http://a/1"},
        {"id":"b71e0a55","cron":["0 9 *"],"source":"storage"}]})"),
              ESP_OK);
    EXPECT_EQ(Apply(R"({"image_url":"example.com/image","device_name":"Hall"})"), ESP_FAIL);
    EXPECT_EQ(ConfigError(), "Image URL must start with http:// or https://");
    EXPECT_STREQ(config_manager_get_device_name(), "Hall");
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://a/1", "b71e0a55 storage "}));
    ASSERT_EQ(config_manager_init(), ESP_OK);
    EXPECT_EQ(Schedules(),
              (std::vector<std::string>{"3f9a12c4 url http://a/1", "b71e0a55 storage "}));
    EXPECT_EQ(Apply(R"({"image_url":""})"), ESP_OK);
}

// Near the NVS limit, an older client's setting that doesn't fit is refused
// with the reason, not dropped quietly (codex review)
TEST_F(ConfigApplyTest, OlderSettingThatDoesNotFitIsRefused)
{
    // The longest header that still fits seven schedules
    int fits = 0;
    for (int len = 500; len > 0 && !fits; len -= 4) {
        std::string json = R"({"rotate_schedules":[)";
        for (int i = 0; i < MAX_CRON_RULES; i++) {
            json += std::string(i ? "," : "") + R"({"cron":["0 )" + std::to_string(i) +
                    R"( *"],"http_header_value":")" + std::string(len, 'v') + "\"}";
        }
        json += "]}";
        if (Apply(json.c_str()) == ESP_OK) {
            fits = len;
        }
        ConfigError();
    }
    ASSERT_GT(fits, 0);
    EXPECT_EQ(Apply(R"({"sd_rotation_mode":"sequential","save_downloaded_images":true})"),
              ESP_FAIL);
    EXPECT_EQ(ConfigError(),
              "The schedules' settings are too large to save; shorten their tokens or headers");
    EXPECT_EQ(config_manager_get_sd_rotation_mode(), SD_ROTATION_RANDOM);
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

// An https image URL (the older API's) is pinned before it is accepted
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

TEST_F(ConfigApplyTest, TailscaleIsOwnerOnlyAndNeedsNoPassword)
{
    ASSERT_EQ(Apply(R"({"http_password":"device","tailscale":true})"), ESP_OK);
    EXPECT_EQ(config_manager_get_tailscale(), TAILSCALE_OFF);
    ASSERT_EQ(config_manager_set_tailscale(TAILSCALE_ON), ESP_OK);
    EXPECT_EQ(Apply(R"({"http_password":"","tailscale":false})"), ESP_OK);
    EXPECT_STREQ(config_manager_get_http_password(), "");
    EXPECT_EQ(config_manager_get_tailscale(), TAILSCALE_ON);
}

// The image server's push sets what that server manages and nothing the
// owner has to decide on the frame itself
TEST_F(ConfigApplyTest, ServerPushCannotTouchOwnerOnlySettings)
{
    EXPECT_EQ(Apply(R"({
        "wifi_ssid":"Evil","wifi_password":"x","ip_mode":"static","static_ip":"6.6.6.6",
        "static_netmask":"255.0.0.0","static_gateway":"6.6.6.1","dns_server":"6.6.6.6",
        "ntp_server":"evil.ntp","http_password":"lockout",
        "device_name":"Pushed","ha_url":"http://ha:8123/",
        "status_url":"http://nas:9607/api/frame-status",
        "rotate_schedules":[{"cron":["0 6 *"]}]
    })",
                    true),
              ESP_OK);
    EXPECT_TRUE(g.wifi_connects.empty());
    EXPECT_STREQ(config_manager_get_wifi_ssid(), "HomeNet");
    EXPECT_EQ(config_manager_get_ip_mode(), IP_MODE_DHCP);
    EXPECT_STREQ(config_manager_get_static_ip(), "");
    EXPECT_STREQ(config_manager_get_dns_server(), "");
    EXPECT_STRNE(config_manager_get_ntp_server(), "evil.ntp");
    EXPECT_STREQ(config_manager_get_http_password(), "");
    EXPECT_TRUE(g.forced_tasks.empty());
    // What the server manages still applies
    EXPECT_STREQ(config_manager_get_device_name(), "Pushed");
    EXPECT_STREQ(config_manager_get_ha_url(), "http://ha:8123");
    EXPECT_EQ(StatusUrl(), "http://nas:9607/api/frame-status");
    EXPECT_EQ(CronRules(), std::vector<std::string>{"0 6 *"});
}

TEST_F(ConfigApplyTest, RefusesAStatusUrlItCannotReportTo)
{
    EXPECT_EQ(Apply(R"({"status_url":"http://nas/status"})"), ESP_OK);
    EXPECT_NE(Apply(R"({"status_url":"nas/status","ntp_server":"ntp.lan"})"), ESP_OK);
    EXPECT_EQ(StatusUrl(), "http://nas/status");
    EXPECT_STREQ(config_manager_get_ntp_server(), "ntp.lan");
    EXPECT_EQ(Apply(R"({"status_url":""})"), ESP_OK);
    EXPECT_EQ(StatusUrl(), "");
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

TEST_F(ConfigApplyTest, GenericConfigCannotSwitchFirmwareChannels)
{
    fake_nvs_put_u8("ota", "dev_channel", 0);
    for (bool remote : {false, true}) {
        ASSERT_EQ(Apply(R"({"channel":"dev","dev_channel":true})", remote), ESP_OK);
        uint8_t channel = 1;
        ASSERT_TRUE(fake_nvs_get_u8_value("ota", "dev_channel", &channel));
        EXPECT_EQ(channel, 0);
        EXPECT_FALSE(fake_nvs_get_u8_value(NS, "dev_channel", &channel));
    }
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

// Yesterday's check only looked: the first with updates on shouldn't wait for it
TEST_F(ConfigApplyTest, TurningAutomaticUpdatesOnMakesTheCheckDue)
{
    EXPECT_EQ(Apply(R"({"auto_update":true})"), ESP_OK);
    EXPECT_EQ(g.forced_tasks, std::vector<std::string>{OTA_CHECK_TASK_NAME});
    // Sent again, as an image server does, or turned off
    EXPECT_EQ(Apply(R"({"auto_update":true})"), ESP_OK);
    EXPECT_EQ(Apply(R"({"auto_update":false})"), ESP_OK);
    EXPECT_EQ(g.forced_tasks.size(), 1u);
    EXPECT_EQ(g.attempt_resets, 1);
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
