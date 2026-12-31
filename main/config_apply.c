#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "cert_pin.h"
#include "clock_sync.h"
#include "config.h"
#include "config_manager.h"
#include "cron.h"
#include "debug_log.h"
#include "display_manager.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "http_auth.h"
#include "mdns_service.h"
#include "ota_attempt.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "psram.h"
#include "remote_config.h"
#include "storage.h"
#include "url_util.h"
#include "utils.h"
#include "wifi_manager.h"

// Applies a config object from POST /api/config or the image server's push
// (declared in utils.h); split from utils.c so it is host-tested.
static const char *TAG = "utils";

// Consumed by the HTTP handler's failure response
static char last_cert_pin_error[256] = {0};

void utils_set_cert_pin_error(const char *msg)
{
    if (msg) {
        strncpy(last_cert_pin_error, msg, sizeof(last_cert_pin_error) - 1);
        last_cert_pin_error[sizeof(last_cert_pin_error) - 1] = '\0';
    } else {
        last_cert_pin_error[0] = '\0';
    }
}

const char *utils_consume_cert_pin_error(void)
{
    static char out[256];
    strncpy(out, last_cert_pin_error, sizeof(out));
    out[sizeof(out) - 1] = '\0';
    last_cert_pin_error[0] = '\0';
    return out;
}

static char last_config_error[256] = {0};

void utils_set_config_error(const char *msg)
{
    if (msg) {
        ESP_LOGW(TAG, "Config validation failed: %s", msg);
        strncpy(last_config_error, msg, sizeof(last_config_error) - 1);
        last_config_error[sizeof(last_config_error) - 1] = '\0';
    } else {
        last_config_error[0] = '\0';
    }
}

const char *utils_consume_config_error(void)
{
    static char out[256];
    strncpy(out, last_config_error, sizeof(out));
    out[sizeof(out) - 1] = '\0';
    last_config_error[0] = '\0';
    return out;
}

// Validates, persists and activates a POSIX TZ rule; on failure `msg` says why.
// Only the shape is checked: newlib's tzset() silently falls back to UTC.
esp_err_t config_apply_timezone(const char *tz, char *msg, size_t msg_len)
{
    if (tz[0] == '\0') {
        snprintf(msg, msg_len, "Time zone must not be empty");
        return ESP_FAIL;
    }
    for (const unsigned char *p = (const unsigned char *) tz; *p != '\0'; p++) {
        if (*p < 0x20 || *p > 0x7e) {
            snprintf(msg, msg_len, "Time zone must be printable ASCII");
            return ESP_FAIL;
        }
    }
    esp_err_t err = config_manager_set_timezone(tz);
    if (err == ESP_ERR_INVALID_SIZE) {
        snprintf(msg, msg_len, "Time zone is too long (max %d characters)", TIMEZONE_MAX_LEN - 1);
        return ESP_FAIL;
    } else if (err != ESP_OK) {
        snprintf(msg, msg_len, "Failed to save the time zone");
        return ESP_FAIL;
    }
    setenv("TZ", tz, 1);
    tzset();
    return ESP_OK;
}

// Runs the trust decision for an HTTPS URL a change brings in, unless its
// server is the one it replaces or already pinned
static bool trust_new_server(const char *url, const char *before)
{
    if (strncmp(url, "https://", 8) != 0 || (before && url_same_server(url, before)) ||
        config_manager_ca_cert_covers(url)) {
        return true;
    }
    char err_buf[256] = {0};
    if (cert_pin_fetch_and_store(url, err_buf, sizeof(err_buf)) != ESP_OK) {
        ESP_LOGE(TAG, "Cert pin failed, rejecting config: %s", err_buf);
        utils_set_cert_pin_error(err_buf);
        return false;
    }
    return true;
}

static void schedules_error(esp_err_t err)
{
    utils_set_config_error(err == ESP_ERR_INVALID_SIZE
                               ? "The schedules' settings are too large to save; shorten "
                                 "their tokens or headers"
                               : "Failed to save the schedules");
}

// Whether a setter saved; if not, the reason is the config error
static bool saved(esp_err_t err)
{
    if (err != ESP_OK) {
        schedules_error(err);
    }
    return err == ESP_OK;
}

// The pins before a change brings in new servers: a request that then fails
// puts them back
typedef struct {
    void *snapshot;
    uint32_t generation;
} pin_snapshot_t;

// False when the pins couldn't be copied: putting "them" back would lose them
static bool pin_snapshot(pin_snapshot_t *p)
{
    p->snapshot = config_manager_pins_snapshot(&p->generation);
    if (!p->snapshot) {
        utils_set_config_error("Out of memory");
        return false;
    }
    return true;
}

static void pin_settle(pin_snapshot_t *p, bool failed)
{
    config_manager_pins_settle(p->snapshot, p->generation, failed);
}

static bool apply_bt_wake(cJSON *root)
{
    cJSON *enabled = cJSON_GetObjectItem(root, "bt_wake_enabled");
    cJSON *gpio = cJSON_GetObjectItem(root, "bt_wake_gpio");
    cJSON *mode = cJSON_GetObjectItem(root, "bt_wake_mode");
    cJSON *mac = cJSON_GetObjectItem(root, "bt_wake_mac");
    if (!enabled && !gpio && !mode && !mac) {
        return true;
    }
    if ((enabled && !cJSON_IsBool(enabled)) ||
        (gpio && (!cJSON_IsNumber(gpio) || gpio->valuedouble != gpio->valueint)) ||
        (mode && !cJSON_IsString(mode)) || (mac && !cJSON_IsString(mac))) {
        utils_set_config_error("Invalid Bluetooth wake field type");
        return false;
    }
    bool on = cJSON_IsTrue(enabled);
    esp_err_t err =
        config_manager_update_bt_wake(enabled ? &on : NULL, gpio ? &gpio->valueint : NULL,
                                      cJSON_GetStringValue(mode), cJSON_GetStringValue(mac));
    if (err == ESP_ERR_NOT_SUPPORTED) {
        utils_set_config_error("Bluetooth wake is unavailable on this board");
        return false;
    }
    if (err != ESP_OK) {
        utils_set_config_error(err == ESP_ERR_INVALID_ARG
                                   ? "Invalid Bluetooth wake GPIO, mode or module MAC address"
                                   : "Failed to save Bluetooth wake settings");
        return false;
    }
    return true;
}

manager_apply_t config_apply_as_manager(const char *url, uint32_t asked, bool (*apply)(void *),
                                        void *arg)
{
    // Under the owners' lock: a revocation or an edit that finished first holds
    config_manager_lock_writes();
    manager_apply_t r = MANAGER_NOT_ALLOWED;
    if (config_manager_may_manage(url)) {
        r = MANAGER_SUPERSEDED;
        if (config_manager_get_config_edits() == asked) {
            r = MANAGER_APPLIED;
            if (apply(arg)) {
                config_manager_touch_config();
            }
        }
    }
    config_manager_unlock_writes();
    return r;
}

// rotate_schedules (#180). Everything is validated first; a bad list changes
// nothing.
static bool apply_rotate_schedules(cJSON *item)
{
    schedule_t *cur = psram_calloc(MAX_CRON_RULES, sizeof(*cur));
    schedule_t *out = psram_calloc(MAX_CRON_RULES, sizeof(*out));
    if (!cur || !out) {
        free(cur);
        free(out);
        utils_set_config_error("Out of memory");
        return false;
    }
    int cur_n = config_manager_copy_schedules(cur);
    pin_snapshot_t pin;
    if (!pin_snapshot(&pin)) {
        free(cur);
        free(out);
        return false;
    }
    char err[128];
    int n = schedules_from_json(item, cur, cur_n, out, MAX_CRON_RULES, err, sizeof(err));
    bool ok = n > 0;
    if (!ok) {
        utils_set_config_error(err);
    }
    for (int i = 0; ok && i < n; i++) {
        if (out[i].source == RULE_SOURCE_STORAGE && !storage_has_persistent_storage()) {
            utils_set_config_error("This frame has no storage to rotate from");
            ok = false;
        }
    }
    // Room for the new servers' pins beside the ones this list keeps; the
    // others go once it's stored
    if (ok) {
        const char *urls[MAX_CRON_RULES];
        for (int i = 0; i < n; i++) {
            urls[i] = out[i].url;
        }
        config_manager_keep_pins_for(urls, n);
    }
    // A server some schedule already uses was trusted then (a new schedule
    // starts from the previous one's URL)
    for (int i = 0; ok && i < n; i++) {
        const char *before = NULL;
        for (int c = 0; c < cur_n && !before; c++) {
            if (cur[c].url[0] != '\0' && url_same_server(out[i].url, cur[c].url)) {
                before = cur[c].url;
            }
        }
        ok = trust_new_server(out[i].url, before);
    }
    if (ok) {
        esp_err_t set = config_manager_set_schedules(out, n);
        if (set != ESP_OK) {
            schedules_error(set);
            ok = false;
        }
    }
    pin_settle(&pin, !ok);
    free(cur);
    free(out);
    if (ok) {
        power_manager_reset_rotate_timer();
    }
    return ok;
}

// Rotation schedule: an array of cron expressions. Every rule is validated
// before any is applied; a bad one leaves the existing schedule alone.
static bool apply_rotate_cron(cJSON *item)
{
    int count = cJSON_GetArraySize(item);
    if (count > MAX_CRON_RULES) {
        char msg[64];
        snprintf(msg, sizeof(msg), "Too many schedule rules (max %d)", MAX_CRON_RULES);
        utils_set_config_error(msg);
        return false;
    }
    // An empty schedule would fall back to hourly and can't survive a reboot;
    // turning auto_rotate off is the way to stop rotating.
    if (count == 0) {
        utils_set_config_error("Schedule must contain at least one rule");
        return false;
    }
    const char *rules[MAX_CRON_RULES];
    int n = 0;
    cJSON *el;
    cJSON_ArrayForEach(el, item)
    {
        if (!cJSON_IsString(el)) {
            utils_set_config_error("Schedule rule must be a string");
            return false;
        }
        const char *expr = cJSON_GetStringValue(el);
        if (strlen(expr) >= CRON_RULE_MAX_LEN) {
            utils_set_config_error("Cron expression too long");
            return false;
        }
        cron_rule_t tmp;
        if (!cron_parse(expr, &tmp)) {
            char msg[96];
            snprintf(msg, sizeof(msg), "Invalid cron expression: %s", expr);
            utils_set_config_error(msg);
            return false;
        }
        if (n < MAX_CRON_RULES) {
            rules[n++] = expr;
        }
    }
    if (!saved(config_manager_set_cron_rules(rules, n))) {
        return false;
    }
    power_manager_reset_rotate_timer();
    return true;
}

// The device-wide settings of firmware before rotate_schedules, each set on
// every schedule. One equal to what GET reports (the first schedule's) is
// skipped: older clients send their whole form back, so a rename would
// otherwise copy schedule 1 onto every schedule.
static bool apply_legacy_rotation(cJSON *root)
{
    // What GET reported, taken before a rule change can remove the first
    // schedule (codex review); on the heap, as the task stacks are small
    struct {
        rotation_mode_t mode;
        sd_rotation_mode_t order;
        bool save;
        char url[IMAGE_URL_MAX_LEN];
        char token[ACCESS_TOKEN_MAX_LEN];
        char key[HTTP_HEADER_KEY_MAX_LEN];
        char value[HTTP_HEADER_VALUE_MAX_LEN];
    } *was = psram_calloc(1, sizeof(*was));
    if (!was) {
        return false;
    }
    was->mode = config_manager_get_rotation_mode();
    was->order = config_manager_get_sd_rotation_mode();
    was->save = config_manager_get_save_downloaded_images();
    snprintf(was->url, sizeof(was->url), "%s", config_manager_get_image_url());
    snprintf(was->token, sizeof(was->token), "%s", config_manager_get_access_token());
    snprintf(was->key, sizeof(was->key), "%s", config_manager_get_http_header_key());
    snprintf(was->value, sizeof(was->value), "%s", config_manager_get_http_header_value());

    bool ok = true;
    cJSON *item = cJSON_GetObjectItem(root, "rotate_cron");
    cJSON *interval = cJSON_GetObjectItem(root, "rotate_interval");
    if (item && cJSON_IsArray(item)) {
        ok = apply_rotate_cron(item);
    } else if (interval && cJSON_IsNumber(interval)) {
        // Backward compatibility: convert a legacy interval to a cron rule.
        ok = saved(config_manager_set_cron_rules_from_interval(interval->valueint)) && ok;
        power_manager_reset_rotate_timer();
    }

    item = cJSON_GetObjectItem(root, "rotation_mode");
    if (item && cJSON_IsString(item)) {
        const char *mode_str = cJSON_GetStringValue(item);
        rotation_mode_t mode =
            strcmp(mode_str, "url") == 0 ? ROTATION_MODE_URL : ROTATION_MODE_STORAGE;
        // "sdcard" is the old name for "storage"; without storage it stays put
        if (mode != was->mode) {
            esp_err_t err = config_manager_set_rotation_mode(mode);
            ok = (err == ESP_ERR_NOT_SUPPORTED || saved(err)) && ok;
        }
    }

    item = cJSON_GetObjectItem(root, "sd_rotation_mode");
    if (item && cJSON_IsString(item)) {
        sd_rotation_mode_t mode = strcmp(cJSON_GetStringValue(item), "sequential") == 0
                                      ? SD_ROTATION_SEQUENTIAL
                                      : SD_ROTATION_RANDOM;
        if (mode != was->order) {
            ok = saved(config_manager_set_sd_rotation_mode(mode)) && ok;
        }
    }

    // Set on every schedule; a server other than the first schedule's gets
    // the trust decision
    item = cJSON_GetObjectItem(root, "image_url");
    bool url_set = false;
    const char *cur_url = was->url;
    const char *sent = item && cJSON_IsString(item) ? cJSON_GetStringValue(item) : NULL;
    // Stored in the schedules, whose loader takes "" or http(s):// only
    // (codex review)
    if (sent && sent[0] != '\0' && strncmp(sent, "http://", 7) != 0 &&
        strncmp(sent, "https://", 8) != 0) {
        utils_set_config_error("Image URL must start with http:// or https://");
        ok = false;
    } else if (sent && strcmp(sent, cur_url) != 0) {
        const char *new_url = sent;
        pin_snapshot_t pin;
        if (!pin_snapshot(&pin)) {
            ok = false;
        } else {
            // Every schedule takes the URL: only its server's pin counts
            const char *only[1] = {new_url};
            config_manager_keep_pins_for(only, 1);
            bool set =
                trust_new_server(new_url, cur_url) && saved(config_manager_set_image_url(new_url));
            pin_settle(&pin, !set);
            ok = set && ok;
            url_set = set;
        }
    }

    const struct {
        const char *key;
        esp_err_t (*set)(const char *);
        const char *was;
    } strs[] = {
        {"access_token", config_manager_set_access_token, was->token},
        {"http_header_key", config_manager_set_http_header_key, was->key},
        {"http_header_value", config_manager_set_http_header_value, was->value},
    };
    for (size_t i = 0; i < sizeof(strs) / sizeof(strs[0]); i++) {
        item = cJSON_GetObjectItem(root, strs[i].key);
        // A new URL takes its credentials along to every schedule
        if (item && cJSON_IsString(item) &&
            (url_set || strcmp(cJSON_GetStringValue(item), strs[i].was) != 0)) {
            ok = saved(strs[i].set(cJSON_GetStringValue(item))) && ok;
        }
    }

    item = cJSON_GetObjectItem(root, "save_downloaded_images");
    if (item && cJSON_IsBool(item) && cJSON_IsTrue(item) != was->save) {
        ok = saved(config_manager_set_save_downloaded_images(cJSON_IsTrue(item))) && ok;
    }
    free(was);
    return ok;
}

// The HTTP task and a server push on the rotation task apply one at a time:
// a schedule edit reads, merges and saves, and must not undo the other's
esp_err_t apply_config_from_json(cJSON *root, bool from_remote)
{
    config_manager_lock_writes();
    esp_err_t err = apply_config_from_json_locked(root, from_remote);
    // Under the lock, so a server's payload asked for before it sees the edit
    if (err == ESP_OK && !from_remote) {
        config_manager_touch_config();
    }
    config_manager_unlock_writes();
    return err;
}

esp_err_t apply_config_from_json_locked(cJSON *root, bool from_remote)
{
    cJSON *item;
    // A rejected field is reported (last message wins); the rest still apply.
    bool had_error = false;

    if (from_remote) {
        // A server push may not move the frame to another network, DNS or clock
        // source, or change its Bluetooth wiring; that's the owner's call.
        cJSON *child = root->child;
        while (child) {
            cJSON *next = child->next;
            if (child->string && remote_config_key_is_owner_only(child->string)) {
                ESP_LOGW(TAG, "Ignoring %s in server-pushed config", child->string);
                cJSON_Delete(cJSON_DetachItemViaPointer(root, child));
            }
            child = next;
        }
    }

    // General
    item = cJSON_GetObjectItem(root, "device_name");
    if (item && cJSON_IsString(item)) {
        const char *new_name = cJSON_GetStringValue(item);
        const char *current_name = config_manager_get_device_name();
        if (strcmp(new_name, current_name) != 0) {
            config_manager_set_device_name(new_name);
            mdns_service_update_hostname();
            wifi_manager_update_hostname();
        }
    }

    item = cJSON_GetObjectItem(root, "display_orientation");
    if (item && cJSON_IsString(item)) {
        const char *orient_str = cJSON_GetStringValue(item);
        if (strcmp(orient_str, "portrait") == 0) {
            config_manager_set_display_orientation(DISPLAY_ORIENTATION_PORTRAIT);
        } else {
            config_manager_set_display_orientation(DISPLAY_ORIENTATION_LANDSCAPE);
        }
    }

    item = cJSON_GetObjectItem(root, "display_rotation_deg");
    if (item && cJSON_IsNumber(item)) {
        int deg = item->valueint;
        // 90/270 would swap Paint's dimensions, which .epdgz payloads can't
        // represent; portrait mounting uses display_orientation.
        if (deg == 0 || deg == 180) {
            config_manager_set_display_rotation_deg(deg);
            display_manager_initialize_paint();
        } else {
            utils_set_config_error("Display rotation must be 0 or 180 degrees");
            had_error = true;
        }
    }

    item = cJSON_GetObjectItem(root, "timezone");
    if (item && cJSON_IsString(item)) {
        char msg[64];
        if (config_apply_timezone(cJSON_GetStringValue(item), msg, sizeof(msg)) != ESP_OK) {
            utils_set_config_error(msg);
            had_error = true;
        }
    }

    // Network (#43). Addresses are validated so a typo can't strand the frame.
    // They apply on the next connect, so they are stored before WiFi is joined.
    //
    // Clients send only changed fields, so store each address that is present
    // ("" = not set) and validate the effective set when switching to static.
    // Remote sync mirrors back blank static fields from a DHCP device.
    esp_ip4_addr_t parsed;
    item = cJSON_GetObjectItem(root, "static_ip");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static IP address");
            had_error = true;
        } else {
            config_manager_set_static_ip(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "static_netmask");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static netmask");
            had_error = true;
        } else {
            config_manager_set_static_netmask(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "static_gateway");
    if (item && cJSON_IsString(item)) {
        const char *addr = cJSON_GetStringValue(item);
        if (addr[0] != '\0' && esp_netif_str_to_ip4(addr, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid static gateway");
            had_error = true;
        } else {
            config_manager_set_static_gateway(addr);
        }
    }

    item = cJSON_GetObjectItem(root, "ip_mode");
    if (item && cJSON_IsString(item)) {
        bool want_static = (strcmp(cJSON_GetStringValue(item), "static") == 0);
        if (want_static) {
            bool static_ok = true;
            if (esp_netif_str_to_ip4(config_manager_get_static_ip(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static IP address");
                had_error = true;
                static_ok = false;
            }
            if (esp_netif_str_to_ip4(config_manager_get_static_netmask(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static netmask");
                had_error = true;
                static_ok = false;
            }
            if (esp_netif_str_to_ip4(config_manager_get_static_gateway(), &parsed) != ESP_OK) {
                utils_set_config_error("Invalid static gateway");
                had_error = true;
                static_ok = false;
            }
            // Leave ip_mode alone unless all three addresses are usable
            if (static_ok) {
                config_manager_set_ip_mode(IP_MODE_STATIC);
            }
        } else {
            config_manager_set_ip_mode(IP_MODE_DHCP);
        }
    }

    item = cJSON_GetObjectItem(root, "dns_server");
    if (item && cJSON_IsString(item)) {
        const char *dns = cJSON_GetStringValue(item);
        if (dns[0] != '\0' && esp_netif_str_to_ip4(dns, &parsed) != ESP_OK) {
            utils_set_config_error("Invalid DNS server address");
            had_error = true;
        } else {
            config_manager_set_dns_server(dns);
        }
    }

    // WiFi. Not on a hotspot frame: joining a network would take its hotspot
    // down; POST /api/wifi/mode switches it to a network (#90).
    cJSON *wifi_ssid_obj = cJSON_GetObjectItem(root, "wifi_ssid");
    cJSON *wifi_password_obj = cJSON_GetObjectItem(root, "wifi_password");
    if (wifi_ssid_obj && cJSON_IsString(wifi_ssid_obj) &&
        config_manager_get_wifi_op_mode() == WIFI_OP_MODE_STA) {
        const char *new_ssid = cJSON_GetStringValue(wifi_ssid_obj);
        const char *new_password = NULL;
        if (wifi_password_obj && cJSON_IsString(wifi_password_obj) &&
            strlen(cJSON_GetStringValue(wifi_password_obj)) > 0) {
            new_password = cJSON_GetStringValue(wifi_password_obj);
        }

        const char *current_ssid = config_manager_get_wifi_ssid();
        if (strcmp(new_ssid, current_ssid) != 0 || new_password != NULL) {
            if (new_password == NULL) {
                new_password = config_manager_get_wifi_password();
            }

            ESP_LOGI(TAG, "WiFi credentials changed, testing connection to: %s", new_ssid);

            esp_err_t err = wifi_manager_connect(new_ssid, new_password);
            if (err == ESP_OK) {
                if (config_manager_set_wifi_credentials(new_ssid, new_password) == ESP_OK) {
                    ESP_LOGI(TAG, "Successfully connected and saved WiFi credentials");
                } else {
                    utils_set_config_error("Failed to save the WiFi network");
                    had_error = true;
                }
            } else {
                ESP_LOGW(TAG, "Failed to connect to new WiFi, reverting to previous credentials");
                wifi_manager_connect(current_ssid, config_manager_get_wifi_password());
                utils_set_config_error(
                    "Failed to connect to WiFi network. Please check SSID and password.");
                had_error = true;
            }
        }
    }

    item = cJSON_GetObjectItem(root, "ntp_server");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ntp_server(cJSON_GetStringValue(item));
        clock_sync_forget_try();
        periodic_tasks_force_run(SNTP_TASK_NAME);
        periodic_tasks_check_and_run();
    }

    // Device API password (#130); "" disables it and GET /api/config never
    // echoes it. A server push never passed the password gate, so it may not
    // change it. Over-long ones are refused rather than truncated, which would
    // lock the owner out.
    item = cJSON_GetObjectItem(root, "http_password");
    if (item && from_remote) {
        ESP_LOGW(TAG, "Ignoring http_password in server-pushed config");
    } else if (item && cJSON_IsString(item)) {
        esp_err_t pw_err = config_manager_set_http_password(cJSON_GetStringValue(item));
        if (pw_err == ESP_ERR_INVALID_SIZE) {
            utils_set_config_error("Device password is too long (max 63 bytes)");
            had_error = true;
        } else if (pw_err != ESP_OK) {
            utils_set_config_error("Failed to save the device password");
            had_error = true;
        } else {
            // Lockouts earned against the old password shouldn't outlive it.
            http_auth_limiter_reset();
        }
    }

    // Home Assistant
    item = cJSON_GetObjectItem(root, "ha_url");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ha_url(cJSON_GetStringValue(item));
    }
    item = cJSON_GetObjectItem(root, "status_url");
    if (item && cJSON_IsString(item)) {
        esp_err_t url_err = config_manager_set_status_url(cJSON_GetStringValue(item));
        if (url_err != ESP_OK) {
            utils_set_config_error(url_err == ESP_ERR_INVALID_ARG
                                       ? "Status update URL must start with http:// or https:// "
                                         "and have at most 255 characters"
                                       : "Failed to save the status update URL");
            had_error = true;
        }
    }

    // Auto Rotate
    item = cJSON_GetObjectItem(root, "auto_rotate");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_auto_rotate(cJSON_IsTrue(item));
        power_manager_reset_rotate_timer();
    }

    // rotate_schedules (#180) carries every source setting; next to it the
    // device-wide keys of older firmware are ignored. Alone they are the API's
    // older form (Home Assistant, the app) and set every schedule, but not the
    // image server's: it must take the schedules, not push the old form.
    static const char *const legacy_keys[] = {
        "rotate_cron",      "rotate_interval",   "rotation_mode",
        "sd_rotation_mode", "image_url",         "access_token",
        "http_header_key",  "http_header_value", "save_downloaded_images",
    };
    cJSON *schedules = cJSON_GetObjectItem(root, "rotate_schedules");
    bool has_legacy = false;
    for (size_t i = 0; i < sizeof(legacy_keys) / sizeof(legacy_keys[0]); i++) {
        has_legacy = has_legacy || cJSON_GetObjectItem(root, legacy_keys[i]);
    }
    if (schedules) {
        if (!apply_rotate_schedules(schedules)) {
            had_error = true;
        }
    } else if (from_remote && has_legacy) {
        utils_set_config_error("The image server must send rotate_schedules");
        had_error = true;
    } else if (has_legacy && !apply_legacy_rotation(root)) {
        had_error = true;
    }

    // Power
    item = cJSON_GetObjectItem(root, "deep_sleep_enabled");
    if (item && cJSON_IsBool(item)) {
        power_manager_set_deep_sleep_enabled(cJSON_IsTrue(item));
    }

    if (!apply_bt_wake(root)) {
        had_error = true;
    }

    // Low battery badge
    item = cJSON_GetObjectItem(root, "low_battery_indicator");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_low_battery_indicator(cJSON_IsTrue(item));
    }
    item = cJSON_GetObjectItem(root, "low_battery_threshold");
    if (item && cJSON_IsNumber(item)) {
        if (item->valueint >= LOW_BATTERY_THRESHOLD_MIN &&
            item->valueint <= LOW_BATTERY_THRESHOLD_MAX) {
            config_manager_set_low_battery_threshold(item->valueint);
        } else {
            utils_set_config_error("Low battery threshold must be between 5 and 50 percent");
            had_error = true;
        }
    }

    // AI API Keys
    item = cJSON_GetObjectItem(root, "openai_api_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_openai_api_key(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "google_api_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_google_api_key(cJSON_GetStringValue(item));
    }

    // Firmware updates. Only /api/ota/channel can switch the channel and clear its offer.
    item = cJSON_GetObjectItem(root, "auto_update");
    if (item && cJSON_IsBool(item)) {
        const bool on = cJSON_IsTrue(item);
        if (on && !config_manager_get_auto_update()) {
            // Don't wait for a day-old check that only looked, or count its tries
            ota_attempt_reset();
            periodic_tasks_force_run(OTA_CHECK_TASK_NAME);
        }
        config_manager_set_auto_update(on);
    }

    // Debugging
    item = cJSON_GetObjectItem(root, "debug_log_enabled");
    if (item && cJSON_IsBool(item)) {
        debug_log_set_enabled(cJSON_IsTrue(item));
    }
    return had_error ? ESP_FAIL : ESP_OK;
}
