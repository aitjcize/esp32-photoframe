#include <arpa/inet.h>
#include <gtest/gtest.h>

#include "fake_nvs.h"

extern "C" {
#include "microlink.h"
#include "tailscale.h"
#include "tailscale_platform.h"
}

static microlink_t ml;
static int64_t now;
static bool ready, interface_present, save_keys;
static int inits, starts;
static int handshakes;
static uint32_t requested, connected;
static bool respond;
static int lookups;
static bool changing;
static int64_t peers_at;

bool tailscale_peer_up(microlink_t *client, uint32_t peer)
{
    return peer == connected;
}

void tailscale_request_peer(microlink_t *client, uint32_t peer)
{
    requested = peer;
    ++handshakes;
    if (respond) {
        connected = peer;
    }
}
static esp_err_t start_result;

microlink_t *microlink_init(const microlink_config_t *config)
{
    ++inits;
    EXPECT_STREQ(config->auth_key, "");
    EXPECT_STREQ(config->device_name, "living-room");
    EXPECT_TRUE(config->enable_derp && config->enable_disco && config->enable_stun);
    if (save_keys) {
        for (auto key :
             {"machine_pri", "machine_pub", "wg_private", "wg_public", "disco_pri", "disco_pub"}) {
            fake_nvs_put_blob("microlink", key, std::vector<uint8_t>(32, 1));
        }
    }
    return &ml;
}
esp_err_t microlink_start(microlink_t *client)
{
    ++starts;
    return start_result;
}
microlink_state_t microlink_get_state(const microlink_t *client)
{
    return client->state;
}
uint32_t microlink_get_vpn_ip(const microlink_t *client)
{
    return client->ip;
}
esp_err_t microlink_get_auth_url(microlink_t *client, char *buf, size_t len)
{
    snprintf(buf, len, "%s", client->login);
    return ESP_OK;
}
void microlink_ip_to_str(uint32_t ip, char *buf)
{
    struct in_addr addr = {htonl(ip)};
    inet_ntop(AF_INET, &addr, buf, 16);
}
uint32_t microlink_resolve(const microlink_t *client, const char *hostname)
{
    ++lookups;
    if (changing) {
        return 0x64400100 + lookups;
    }
    return client && now >= peers_at && !strcasecmp(hostname, "nas.tail1.ts.net") ? 0x64400102 : 0;
}
int64_t tailscale_now_ms()
{
    return now;
}
void tailscale_wait()
{
    now += 100;
}
bool tailscale_has_interface(uint32_t ip, bool require_link)
{
    return interface_present && (!require_link || ready) && ip == ml.ip;
}

class TailscaleTest : public ::testing::Test
{
   protected:
    const char *server = "http://100.64.1.2:8080/image";

    void SetUp() override
    {
        fake_nvs_reset();
        fake_nvs_put_str(NVS_NAMESPACE, NVS_DEVICE_NAME_KEY, "Living Room");
        fake_nvs_put_u8(NVS_NAMESPACE, NVS_WIFI_OP_MODE_KEY, WIFI_OP_MODE_STA);
        now = inits = starts = lookups = peers_at = 0;
        changing = false;
        ready = respond = false;
        interface_present = true;
        handshakes = requested = connected = 0;
        save_keys = true;
        start_result = ESP_OK;
        ml = {ML_STATE_CONNECTING, 0, ""};
        boot();
    }

    void boot()
    {
        ASSERT_EQ(config_manager_init(), ESP_OK);
        tailscale_boot();
        tailscale_prepare();
    }

    void enable(bool scheduled = true)
    {
        ASSERT_EQ(tailscale_change("enable"), ESP_OK);
        boot();
        ASSERT_EQ(inits, 1);
        tailscale_start(scheduled);
    }
};

TEST_F(TailscaleTest, OffByDefaultAndRequiresStation)
{
    tailscale_start(true);
    EXPECT_STREQ(tailscale_status().state, "off");
    EXPECT_FALSE(tailscale_manage_redirects());
    EXPECT_EQ(tailscale_route(server), ROUTE_NORMAL);
    EXPECT_EQ(tailscale_change("invalid"), ESP_ERR_INVALID_ARG);
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
    EXPECT_EQ(tailscale_change("enable"), ESP_ERR_INVALID_STATE);
    fake_nvs_put_u8(NVS_NAMESPACE, NVS_TAILSCALE_KEY, TAILSCALE_ON);
    boot();
    tailscale_start(true);
    EXPECT_STREQ(tailscale_status().state, "paused");
    EXPECT_EQ(inits, 0);
    EXPECT_EQ(starts, 0);
}

TEST_F(TailscaleTest, FailedSaveDoesNotEnable)
{
    fake_nvs_fail_open(ESP_FAIL);
    EXPECT_EQ(tailscale_change("enable"), ESP_FAIL);
    EXPECT_STREQ(tailscale_status().state, "off");
}

// A tailnet is trusted like the home network, where the password is optional
TEST_F(TailscaleTest, RunsWithOrWithoutADevicePassword)
{
    enable();
    EXPECT_STREQ(config_manager_get_http_password(), "");
    EXPECT_STREQ(tailscale_status().state, "connecting");
    ASSERT_EQ(config_manager_set_http_password("secret"), ESP_OK);
    EXPECT_STREQ(tailscale_status().state, "connecting");
    ASSERT_EQ(config_manager_set_http_password(""), ESP_OK);
    EXPECT_STREQ(tailscale_status().state, "connecting");
}

TEST_F(TailscaleTest, LoginIsPrivateAndOnlyOnTheExpectedOrigin)
{
    enable();
    EXPECT_EQ(starts, 1);
    ml.state = ML_STATE_NEEDS_LOGIN;
    ml.login = "https://login.tailscale.com.example.com/a/login";
    EXPECT_STREQ(tailscale_status().login_url, "");
    ml.login = "https://login.tailscale.com/a/login";
    EXPECT_STREQ(tailscale_status().login_url, ml.login);
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_EQ(now, 0);
    ml.state = ML_STATE_AUTH_FAILED;
    EXPECT_STREQ(tailscale_status().state, "error");
    EXPECT_STREQ(tailscale_status().login_url, "");
}

TEST_F(TailscaleTest, OnlyTailnetLiteralsNeedTheTunnel)
{
    enable();
    EXPECT_TRUE(tailscale_needed("https://100.64.0.0"));
    EXPECT_TRUE(tailscale_needed("http://user:pass@100.127.255.255:8000/photo"));
    for (auto url :
         {"http://100.63.255.255", "http://100.128.0.0", "http://100.64.1.1.io",
          "https://lan/photo?next=100.64.1.1", "http://[::1]/", "http://192.168.0.1:80"}) {
        EXPECT_EQ(tailscale_route(url), ROUTE_NORMAL);
    }
    EXPECT_EQ(now, 0);
}

TEST_F(TailscaleTest, ControlPlaneAloneIsNotARouteAndWaitIsBoundedOncePerWake)
{
    enable();
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_EQ(now, 20000);
    EXPECT_STREQ(tailscale_status().state, "connected");
    EXPECT_EQ(handshakes, 4);
    EXPECT_EQ(requested, 0x64400102u);
    ready = true;
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    connected = requested;
    EXPECT_EQ(tailscale_route(server), ROUTE_TAILSCALE);
    EXPECT_STREQ(tailscale_status().ip, "100.64.0.34");
}

TEST_F(TailscaleTest, MissingInterfaceDiffersFromIdleLink)
{
    enable();
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    interface_present = false;
    EXPECT_STREQ(tailscale_status().state, "error");
    EXPECT_STREQ(tailscale_status().ip, "");
    interface_present = true;
    EXPECT_STREQ(tailscale_status().state, "connected");
    EXPECT_STREQ(tailscale_status().ip, "100.64.0.34");
}

TEST_F(TailscaleTest, OnlyOnlineNotificationsRequestAndWaitForAPeer)
{
    enable(false);
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    ready = respond = true;
    for (auto state : {"update", "offline"}) {
        EXPECT_EQ(tailscale_notify_route(server, state), ROUTE_UNAVAILABLE);
        EXPECT_EQ(tailscale_notify_route("http://home.local", state), ROUTE_NORMAL);
        EXPECT_EQ(handshakes, 0);
        EXPECT_EQ(now, 0);
    }
    ASSERT_EQ(tailscale_notify_route(server, "online"), ROUTE_TAILSCALE);
    EXPECT_EQ(handshakes, 1);
    EXPECT_GT(now, 0);
    for (auto state : {"update", "offline"}) {
        EXPECT_EQ(tailscale_notify_route("http://[100.64.1.2]/ha", state), ROUTE_TAILSCALE);
    }
    EXPECT_EQ(handshakes, 1);
}

TEST_F(TailscaleTest, FullTailnetNamesUseTheTunnel)
{
    const char *url = "http://user:pw@NAS.tail1.ts.net:8080/image";
    uint32_t ip = 7;
    // Before the owner opts in, names are DNS's
    EXPECT_FALSE(tailscale_needed(url));
    EXPECT_FALSE(tailscale_resolve("nas.tail1.ts.net", &ip));
    enable();
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    ready = respond = true;
    peers_at = 3000;  // The device list comes after the connection
    EXPECT_TRUE(tailscale_needed(url));
    EXPECT_EQ(tailscale_route(url), ROUTE_TAILSCALE);
    EXPECT_GE(now, 3000);
    EXPECT_EQ(connected, 0x64400102u);
    ASSERT_TRUE(tailscale_resolve("nas.tail1.ts.net.", &ip));
    EXPECT_EQ(ip, 0x64400102u);
    // An address caught while it changes is not used
    changing = true;
    ASSERT_TRUE(tailscale_resolve("nas.tail1.ts.net", &ip));
    EXPECT_EQ(ip, 0u);
    changing = false;
    // Short names can be on the home network too, and stay there
    for (auto name : {"nas", "nas.lan", "ts.net", "nas.ts.net.example.com"}) {
        EXPECT_FALSE(tailscale_resolve(name, &ip));
        EXPECT_FALSE(tailscale_needed((std::string("http://") + name + "/x").c_str()));
    }
    tailscale_redirect_t hop = {};
    tailscale_location(&hop, url);
    EXPECT_FALSE(hop.allowed);
}

TEST_F(TailscaleTest, UnknownOrDisabledTailnetNamesNeverReachDns)
{
    uint32_t ip = 7;
    enable();
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    ready = respond = true;
    EXPECT_EQ(tailscale_route("http://gone.tail1.ts.net/x"), ROUTE_UNAVAILABLE);
    EXPECT_EQ(now, 20000);
    EXPECT_EQ(handshakes, 0);
    EXPECT_TRUE(tailscale_resolve("gone.tail1.ts.net", &ip));
    EXPECT_EQ(ip, 0u);
    ASSERT_EQ(tailscale_change("disable"), ESP_OK);
    boot();
    lookups = 0;
    ip = 7;
    EXPECT_EQ(tailscale_route("http://nas.tail1.ts.net/x"), ROUTE_UNAVAILABLE);
    EXPECT_TRUE(tailscale_resolve("nas.tail1.ts.net", &ip));
    EXPECT_EQ(ip, 0u);
    EXPECT_EQ(lookups, 0);
}

TEST_F(TailscaleTest, EphemeralKeysCannotEnroll)
{
    save_keys = false;
    enable();
    EXPECT_EQ(starts, 0);
    EXPECT_STREQ(tailscale_status().state, "error");
}

TEST_F(TailscaleTest, StartFailureKeepsLanUsable)
{
    start_result = ESP_FAIL;
    enable();
    EXPECT_STREQ(tailscale_status().state, "error");
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_EQ(tailscale_route("http://lan"), ROUTE_NORMAL);
}

TEST_F(TailscaleTest, DisableKeepsKeys)
{
    enable();
    EXPECT_EQ(tailscale_change("disable"), ESP_OK);
    boot();
    EXPECT_STREQ(tailscale_status().state, "off");
    EXPECT_TRUE(tailscale_status().can_forget);
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_TRUE(fake_nvs_has("microlink", "machine_pri"));
}

TEST_F(TailscaleTest, InterruptedForgetRetriesBeforeEnrollment)
{
    ASSERT_EQ(config_manager_set_http_password("secret"), ESP_OK);
    enable();
    fake_nvs_put_str("ml_peers", "cache", "peer");
    fake_nvs_put_str("ml_config", "name", "frame");
    ASSERT_EQ(tailscale_change("forget"), ESP_OK);
    fake_nvs_fail_commit(ESP_FAIL);
    boot();
    EXPECT_STREQ(tailscale_status().state, "erase_failed");
    EXPECT_EQ(tailscale_change("enable"), ESP_ERR_INVALID_STATE);
    EXPECT_EQ(tailscale_change("disable"), ESP_ERR_INVALID_STATE);
    fake_nvs_fail_commit(ESP_OK);
    boot();
    EXPECT_STREQ(tailscale_status().state, "off");
    EXPECT_EQ(config_manager_get_tailscale(), TAILSCALE_DISCONNECTED);
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_FALSE(fake_nvs_has("microlink", "machine_pri"));
    EXPECT_FALSE(fake_nvs_has("ml_peers", "cache"));
    EXPECT_FALSE(fake_nvs_has("ml_config", "name"));
    EXPECT_STREQ(config_manager_get_http_password(), "secret");
    EXPECT_EQ(fake_nvs_open_handles(), 0);
}

TEST_F(TailscaleTest, InteractiveRequestsCanStartNewPeerSessionsLongAfterBoot)
{
    enable(false);
    now = 90000;
    ml.state = ML_STATE_CONNECTED;
    ml.ip = 0x64400022;
    ready = respond = true;
    EXPECT_EQ(tailscale_route(server), ROUTE_TAILSCALE);
    EXPECT_EQ(connected, 0x64400102u);
    EXPECT_EQ(tailscale_route("http://100.65.0.4/ha"), ROUTE_TAILSCALE);
    EXPECT_EQ(connected, 0x64410004u);
    EXPECT_EQ(handshakes, 2);
}

TEST_F(TailscaleTest, RedirectsCannotCrossIntoOrOutOfTheTunnel)
{
    enable();
    EXPECT_TRUE(tailscale_manage_redirects());
    tailscale_redirect_t hop = {};
    tailscale_location(&hop, "https://photos.example.com/image");
    EXPECT_TRUE(hop.allowed);
    tailscale_location(&hop, "/duplicate");
    EXPECT_FALSE(hop.allowed);
    for (auto url : {server, "//100.64.1.2/image", "https://name:password@100.70.1.1:443/x",
                     "http://[100.64.1.2]/image", "http://[::ffff:6440:102]:8888/image"}) {
        hop = {};
        tailscale_location(&hop, url);
        EXPECT_FALSE(hop.allowed);
    }
    hop = {};
    tailscale_location(&hop, "/local");
    EXPECT_TRUE(hop.allowed);
    hop = {ROUTE_TAILSCALE, false, false};
    tailscale_location(&hop, "http://lan");
    EXPECT_FALSE(hop.allowed);
    ASSERT_EQ(tailscale_change("disable"), ESP_OK);
    boot();
    EXPECT_TRUE(tailscale_manage_redirects());
}

TEST_F(TailscaleTest, InvalidSavedModeDoesNotRestoreDirectAccess)
{
    fake_nvs_put_u8(NVS_NAMESPACE, NVS_TAILSCALE_KEY, 99);
    boot();
    EXPECT_STREQ(tailscale_status().state, "erase_failed");
    EXPECT_EQ(tailscale_change("disable"), ESP_ERR_INVALID_STATE);
    EXPECT_EQ(inits, 0);
    EXPECT_EQ(tailscale_route(server), ROUTE_UNAVAILABLE);
    EXPECT_TRUE(tailscale_manage_redirects());
    EXPECT_EQ(tailscale_change("forget"), ESP_OK);
}

TEST_F(TailscaleTest, PartialIdentityCanBeForgottenAfterDisabling)
{
    enable();
    fake_nvs_erase("microlink", "wg_public");
    ASSERT_EQ(tailscale_change("disable"), ESP_OK);
    boot();
    EXPECT_TRUE(tailscale_status().can_forget);
    ASSERT_EQ(tailscale_change("forget"), ESP_OK);
    boot();
    EXPECT_FALSE(fake_nvs_has("microlink", "wg_private"));
}

TEST_F(TailscaleTest, ScheduledWakeUsesSelectedSourceOrHa)
{
    enable();
    schedule_t slots[2] = {};
    slots[0].source = slots[1].source = RULE_SOURCE_URL;
    slots[0].n_rules = slots[1].n_rules = 1;
    strcpy(slots[0].rules[0], "0 8 *");
    strcpy(slots[1].rules[0], "0 9 *");
    strcpy(slots[0].url, "http://lan/image");
    strcpy(slots[1].url, server);
    ASSERT_EQ(config_manager_set_schedules(slots, 2), ESP_OK);
    config_manager_set_auto_rotate(true);
    struct tm t = {};
    t.tm_year = 126;
    t.tm_mon = 11;
    t.tm_mday = 1;
    t.tm_hour = 8;
    time_t first = mktime(&t);
    time_t second = first + 3600;
    EXPECT_FALSE(tailscale_wake_needed(true, ROTATION_MODE_URL, first, false));
    EXPECT_TRUE(tailscale_wake_needed(true, ROTATION_MODE_URL, second, false));
    EXPECT_FALSE(tailscale_wake_needed(true, ROTATION_MODE_STORAGE, second, false));
    config_manager_set_ha_url("http://100.64.1.3:8123");
    EXPECT_TRUE(tailscale_wake_needed(true, ROTATION_MODE_STORAGE, second, true));
    EXPECT_FALSE(tailscale_wake_needed(false, ROTATION_MODE_URL, second, true));
    config_manager_set_ha_url("http://home.local:8123");
    EXPECT_FALSE(tailscale_wake_needed(true, ROTATION_MODE_STORAGE, second, true));
    EXPECT_FALSE(tailscale_wake_needed(true, ROTATION_MODE_URL, first, true));
}
