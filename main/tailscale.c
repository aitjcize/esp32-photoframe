#include "tailscale.h"

#include <string.h>

#if FRAME_TAILSCALE

#include <arpa/inet.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <strings.h>
#include <sys/socket.h>

#include "esp_log.h"
#include "hostname.h"
#include "microlink.h"
#include "psram.h"
#include "tailscale_platform.h"

#if defined(CONFIG_ML_OTA_ROLLBACK) || defined(CONFIG_ML_ENABLE_CONFIG_HTTPD) ||         \
    !defined(CONFIG_ML_DERP_VERIFY_CERT) || !defined(CONFIG_ML_PACKET_FILTER_ENFORCE) || \
    !defined(CONFIG_ML_LOG_LEVEL_WARN)
#error "Use PhotoFrame's MicroLink defaults (rebuild with --fullclean)"
#endif

#if CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL > 1024
#error "Tailscale leaves too little internal RAM for updates (rebuild with --fullclean)"
#endif

static const char *TAG = "tailscale";

// Only app_main or its late Wi-Fi task starts a client. It lives until reboot.
static microlink_t *client;
static atomic_bool started;
static atomic_bool failed;
static int64_t wake_deadline;
static char hostname[64];

static bool enabled(void)
{
    return config_manager_get_tailscale() == TAILSCALE_ON &&
           config_manager_get_wifi_op_mode() == WIFI_OP_MODE_STA;
}

// MicroLink 2.3.0's factory reset ignores erase and commit failures. Keep
// the erase request across power loss until all three namespaces are clear.
static bool clear_namespace(const char *name)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(name, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return true;
    }
    if (err == ESP_OK) {
        nvs_close(h);
        err = nvs_open(name, NVS_READWRITE, &h);
    }
    if (err == ESP_OK) {
        err = nvs_erase_all(h);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not erase %s: %s", name, esp_err_to_name(err));
    }
    return err == ESP_OK;
}

void tailscale_boot(void)
{
    client = NULL;
    started = false;
    failed = false;
    if (config_manager_get_tailscale() == TAILSCALE_FORGET && clear_namespace("microlink") &&
        clear_namespace("ml_peers") && clear_namespace("ml_config")) {
        config_manager_set_tailscale(TAILSCALE_DISCONNECTED);
    }
}

esp_err_t tailscale_change(const char *action)
{
    if (config_manager_get_tailscale() == TAILSCALE_OFF &&
        (strcmp(action, "disable") == 0 || strcmp(action, "forget") == 0)) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strcmp(action, "forget") == 0) {
        return config_manager_set_tailscale(TAILSCALE_FORGET);
    }
    if (config_manager_get_tailscale() == TAILSCALE_FORGET) {
        return ESP_ERR_INVALID_STATE;
    }
    if (strcmp(action, "enable") == 0) {
        return config_manager_set_tailscale(TAILSCALE_ON);
    }
    if (strcmp(action, "disable") == 0) {
        return config_manager_set_tailscale(TAILSCALE_DISCONNECTED);
    }
    return ESP_ERR_INVALID_ARG;
}

static bool keys_saved(void)
{
    static const char *keys[] = {"machine_pri", "machine_pub", "wg_private",
                                 "wg_public",   "disco_pri",   "disco_pub"};
    nvs_handle_t h;
    if (nvs_open("microlink", NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    bool ok = true;
    for (unsigned i = 0; i < sizeof(keys) / sizeof(keys[0]); ++i) {
        size_t len = 0;
        if (nvs_get_blob(h, keys[i], NULL, &len) != ESP_OK || len != 32) {
            ok = false;
            break;
        }
    }
    nvs_close(h);
    return ok;
}

void tailscale_prepare(void)
{
    if (!enabled()) {
        return;
    }
    sanitize_hostname(config_manager_get_device_name(), hostname, sizeof(hostname));
    microlink_config_t cfg = {
        .auth_key = "",
        .device_name = hostname[0] ? hostname : "photoframe",
        .enable_derp = true,
        .enable_stun = true,
        .enable_disco = true,
        .max_peers = CONFIG_ML_MAX_PEERS,
    };
    // init installs process-wide cJSON hooks. Do this before serving requests.
    client = microlink_init(&cfg);
    // The library can fall back to ephemeral keys on a full NVS partition.
    failed = !client || !keys_saved();
    if (failed) {
        ESP_LOGE(TAG, "%s", client ? "Could not save the identity" : "Could not initialize");
    }
}

bool tailscale_wake_needed(bool wifi_connected, rotation_mode_t mode, time_t wake_time,
                           bool ha_configured)
{
    if (!wifi_connected || !enabled()) {
        return false;
    }
    if (ha_configured && tailscale_needed(config_manager_get_ha_url())) {
        return true;
    }
    if (mode != ROTATION_MODE_URL) {
        return false;
    }
    schedule_t *slot = psram_calloc(1, sizeof(*slot));
    if (!slot) {
        return false;
    }
    config_manager_copy_schedule_at(wake_time, slot);
    bool needed = tailscale_needed(slot->url);
    free(slot);
    return needed;
}

void tailscale_start(bool scheduled)
{
    if (!client || failed || !enabled()) {
        return;
    }
    esp_err_t err = microlink_start(client);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not start: %s", esp_err_to_name(err));
        failed = true;
        return;
    }
    // One shared startup budget for HA, the image and its thumbnail.
    wake_deadline = scheduled ? tailscale_now_ms() + 20000 : 0;
    started = true;
}

tailscale_status_t tailscale_status(void)
{
    tailscale_status_t status = {.state = "off"};
    // Even an incomplete set of keys must be erasable.
    status.can_forget = config_manager_get_tailscale() != TAILSCALE_OFF;
    if (config_manager_get_tailscale() == TAILSCALE_FORGET ||
        config_manager_get_tailscale() == TAILSCALE_UNREADABLE) {
        status.state = "erase_failed";
    } else if (config_manager_get_tailscale() == TAILSCALE_ON) {
        if (!enabled()) {
            status.state = "paused";
        } else if (failed) {
            status.state = "error";
        } else if (!client || !started) {
            status.state = "waiting";
        } else {
            microlink_state_t state = microlink_get_state(client);
            uint32_t ip = microlink_get_vpn_ip(client);
            if (state == ML_STATE_NEEDS_LOGIN) {
                const char prefix[] = "https://login.tailscale.com/";
                if (microlink_get_auth_url(client, status.login_url, sizeof(status.login_url)) ==
                        ESP_OK &&
                    strncmp(status.login_url, prefix, sizeof(prefix) - 1) == 0) {
                    status.state = "login";
                } else {
                    status.login_url[0] = 0;
                    status.state = "error";
                }
            } else if (state == ML_STATE_CONNECTED && ip) {
                if (tailscale_has_interface(ip, false)) {
                    status.state = "connected";
                    microlink_ip_to_str(ip, status.ip);
                } else {
                    status.state = "error";
                }
            } else if (state == ML_STATE_AUTH_FAILED || state == ML_STATE_ERROR) {
                status.state = "error";
            } else {
                status.state = "connecting";
            }
        }
    }
    return status;
}

// A tailnet name whose device the client doesn't know, or not yet
#define PEER_UNKNOWN 1U

static bool is_tailnet_name(const char *host, size_t len)
{
    static const char suffix[] = ".ts.net";
    const size_t n = sizeof(suffix) - 1;
    return len > n && strncasecmp(host + len - n, suffix, n) == 0;
}

// host without its trailing dot
static size_t name_len(const char *host)
{
    size_t len = strlen(host);
    return len && host[len - 1] == '.' ? len - 1 : len;
}

bool tailscale_resolve(const char *name, uint32_t *ip)
{
    size_t len = name_len(name);
    char host[256];
    if (config_manager_get_tailscale() == TAILSCALE_OFF || !is_tailnet_name(name, len)) {
        return false;
    }
    *ip = 0;
    if (started && len < sizeof(host)) {
        memcpy(host, name, len);
        host[len] = 0;
        // Read without a lock while the client may be changing its device list
        uint32_t found = microlink_resolve(client, host);
        *ip = found == microlink_resolve(client, host) ? found : 0;
    }
    return true;
}

// The tailnet IPv4 address a URL leads to, 0 for other hosts, PEER_UNKNOWN,
// or UINT32_MAX for a host that can't be parsed
static uint32_t destination(const char *url)
{
    // Preserve legacy CGNAT routes until first opt-in. After that, even a
    // disconnected frame must not send saved tailnet credentials over WiFi.
    if (config_manager_get_tailscale() == TAILSCALE_OFF || !url) {
        return 0;
    }
    const char *host = strstr(url, "://");
    if (!host) {
        return 0;
    }
    host += 3;
    const char *end = host + strcspn(host, "/?#");
    const char *at = memchr(host, '@', end - host);
    if (at) {
        host = at + 1;
    }
    // ESP-IDF strips brackets even for IPv4. Match its host before deciding
    // which interface to use, including when processing Location headers.
    bool bracketed = *host == '[';
    if (bracketed) {
        host++;
    }
    size_t len = strcspn(host, bracketed ? "]/?#" : ":/?#");
    char address[256];
    if (!len || len >= sizeof(address) || (bracketed && host[len] != ']')) {
        return UINT32_MAX;
    }
    memcpy(address, host, len);
    address[len] = 0;
    uint32_t ip;
    if (!bracketed && tailscale_resolve(address, &ip)) {
        return ip ? ip : PEER_UNKNOWN;
    }
    ip = ntohl(inet_addr(address));
    if (bracketed && strchr(address, ':')) {
        struct in6_addr v6;
        if (inet_pton(AF_INET6, address, &v6) != 1) {
            return UINT32_MAX;
        }
        // lwIP's IN6_IS_ADDR_V4MAPPED reads past an in6_addr
        static const uint8_t prefix[12] = {[10] = 0xff, [11] = 0xff};
        if (memcmp(&v6, prefix, sizeof(prefix)) != 0) {
            return 0;
        }
        memcpy(&ip, &v6.s6_addr[12], sizeof(ip));
        ip = ntohl(ip);
    }
    // Tailscale's IPv4 prefix, 100.64.0.0/10.
    return (ip & 0xffc00000U) == 0x64400000U ? ip : 0;
}

bool tailscale_needed(const char *url)
{
    return destination(url) != 0;
}

bool tailscale_manage_redirects(void)
{
    return config_manager_get_tailscale() != TAILSCALE_OFF;
}

void tailscale_location(tailscale_redirect_t *redirect, const char *location)
{
    // ESP-IDF concatenates repeated Location headers. Reject ambiguous targets.
    bool path = location[0] == '/' && location[1] != '/';
    bool absolute =
        strncasecmp(location, "http://", 7) == 0 || strncasecmp(location, "https://", 8) == 0;
    redirect->allowed = !redirect->seen && redirect->source == ROUTE_NORMAL &&
                        (path || (absolute && !tailscale_needed(location)));
    redirect->seen = true;
}

static frame_route_t route_for(const char *url, bool wait)
{
    uint32_t peer = destination(url);
    if (!peer) {
        return ROUTE_NORMAL;
    }
    if (peer == UINT32_MAX || !started || !enabled()) {
        return ROUTE_UNAVAILABLE;
    }
    int64_t deadline = wake_deadline ? wake_deadline : tailscale_now_ms() + 20000;
    int64_t retry = 0;
    for (;;) {
        microlink_state_t state = microlink_get_state(client);
        uint32_t ip = microlink_get_vpn_ip(client);
        // The device list arrives with the connection
        if (peer == PEER_UNKNOWN) {
            peer = destination(url);
        }
        if (state == ML_STATE_CONNECTED && ip && peer != PEER_UNKNOWN) {
            if (tailscale_peer_up(client, peer) && tailscale_has_interface(ip, true)) {
                return ROUTE_TAILSCALE;
            }
            int64_t now = tailscale_now_ms();
            if (wait && now < deadline && now >= retry) {
                tailscale_request_peer(client, peer);
                retry = now + 5000;
            }
        }
        if (!wait || state == ML_STATE_NEEDS_LOGIN || state == ML_STATE_AUTH_FAILED ||
            state == ML_STATE_ERROR || tailscale_now_ms() >= deadline) {
            return ROUTE_UNAVAILABLE;
        }
        tailscale_wait();
    }
}

#else

void tailscale_boot(void) {}
void tailscale_prepare(void) {}
void tailscale_start(bool scheduled) {}
bool tailscale_wake_needed(bool wifi_connected, rotation_mode_t mode, time_t wake_time,
                           bool ha_configured)
{
    return false;
}
bool tailscale_manage_redirects(void)
{
    return false;
}
void tailscale_location(tailscale_redirect_t *redirect, const char *location) {}
bool tailscale_needed(const char *url)
{
    return false;
}
bool tailscale_resolve(const char *name, uint32_t *ip)
{
    return false;
}
static frame_route_t route_for(const char *url, bool wait)
{
    return ROUTE_NORMAL;
}

#endif

frame_route_t tailscale_route(const char *url)
{
    return route_for(url, true);
}

frame_route_t tailscale_notify_route(const char *url, const char *state)
{
    return route_for(url, state && strcmp(state, "online") == 0);
}
