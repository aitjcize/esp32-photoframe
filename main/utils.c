#include "utils.h"

#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "board_hal.h"
#include "cJSON.h"
#include "cert_pin.h"
#include "color_palette.h"
#include "config.h"
#include "config_manager.h"
#include "cron.h"
#include "debug_log.h"
#include "display_flow.h"
#include "display_manager.h"
#include "esp_app_desc.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "http_auth.h"
#include "image_processor.h"
#include "mbedtls/x509.h"
#include "mdns_service.h"
#include "nvs.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "processing_settings.h"
#include "storage.h"
#include "wifi_manager.h"

static const char *TAG = "utils";

// Last image fetch error, shown on the auto-rotate UI. Persisted to NVS so it
// survives deep sleep — a fetch fails right before the device sleeps again, and
// the in-memory copy would otherwise be lost by the next boot.
static char last_fetch_error[256] = {0};
static bool last_fetch_error_loaded = false;

static void last_fetch_error_load(void)
{
    if (last_fetch_error_loaded) {
        return;
    }
    last_fetch_error_loaded = true;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle) == ESP_OK) {
        size_t len = sizeof(last_fetch_error);
        if (nvs_get_str(nvs_handle, NVS_LAST_FETCH_ERROR_KEY, last_fetch_error, &len) != ESP_OK) {
            last_fetch_error[0] = '\0';
        }
        nvs_close(nvs_handle);
    }
}

void utils_set_last_fetch_error(const char *error)
{
    last_fetch_error_load();  // make sure the current value is known before diffing

    char next[sizeof(last_fetch_error)];
    if (error) {
        strncpy(next, error, sizeof(next) - 1);
        next[sizeof(next) - 1] = '\0';
    } else {
        next[0] = '\0';
    }

    if (strcmp(next, last_fetch_error) == 0) {
        return;  // unchanged — avoid a redundant NVS write on every rotation
    }
    strcpy(last_fetch_error, next);

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (last_fetch_error[0] != '\0') {
            nvs_set_str(nvs_handle, NVS_LAST_FETCH_ERROR_KEY, last_fetch_error);
        } else {
            nvs_erase_key(nvs_handle, NVS_LAST_FETCH_ERROR_KEY);
        }
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

const char *utils_get_last_fetch_error(void)
{
    last_fetch_error_load();
    return last_fetch_error;
}

// Seconds the server asked us to stay awake after rotating (X-Post-Rotate-Wait-Sec
// on the image response) so it can pull our config. Set by the image fetch's HTTP
// event handler, read by the wake flow. Reset at the start of each fetch.
static int post_rotate_wait_sec = 0;

int utils_get_post_rotate_wait_sec(void)
{
    return post_rotate_wait_sec;
}

// Last cert pin error (transient, consumed by HTTP handler on failure response)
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

// Last config-validation error (transient, consumed by HTTP handler on failure)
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
// Only the shape of the rule is checked. newlib's tzset() reports nothing
// when it can't parse one (it quietly falls back to UTC), and a POSIX parser
// here would only disagree with it in the corners. What is rejected is wrong
// under any grammar: an empty rule, control or non-ASCII bytes, and a rule
// the device would have to truncate.
static esp_err_t apply_timezone(const char *tz, char *msg, size_t msg_len)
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
    // An empty schedule is ambiguous (it would silently fall back to
    // hourly rotation, and the empty set can't be restored after a
    // reboot). Turning auto_rotate off is the way to stop rotating.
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
    config_manager_set_cron_rules(rules, n);
    power_manager_reset_rotate_timer();
    return true;
}

esp_err_t apply_config_from_json(cJSON *root, bool from_remote)
{
    cJSON *item;
    // The fields are independent: a rejected one is reported through
    // utils_set_config_error (the last message wins) and the rest still apply.
    bool had_error = false;

    if (from_remote) {
        // The image server's push (X-Config-Payload, from whatever server the
        // image URL names) sets what that server manages. Moving the frame to
        // another network, DNS server, clock source or Home Assistant is the
        // owner's call, made on the frame itself.
        static const char *const owner_only[] = {
            "wifi_ssid",      "wifi_password", "ip_mode",    "static_ip", "static_netmask",
            "static_gateway", "dns_server",    "ntp_server", "ha_url",
        };
        for (size_t i = 0; i < sizeof(owner_only) / sizeof(owner_only[0]); i++) {
            if (cJSON_GetObjectItem(root, owner_only[i])) {
                ESP_LOGW(TAG, "Ignoring %s in server-pushed config", owner_only[i]);
                cJSON_DeleteItemFromObject(root, owner_only[i]);
            }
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

    item = cJSON_GetObjectItem(root, "timezone");
    if (item && cJSON_IsString(item)) {
        char msg[64];
        if (apply_timezone(cJSON_GetStringValue(item), msg, sizeof(msg)) != ESP_OK) {
            utils_set_config_error(msg);
            had_error = true;
        }
    }

    // Advanced network settings (#43): custom NTP server, static IP and DNS
    // override. Addresses are validated before persisting so a typo can't
    // strand the frame on an unreachable address; IP settings apply on the
    // next connect (reboot/wake).
    item = cJSON_GetObjectItem(root, "ntp_server");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ntp_server(cJSON_GetStringValue(item));
        periodic_tasks_force_run(SNTP_TASK_NAME);
        periodic_tasks_check_and_run();
    }

    // Clients PATCH only changed fields, so each static address may arrive on
    // its own (edited while already in static mode) or be absent when the
    // request merely flips ip_mode. Store what's present, then a switch to
    // static validates the effective (request-or-stored) values as a set.
    // An empty string is accepted as "not set" (remote sync mirrors back the
    // full config, including blank static fields on a DHCP device); switching
    // to static mode below still validates the effective set.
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

    // WiFi
    cJSON *wifi_ssid_obj = cJSON_GetObjectItem(root, "wifi_ssid");
    cJSON *wifi_password_obj = cJSON_GetObjectItem(root, "wifi_password");
    if (wifi_ssid_obj && cJSON_IsString(wifi_ssid_obj)) {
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
                config_manager_set_wifi_ssid(new_ssid);
                if (wifi_password_obj && cJSON_IsString(wifi_password_obj) &&
                    strlen(cJSON_GetStringValue(wifi_password_obj)) > 0) {
                    config_manager_set_wifi_password(new_password);
                }
                ESP_LOGI(TAG, "Successfully connected and saved WiFi credentials");
            } else {
                ESP_LOGW(TAG, "Failed to connect to new WiFi, reverting to previous credentials");
                wifi_manager_connect(current_ssid, config_manager_get_wifi_password());
                utils_set_config_error(
                    "Failed to connect to WiFi network. Please check SSID and password.");
                had_error = true;
            }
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
        // Only 0 and 180 are supported: 90/270 swap Paint's logical
        // dimensions, which the panel-size decode paths and dimensionless
        // .epdgz payloads cannot represent (portrait mounting is handled by
        // display_orientation instead)
        if (deg == 0 || deg == 180) {
            config_manager_set_display_rotation_deg(deg);
            display_manager_initialize_paint();
        } else {
            utils_set_config_error("Display rotation must be 0 or 180 degrees");
            had_error = true;
        }
    }

    // Applied at the next refresh; the frame buffer itself is never mirrored
    item = cJSON_GetObjectItem(root, "display_mirror");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_display_mirror(cJSON_IsTrue(item));
    }

    // Takes effect at the next daily update check
    item = cJSON_GetObjectItem(root, "auto_update");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_auto_update(cJSON_IsTrue(item));
    }

    // Auto Rotate
    item = cJSON_GetObjectItem(root, "auto_rotate");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_auto_rotate(cJSON_IsTrue(item));
        power_manager_reset_rotate_timer();
    }

    item = cJSON_GetObjectItem(root, "rotate_cron");
    if (item && cJSON_IsArray(item)) {
        if (!apply_rotate_cron(item)) {
            had_error = true;
        }
    } else {
        // Backward compatibility: convert a legacy interval to a cron rule.
        item = cJSON_GetObjectItem(root, "rotate_interval");
        if (item && cJSON_IsNumber(item)) {
            config_manager_set_cron_rules_from_interval(item->valueint);
            power_manager_reset_rotate_timer();
        }
    }

    item = cJSON_GetObjectItem(root, "rotation_mode");
    if (item && cJSON_IsString(item)) {
        const char *mode_str = cJSON_GetStringValue(item);
        rotation_mode_t mode = ROTATION_MODE_STORAGE;
        if (strcmp(mode_str, "url") == 0)
            mode = ROTATION_MODE_URL;
        // Backwards compatibility: accept "sdcard" as alias for "storage"
        if (strcmp(mode_str, "sdcard") == 0)
            mode = ROTATION_MODE_STORAGE;
        config_manager_set_rotation_mode(mode);
    }

    // Auto Rotate - SDCARD
    item = cJSON_GetObjectItem(root, "sd_rotation_mode");
    if (item && cJSON_IsString(item)) {
        const char *mode_str = cJSON_GetStringValue(item);
        sd_rotation_mode_t mode =
            (strcmp(mode_str, "sequential") == 0) ? SD_ROTATION_SEQUENTIAL : SD_ROTATION_RANDOM;
        config_manager_set_sd_rotation_mode(mode);
    }

    // Auto Rotate - URL (with auto-pinning)
    item = cJSON_GetObjectItem(root, "image_url");
    if (item && cJSON_IsString(item)) {
        const char *new_url = cJSON_GetStringValue(item);
        const char *cur_url = config_manager_get_image_url();
        if (!cur_url)
            cur_url = "";

        bool new_is_https = (strncmp(new_url, "https://", 8) == 0);
        bool cur_is_https = (strncmp(cur_url, "https://", 8) == 0);
        bool url_changed = (strcmp(new_url, cur_url) != 0);

        if (url_changed) {
            if (new_is_https) {
                char err_buf[256] = {0};
                esp_err_t pin_ret = cert_pin_fetch_and_store(new_url, err_buf, sizeof(err_buf));
                if (pin_ret != ESP_OK) {
                    ESP_LOGE(TAG, "Cert pin failed, rejecting config: %s", err_buf);
                    utils_set_cert_pin_error(err_buf);
                    had_error = true;
                } else {
                    config_manager_set_image_url(new_url);
                }
            } else {
                if (cur_is_https) {
                    // Downgrading to HTTP/empty: clear the pinned cert
                    cert_pin_clear();
                }
                config_manager_set_image_url(new_url);
            }
        }
    }

    item = cJSON_GetObjectItem(root, "access_token");
    if (item && cJSON_IsString(item)) {
        config_manager_set_access_token(cJSON_GetStringValue(item));
    }

    // Optional password for the device's own HTTP API (#130). Send "" to
    // disable it again. Never echoed back by GET /api/config.
    // Refuse an over-long one rather than store a truncated prefix: the owner
    // would then be locked out by the very password they typed.
    // Only a client that already passed the password gate may change it. The
    // image server's config push arrives on the frame's own outbound request,
    // with no such check, so a compromised or misconfigured server must not
    // be able to lock the owner out or quietly open the device.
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

    item = cJSON_GetObjectItem(root, "http_header_key");
    if (item && cJSON_IsString(item)) {
        config_manager_set_http_header_key(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "http_header_value");
    if (item && cJSON_IsString(item)) {
        config_manager_set_http_header_value(cJSON_GetStringValue(item));
    }

    item = cJSON_GetObjectItem(root, "save_downloaded_images");
    if (item && cJSON_IsBool(item)) {
        config_manager_set_save_downloaded_images(cJSON_IsTrue(item));
    }

    // Home Assistant
    item = cJSON_GetObjectItem(root, "ha_url");
    if (item && cJSON_IsString(item)) {
        config_manager_set_ha_url(cJSON_GetStringValue(item));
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

    // Power
    item = cJSON_GetObjectItem(root, "deep_sleep_enabled");
    if (item && cJSON_IsBool(item)) {
        power_manager_set_deep_sleep_enabled(cJSON_IsTrue(item));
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

    // Debugging
    item = cJSON_GetObjectItem(root, "debug_log_enabled");
    if (item && cJSON_IsBool(item)) {
        debug_log_set_enabled(cJSON_IsTrue(item));
    }
    return had_error ? ESP_FAIL : ESP_OK;
}

// Context for HTTP event handler
typedef struct {
    FILE *file;
    int total_read;
    char *content_type;
    char *thumbnail_url;     // Optional thumbnail URL from X-Thumbnail-URL header
    char *config_payload;    // Optional config JSON from X-Config-Payload header
    char *etag;              // Optional ETag buffer (HTTP_ETAG_MAX_LEN bytes) for 304 caching
    bool tls_verify_failed;  // The server's certificate was rejected by this attempt's trust anchor
} download_context_t;

// HTTP event handler to write data to file
static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    download_context_t *ctx = (download_context_t *) evt->user_data;

    switch (evt->event_id) {
    case HTTP_EVENT_ERROR: {
        // esp_http_client folds every TLS failure into ESP_ERR_HTTP_CONNECT;
        // the esp-tls error handle still says whether it was the certificate.
        int mbedtls_code = 0;
        int verify_flags = 0;
        esp_tls_get_and_clear_last_error((esp_tls_error_handle_t) evt->data, &mbedtls_code,
                                         &verify_flags);
        if (verify_flags != 0 || mbedtls_code == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED) {
            ctx->tls_verify_failed = true;
        }
        break;
    }
    case HTTP_EVENT_ON_DATA:
        if (ctx->file) {
            fwrite(evt->data, 1, evt->data_len, ctx->file);
            ctx->total_read += evt->data_len;
            // The SD write path busy-polls SPI; on a fast link this handler
            // can run back-to-back for seconds, and together with another
            // busy task it starves the IDLE watchdog. Yield at every 32 KB
            // boundary so the idle task gets a window.
            if ((ctx->total_read >> 15) != ((ctx->total_read - evt->data_len) >> 15)) {
                vTaskDelay(1);
            }
        }
        break;
    case HTTP_EVENT_ON_HEADER:
        if (strcasecmp(evt->header_key, "Content-Type") == 0) {
            snprintf(ctx->content_type, 128, "%s", evt->header_value);
        } else if (strcasecmp(evt->header_key, "X-Thumbnail-URL") == 0) {
            // Capture thumbnail URL if provided by server (case-insensitive)
            if (ctx->thumbnail_url && strlen(evt->header_value) > 0) {
                strncpy(ctx->thumbnail_url, evt->header_value, 511);
                ctx->thumbnail_url[511] = '\0';
                ESP_LOGI(TAG, "Thumbnail URL provided: %s", ctx->thumbnail_url);
            }
        } else if (strcasecmp(evt->header_key, "X-Config-Payload") == 0) {
            // Capture config payload for remote sync
            if (ctx->config_payload && strlen(evt->header_value) > 0) {
                strncpy(ctx->config_payload, evt->header_value, 2047);
                ctx->config_payload[2047] = '\0';
                ESP_LOGI(TAG, "Config payload received from server");
            }
        } else if (strcasecmp(evt->header_key, "X-Post-Rotate-Wait-Sec") == 0) {
            // Server wants us to stay awake after rotating so it can pull our
            // config. Clamp to our own maximum regardless of what it asks for.
            int wait = atoi(evt->header_value);
            if (wait < 0) {
                wait = 0;
            } else if (wait > POST_ROTATE_WAIT_MAX_SEC) {
                wait = POST_ROTATE_WAIT_MAX_SEC;
            }
            post_rotate_wait_sec = wait;
            ESP_LOGI(TAG, "Server requested post-rotate wait: %d s", wait);
        } else if (strcasecmp(evt->header_key, "ETag") == 0) {
            if (ctx->etag) {
                strncpy(ctx->etag, evt->header_value, HTTP_ETAG_MAX_LEN - 1);
                ctx->etag[HTTP_ETAG_MAX_LEN - 1] = '\0';
            }
        }
        break;
    default:
        break;
    }
    return ESP_OK;
}

// Download `url` into CURRENT_UPLOAD_PATH with retries. On HTTP 304 sets
// *not_modified and returns ESP_OK with nothing downloaded. On success,
// detects the image format (falling back to the Content-Type header) and
// hands out the optional thumbnail URL and remote-config payload the server
// sent along, and the response ETag (heap strings, caller frees; NULL/empty
// when absent).
static esp_err_t fetch_perform_download(const char *url, rotation_trigger_t trigger,
                                        bool *not_modified, image_format_t *format,
                                        char **thumbnail_url_out, char **config_payload_out,
                                        char **etag_out)
{
    // Reset per-fetch; the HTTP event handler sets it if the server sends the
    // X-Post-Rotate-Wait-Sec header (on either a 200 or a 304 response).
    post_rotate_wait_sec = 0;

    const char *temp_upload_path = CURRENT_UPLOAD_PATH;

    esp_err_t err = ESP_FAIL;
    int status_code = 0;
    int content_length = 0;
    char *content_type = NULL;
    char *thumbnail_url_buffer = NULL;
    int total_downloaded = 0;
    const int max_retries = 3;

    char *config_payload_buffer = NULL;
    char *etag_buffer = NULL;

    *thumbnail_url_out = NULL;
    *config_payload_out = NULL;
    *etag_out = NULL;

    // Allocate buffers once before retry loop
    thumbnail_url_buffer = calloc(512, 1);
    content_type = calloc(128, 1);
    config_payload_buffer = calloc(2048, 1);
    etag_buffer = calloc(HTTP_ETAG_MAX_LEN, 1);

    if (!content_type || !thumbnail_url_buffer || !config_payload_buffer || !etag_buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for download context");
        // Every failure leaves its own reason, so /api/rotate and the UI
        // never report an older one.
        utils_set_last_fetch_error("Out of memory");
        free(content_type);
        free(thumbnail_url_buffer);
        free(config_payload_buffer);
        free(etag_buffer);
        return ESP_FAIL;
    }

    // Retry loop. A retry only starts while the fetch is still inside its time
    // budget: quick failures (connection refused, a server hiccup) get their
    // retries, but after a slow attempt on a weak link -- where each try can take
    // a minute or more -- another one mostly spends battery on the same result
    // (#121).
    int64_t fetch_start_us = esp_timer_get_time();
    // A pinned CA is tried first. When it rejects the server, the built-in CA
    // bundle gets a turn: the server may have moved to a publicly trusted
    // certificate, or its CA renewed under another intermediate, which Let's
    // Encrypt does at random (#142). If the bundle accepts, the pin has
    // outlived its purpose and is dropped. A server neither accepts is never
    // pinned here: trust is only ever granted from the owner's own request
    // (saving the URL, POST /api/trust-certificate), never to whoever answers
    // a fetch.
    enum { TRUST_PIN, TRUST_BUNDLE } trust;
    size_t pinned_cert_len = 0;
    bool had_pin = config_manager_has_ca_cert();
    bool pin_rejected = false;
    // Which pin was rejected: a config request can replace it while this
    // fetch is still running, and that one must survive.
    uint32_t rejected_pin_generation = 0;
    char tls_err_msg[256] = {0};
    trust = had_pin ? TRUST_PIN : TRUST_BUNDLE;

    int attempts = 0;
    for (int retry = 0; retry < max_retries; retry++) {
        if (retry > 0) {
            // Count the delay below too: the next attempt must start inside
            // the budget, not merely the wait before it.
            int elapsed_ms = (int) ((esp_timer_get_time() - fetch_start_us) / 1000);
            if (elapsed_ms + FETCH_RETRY_DELAY_MS >= FETCH_RETRY_BUDGET_MS) {
                ESP_LOGW(TAG, "Not retrying: fetch already took %d ms (budget %d ms)", elapsed_ms,
                         FETCH_RETRY_BUDGET_MS);
                break;
            }
            ESP_LOGW(TAG, "Retry attempt %d/%d after %d ms delay...", retry + 1, max_retries,
                     FETCH_RETRY_DELAY_MS);
            vTaskDelay(pdMS_TO_TICKS(FETCH_RETRY_DELAY_MS));
        }
        attempts++;

        FILE *file = fopen(temp_upload_path, "wb");
        if (!file) {
            ESP_LOGE(TAG, "Failed to open file for writing: %s", temp_upload_path);
            continue;  // Try again
        }

        // Clear buffers for this retry
        memset(content_type, 0, 128);
        memset(config_payload_buffer, 0, 2048);
        memset(etag_buffer, 0, HTTP_ETAG_MAX_LEN);

        download_context_t ctx = {.file = file,
                                  .total_read = 0,
                                  .content_type = content_type,
                                  .thumbnail_url = thumbnail_url_buffer,
                                  .config_payload = config_payload_buffer,
                                  .etag = etag_buffer};

        esp_http_client_config_t config = {
            .url = url,
            // Per socket operation (connect, and each wait for more data), not
            // for the whole transfer: a slow-but-moving download still
            // completes, a stalled one is abandoned in FETCH_IO_TIMEOUT_MS.
            .timeout_ms = FETCH_IO_TIMEOUT_MS,
            .event_handler = http_event_handler,
            .user_data = &ctx,
            .max_redirection_count = 5,
            .user_agent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
            .buffer_size_tx = 2048,
        };
        // The request keeps its own copy of the pin: a config request can
        // replace (and free) the stored one while the download runs.
        uint8_t *pinned_cert = NULL;
        uint32_t pin_generation = 0;
        if (trust == TRUST_PIN) {
            pinned_cert = config_manager_copy_ca_cert_der(&pinned_cert_len, &pin_generation);
            if (!pinned_cert && pinned_cert_len > 0) {
                // Never fall through to an unverified request
                ESP_LOGE(TAG, "Out of memory copying the pinned certificate");
                fclose(file);
                continue;
            }
            if (!pinned_cert) {
                ESP_LOGW(TAG, "The pin was removed since this fetch started; using the CA bundle");
                trust = TRUST_BUNDLE;
            }
        }
        if (trust == TRUST_PIN) {
            config.cert_der = (const char *) pinned_cert;
            config.cert_len = pinned_cert_len;
        } else {
            config.crt_bundle_attach = esp_crt_bundle_attach;
        }

        esp_http_client_handle_t client = esp_http_client_init(&config);
        if (!client) {
            ESP_LOGE(TAG, "Failed to initialize HTTP client");
            free(pinned_cert);
            fclose(file);
            continue;  // Try again
        }

        // Add Authorization Bearer header if access token is configured
        const char *access_token = config_manager_get_access_token();
        if (access_token && strlen(access_token) > 0) {
            char auth_header[ACCESS_TOKEN_MAX_LEN + 20];  // "Bearer " + token + null terminator
            snprintf(auth_header, sizeof(auth_header), "Bearer %s", access_token);
            esp_http_client_set_header(client, "Authorization", auth_header);
            ESP_LOGI(TAG, "Added Authorization Bearer header (token length: %zu)",
                     strlen(access_token));
        }

        // Add custom HTTP header if configured (will not override Authorization if already set by
        // access token)
        const char *header_key = config_manager_get_http_header_key();
        const char *header_value = config_manager_get_http_header_value();
        if (header_key && strlen(header_key) > 0 && header_value && strlen(header_value) > 0) {
            // Skip if trying to set Authorization header when access token is already set
            if (strcasecmp(header_key, "Authorization") == 0 && access_token &&
                strlen(access_token) > 0) {
                ESP_LOGW(TAG,
                         "Skipping custom Authorization header - access token takes precedence");
            } else {
                esp_http_client_set_header(client, header_key, header_value);
                ESP_LOGI(TAG, "Added custom HTTP header: %s", header_key);
            }
        }

        // Tell the server what asked for this picture (schedule, button, API)
        esp_http_client_set_header(client, "X-Rotation-Trigger", rotation_trigger_name(trigger));

        // Add display resolution and orientation headers
        char width_str[16];
        char height_str[16];
        snprintf(width_str, sizeof(width_str), "%d", BOARD_HAL_DISPLAY_WIDTH);
        snprintf(height_str, sizeof(height_str), "%d", BOARD_HAL_DISPLAY_HEIGHT);
        esp_http_client_set_header(client, "X-Display-Width", width_str);
        esp_http_client_set_header(client, "X-Display-Height", height_str);
        esp_http_client_set_header(
            client, "X-Display-Orientation",
            config_manager_get_display_orientation() == DISPLAY_ORIENTATION_LANDSCAPE ? "landscape"
                                                                                      : "portrait");

        // Add firmware version header
        const esp_app_desc_t *app_desc = esp_app_get_description();
        esp_http_client_set_header(client, "X-Firmware-Version", app_desc->version);

        // Add If-None-Match with stored ETag to enable 304 Not Modified responses.
        // Server may return an opaque ETag header on the previous 200; we echo it
        // back so the server can short-circuit with 304 when content is unchanged.
        const char *stored_etag = config_manager_get_image_etag();
        if (stored_etag && stored_etag[0] != '\0') {
            esp_http_client_set_header(client, "If-None-Match", stored_etag);
        }

        // Add config timestamp for remote sync
        char config_ts[24];
        snprintf(config_ts, sizeof(config_ts), "%lld",
                 (long long) config_manager_get_config_last_updated());
        esp_http_client_set_header(client, "X-Config-Last-Updated", config_ts);

        // Add processing settings as JSON header
        processing_settings_t proc_settings;
        if (processing_settings_load(&proc_settings) != ESP_OK) {
            processing_settings_get_defaults(&proc_settings);
        }
        char *settings_json = processing_settings_to_json(&proc_settings);
        if (settings_json) {
            esp_http_client_set_header(client, "X-Processing-Settings", settings_json);
            free(settings_json);
        }

        // Add color palette as JSON header
        color_palette_t palette;
        if (color_palette_load(&palette) != ESP_OK) {
            color_palette_get_defaults(&palette);
        }
        char *palette_json = color_palette_to_json(&palette);
        if (palette_json) {
            esp_http_client_set_header(client, "X-Color-Palette", palette_json);
            free(palette_json);
        }

        // Report the battery level, but only when it is actually known.
        // board_hal_get_battery_percent() answers -1 when it has no reading,
        // and that sentinel was going out on the wire, where the server drops
        // it (it only records 0..100) -- indistinguishable from a frame that
        // never reported at all, which is how #123 looked from the outside.
        // Omitting the header instead makes absence unambiguously mean
        // "unknown" for any consumer.
        int battery_percent = board_hal_get_battery_percent();
        if (battery_percent >= 0 && battery_percent <= 100) {
            char batt_str[4];
            snprintf(batt_str, sizeof(batt_str), "%d", battery_percent);
            esp_http_client_set_header(client, "X-Battery-Percentage", batt_str);
        }

        // Report the ambient sensor the same way (#157): only boards with a
        // sensor that answered send the headers, so absence means "none".
        float temperature, humidity;
        if (board_hal_get_temperature(&temperature) == ESP_OK &&
            board_hal_get_humidity(&humidity) == ESP_OK) {
            char temp_str[16], hum_str[16];
            snprintf(temp_str, sizeof(temp_str), "%.1f", temperature);
            snprintf(hum_str, sizeof(hum_str), "%.1f", humidity);
            esp_http_client_set_header(client, "X-Temperature", temp_str);
            esp_http_client_set_header(client, "X-Humidity", hum_str);
        }

        err = esp_http_client_perform(client);

        status_code = esp_http_client_get_status_code(client);
        content_length = esp_http_client_get_content_length(client);
        total_downloaded = ctx.total_read;
        content_type = ctx.content_type;

        fclose(file);
        esp_http_client_cleanup(client);
        free(pinned_cert);

        if (err == ESP_OK && pin_rejected) {
            if (config_manager_clear_ca_cert_der_if_unchanged(rejected_pin_generation)) {
                ESP_LOGW(TAG, "The CA bundle verifies the server; dropped the pinned certificate");
                config_manager_touch_config();
            } else {
                ESP_LOGW(TAG, "Pinned certificate was replaced during the fetch; keeping it");
            }
            pin_rejected = false;
        }

        // 304 Not Modified: server confirmed the cached image is still current.
        // eInk retains the last rendered image without power, so skip the refresh
        // entirely and return early — no download body, no decode, no repaint.
        if (err == ESP_OK && status_code == 304) {
            ESP_LOGI(TAG, "HTTP 304 Not Modified — skipping refresh");
            unlink(temp_upload_path);
            *not_modified = true;
            utils_set_last_fetch_error(NULL);
            free(content_type);
            free(thumbnail_url_buffer);
            free(config_payload_buffer);
            free(etag_buffer);
            return ESP_OK;
        }

        // Check if download was successful
        if (err == ESP_OK && status_code == 200 && total_downloaded > 0) {
            ESP_LOGI(TAG, "Downloaded %d bytes (content_length: %d), content_type: %s in %d ms",
                     total_downloaded, content_length, content_type,
                     (int) ((esp_timer_get_time() - fetch_start_us) / 1000));
            break;  // Success, exit retry loop
        }

        // Log the error for this attempt
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        } else if (status_code != 200) {
            ESP_LOGE(TAG, "HTTP request failed with status code: %d", status_code);
        } else if (total_downloaded <= 0) {
            ESP_LOGE(TAG, "No data downloaded from URL");
        }

        // Clean up failed download (don't free content_type - it's reused across retries)
        unlink(temp_upload_path);

        if (ctx.tls_verify_failed) {
            if (trust == TRUST_PIN) {
                ESP_LOGW(TAG, "Pinned certificate rejects the server; trying the CA bundle");
                trust = TRUST_BUNDLE;
                pin_rejected = true;
                rejected_pin_generation = pin_generation;
                retry--;  // another trust anchor, not a repeat of this attempt
                continue;
            }
            snprintf(tls_err_msg, sizeof(tls_err_msg),
                     had_pin ? "Server certificate not trusted: it matches neither the pinned "
                               "certificate nor a public CA. Use \"Trust certificate\" under "
                               "the Image URL to accept it."
                             : "Server certificate is not issued by a public CA. Use \"Trust "
                               "certificate\" under the Image URL to accept it.");
            break;
        }

        // A 4xx is the server's verdict on this request (bad URL, bad token,
        // 429 telling us to slow down); asking again 3 s later only spends
        // battery on the same answer (#121, #134). 5xx and transport errors
        // still get their retries.
        if (err == ESP_OK && status_code >= 400 && status_code < 500) {
            ESP_LOGW(TAG, "HTTP %d will not change on retry; giving up", status_code);
            break;
        }
    }
    // Check final result after all retries
    if (err != ESP_OK || status_code != 200 || total_downloaded <= 0) {
        ESP_LOGE(TAG, "Failed to download image after %d attempt(s) in %d ms", attempts,
                 (int) ((esp_timer_get_time() - fetch_start_us) / 1000));
        // Store descriptive error for UI display
        char err_msg[256];
        if (tls_err_msg[0] != '\0') {
            snprintf(err_msg, sizeof(err_msg), "%s", tls_err_msg);
        } else if (err != ESP_OK) {
            const char *err_name = esp_err_to_name(err);
            if (err == ESP_ERR_HTTP_CONNECT) {
                snprintf(err_msg, sizeof(err_msg), "Connection failed (%s)", err_name);
            } else {
                snprintf(err_msg, sizeof(err_msg), "%s", err_name);
            }
        } else if (status_code != 200) {
            snprintf(err_msg, sizeof(err_msg), "Server returned HTTP %d", status_code);
        } else {
            snprintf(err_msg, sizeof(err_msg), "No data received from server");
        }
        utils_set_last_fetch_error(err_msg);
        free(content_type);
        free(thumbnail_url_buffer);
        free(config_payload_buffer);
        free(etag_buffer);
        unlink(temp_upload_path);
        return ESP_FAIL;
    }

    // The ETag from this 200 (empty if the server sent none) goes back to the
    // caller, which persists it only once the image is on the panel. Storing
    // it here meant a failed decode or display was followed by a 304 on the
    // next wake -- "unchanged", so no refresh -- and the frame stayed stuck
    // on the previous picture until the server's image changed (#134).
    *etag_out = etag_buffer;

    // Detect format regardless of Content-Type (which might be unreliable),
    // falling back to the header only when the magic-byte check fails
    *format = image_processor_detect_format(temp_upload_path);
    if (*format == IMAGE_FORMAT_UNKNOWN) {
        if (strcmp(content_type, "image/bmp") == 0)
            *format = IMAGE_FORMAT_BMP;
        else if (strcmp(content_type, "image/png") == 0)
            *format = IMAGE_FORMAT_PNG;
        else if (strcmp(content_type, "image/jpeg") == 0)
            *format = IMAGE_FORMAT_JPG;
    }
    free(content_type);

    *thumbnail_url_out = thumbnail_url_buffer;
    *config_payload_out = config_payload_buffer;
    return ESP_OK;
}

// Whether two URLs name the same server: scheme, host and port
static bool same_server(const char *a, const char *b)
{
    const char *a_host = strstr(a, "://");
    const char *b_host = strstr(b, "://");
    if (!a_host || !b_host) {
        return false;
    }
    size_t a_len = (size_t) (a_host - a) + 3 + strcspn(a_host + 3, "/?#");
    size_t b_len = (size_t) (b_host - b) + 3 + strcspn(b_host + 3, "/?#");
    return a_len == b_len && strncasecmp(a, b, a_len) == 0;
}

// Fetch the server-provided thumbnail into its staging file; returns whether
// it now holds a thumbnail for the image being displayed. It takes the
// .current.jpg slot only once the panel shows that image (see
// fetch_promote_thumbnail): until then the slot still previews the picture
// the panel keeps if the decode or display fails, and /api/current_image must
// go on serving that one, not the thumbnail of a picture that never showed.
static bool fetch_download_thumbnail(const char *thumbnail_url)
{
    ESP_LOGI(TAG, "Downloading thumbnail from: %s", thumbnail_url);

    const char *temp_jpg_path = CURRENT_THUMB_UPLOAD_PATH;
    FILE *thumb_file = fopen(temp_jpg_path, "wb");
    if (!thumb_file) {
        return false;
    }

    char thumb_content_type[128] = {0};
    download_context_t thumb_ctx = {.file = thumb_file,
                                    .total_read = 0,
                                    .content_type = thumb_content_type,
                                    .thumbnail_url = NULL,
                                    .config_payload = NULL,
                                    .etag = NULL};

    esp_http_client_config_t thumb_config = {
        .url = thumbnail_url,
        .timeout_ms = 30000,
        .event_handler = http_event_handler,
        .user_data = &thumb_ctx,
        .max_redirection_count = 5,
        .user_agent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
    };
    // Trusted like the image fetch, since this request carries the same token
    // and header: the image server's pin when the thumbnail is on that server,
    // otherwise the CA bundle. (Naming no trust at all would be refused.)
    uint8_t *thumb_pin = NULL;
    const char *image_url = config_manager_get_image_url();
    size_t pin_len = 0;
    uint32_t pin_generation = 0;
    if (strncasecmp(thumbnail_url, "https://", 8) == 0 && image_url &&
        same_server(thumbnail_url, image_url)) {
        thumb_pin = config_manager_copy_ca_cert_der(&pin_len, &pin_generation);
        if (!thumb_pin && pin_len > 0) {
            fclose(thumb_file);
            unlink(temp_jpg_path);
            return false;
        }
    }
    if (thumb_pin) {
        thumb_config.cert_der = (const char *) thumb_pin;
        thumb_config.cert_len = pin_len;
    } else {
        // Also for an http:// URL, in case it redirects to https
        thumb_config.crt_bundle_attach = esp_crt_bundle_attach;
    }

    esp_http_client_handle_t thumb_client = esp_http_client_init(&thumb_config);
    if (!thumb_client) {
        free(thumb_pin);
        fclose(thumb_file);
        unlink(temp_jpg_path);
        return false;
    }

    // Authenticate the thumbnail fetch the same way as the image fetch --
    // the X-Thumbnail-URL is served by the same host, which may be
    // token-gated.
    const char *thumb_token = config_manager_get_access_token();
    if (thumb_token && strlen(thumb_token) > 0) {
        char thumb_auth[ACCESS_TOKEN_MAX_LEN + 20];
        snprintf(thumb_auth, sizeof(thumb_auth), "Bearer %s", thumb_token);
        esp_http_client_set_header(thumb_client, "Authorization", thumb_auth);
    }
    const char *thumb_hk = config_manager_get_http_header_key();
    const char *thumb_hv = config_manager_get_http_header_value();
    if (thumb_hk && strlen(thumb_hk) > 0 && thumb_hv && strlen(thumb_hv) > 0 &&
        !(strcasecmp(thumb_hk, "Authorization") == 0 && thumb_token && strlen(thumb_token) > 0)) {
        esp_http_client_set_header(thumb_client, thumb_hk, thumb_hv);
    }

    esp_err_t thumb_err = esp_http_client_perform(thumb_client);
    int thumb_status = esp_http_client_get_status_code(thumb_client);

    fclose(thumb_file);
    esp_http_client_cleanup(thumb_client);
    free(thumb_pin);

    if (thumb_err == ESP_OK && thumb_status == 200 && thumb_ctx.total_read > 0) {
        ESP_LOGI(TAG, "Thumbnail downloaded successfully: %d bytes", thumb_ctx.total_read);
        return true;
    }

    ESP_LOGW(TAG, "Failed to download thumbnail (status: %d)", thumb_status);
    unlink(temp_jpg_path);
    return false;
}

// Move the staged thumbnail into the .current.jpg slot. Call only once the
// panel shows its image. Returns whether the slot now holds it.
static bool fetch_promote_thumbnail(void)
{
    unlink(CURRENT_JPG_PATH);
    if (rename(CURRENT_THUMB_UPLOAD_PATH, CURRENT_JPG_PATH) != 0) {
        ESP_LOGW(TAG, "Failed to save downloaded thumbnail");
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        return false;
    }
    return true;
}

// Apply a remote config payload received from the server. Expected
// structure: { "config": {...}, "processing_settings": {...},
// "color_palette": {...} }
static void fetch_apply_remote_config(const char *config_payload)
{
    cJSON *payload = cJSON_Parse(config_payload);
    if (!payload) {
        ESP_LOGE(TAG, "Failed to parse config payload JSON");
        return;
    }

    bool applied = false;

    cJSON *config_obj = cJSON_GetObjectItem(payload, "config");
    if (config_obj && cJSON_IsObject(config_obj)) {
        apply_config_from_json(config_obj, true);
        applied = true;
    }

    cJSON *proc_obj = cJSON_GetObjectItem(payload, "processing_settings");
    if (proc_obj && cJSON_IsObject(proc_obj)) {
        processing_settings_t settings;
        processing_settings_get_defaults(&settings);
        processing_settings_from_json(proc_obj, &settings);
        processing_settings_save(&settings);
        applied = true;
    }

    cJSON *palette_obj = cJSON_GetObjectItem(payload, "color_palette");
    if (palette_obj && cJSON_IsObject(palette_obj)) {
        color_palette_t palette;
        color_palette_get_defaults(&palette);
        color_palette_from_json(palette_obj, &palette);
        color_palette_save(&palette);
        image_processor_reload_palette();
        applied = true;
    }

    cJSON_Delete(payload);

    if (applied) {
        config_manager_touch_config();
        ESP_LOGI(TAG, "Remote config payload applied successfully");
    }
}

// Stream a downloaded PNG/JPG straight to the display -- no processed file
// and no process-to-file round-trip (the old flow zlib-encoded a panel-size
// PNG only for show_image to re-decode it). A pre-processed PNG displays in
// a single validating decode; anything else is processed. With album saving
// on, the finished 4bpp frame is snapshotted to the album as .epdgz right
// after the refresh, while the display mutex is still held.
static esp_err_t fetch_stream_display(image_format_t image_format, bool thumbnail_downloaded)
{
    const char *temp_upload_path = CURRENT_UPLOAD_PATH;
    const char *temp_jpg_path = CURRENT_JPG_PATH;
    const char *temp_png_path = CURRENT_PNG_PATH;

    dither_algorithm_t algo = processing_settings_get_dithering_algorithm();

    bool persistent = storage_has_persistent_storage();
    bool save_to_album = persistent && config_manager_get_save_downloaded_images();

    // Album paths are decided before display so the current-image link
    // records the final logical name atomically with the refresh
    char album_image_path[512] = {0};
    char album_thumb_path[512] = {0};
    if (save_to_album) {
        char downloads_path[256];
        snprintf(downloads_path, sizeof(downloads_path), "%s/Downloads", IMAGE_DIRECTORY);
        struct stat st;
        if (stat(downloads_path, &st) != 0 && mkdir(downloads_path, 0755) != 0) {
            ESP_LOGW(TAG, "Failed to create Downloads directory, not saving to album");
            save_to_album = false;
        } else {
            time_t now = time(NULL);
            snprintf(album_image_path, sizeof(album_image_path), "%s/download_%lld.epdgz",
                     downloads_path, (long long) now);
            snprintf(album_thumb_path, sizeof(album_thumb_path), "%s/download_%lld.jpg",
                     downloads_path, (long long) now);
        }
    }

    // An album .epdgz has no browser-renderable preview unless a thumbnail
    // exists (downloaded, or the JPG original); without one, the
    // current-image link points at the kept original instead
    bool album_has_preview = thumbnail_downloaded || image_format == IMAGE_FORMAT_JPG;

    // JPG sources are read into RAM up front so the original file is free
    // to be staged as the album preview before display
    uint8_t *file_buffer = NULL;
    size_t file_size = 0;
    if (image_format == IMAGE_FORMAT_JPG) {
        esp_err_t read_err = display_flow_read_file(temp_upload_path, &file_buffer, &file_size);
        if (read_err != ESP_OK) {
            unlink(temp_upload_path);
            unlink(CURRENT_THUMB_UPLOAD_PATH);
            utils_set_last_fetch_error("Failed to read downloaded image");
            return read_err;
        }
        if (!persistent) {
            // MemFS-backed source lives in PSRAM; drop the file now that
            // the compressed copy exists
            unlink(temp_upload_path);
        }
    }

    // Stage the album preview BEFORE display: end_rgb_stream publishes the
    // album link under the display mutex, and the link's .jpg sibling must
    // already exist at that moment or /api/current_image can 404
    // (transiently, or permanently if the move fails).
    //
    // Everything else waits: a downloaded thumbnail sits in its staging file
    // and the .current.jpg slot keeps previewing the picture on the panel,
    // which is what /api/current_image must serve if the display fails.
    bool thumb_staged = thumbnail_downloaded;
    bool preview_staged = false;
    if (save_to_album && album_has_preview) {
        if (thumbnail_downloaded) {
            preview_staged = rename(CURRENT_THUMB_UPLOAD_PATH, album_thumb_path) == 0;
            thumb_staged = !preview_staged;
        } else {
            preview_staged = rename(temp_upload_path, album_thumb_path) == 0;
        }
        if (!preview_staged) {
            ESP_LOGW(TAG, "Failed to stage album thumbnail; keeping original as preview");
            album_has_preview = false;
        }
    }

    // The fallback name is what end_rgb_stream publishes -- atomically,
    // under the display mutex -- if the album snapshot fails, matching the
    // keep-original disposal below
    const char *fallback_name =
        (persistent && image_format == IMAGE_FORMAT_JPG) ? temp_jpg_path : temp_png_path;

    display_publish_t pub = {
        .display_name = (save_to_album && album_has_preview) ? album_image_path : fallback_name,
        .save_path = save_to_album ? album_image_path : NULL,
        .fallback_name = fallback_name,
    };

    esp_err_t err;
    if (image_format == IMAGE_FORMAT_PNG) {
        // File-backed fused path: no RAM copy of the download; MemFS
        // sources are released as soon as processing copies them
        err = display_flow_stream_file(temp_upload_path, image_format, algo, &pub, !persistent);
    } else {
        err = image_processor_process_to_display(file_buffer, file_size, image_format, algo, &pub);
        heap_caps_free(file_buffer);
    }

    if (err == ESP_ERR_NOT_FINISHED) {
        // Displayed, but the album snapshot failed (e.g. storage full):
        // end_rgb_stream already published the fallback name; fall back to
        // the keep-original disposal so that name resolves
        ESP_LOGW(TAG, "Album snapshot failed; keeping download as current image only");
        if (preview_staged) {
            // Bring the staged album preview back as the current thumbnail
            // so the fallback link resolves. The panel shows the new image,
            // so the previous picture's preview goes; left in place it would
            // make the rename fail on FAT and keep being served.
            unlink(temp_jpg_path);
            if (rename(album_thumb_path, temp_jpg_path) == 0) {
                thumbnail_downloaded = true;
            } else {
                // No thumbnail claims the slot, so the keep-original
                // disposal below keeps a JPG original as the preview
                ESP_LOGW(TAG, "Failed to restore staged album thumbnail");
                unlink(album_thumb_path);
                thumbnail_downloaded = false;
            }
            preview_staged = false;
        }
        save_to_album = false;
        err = ESP_OK;
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to process and display image: %s", esp_err_to_name(err));
        unlink(temp_upload_path);
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        if (preview_staged) {
            unlink(album_thumb_path);
        }
        char err_msg[96];
        snprintf(err_msg, sizeof(err_msg), "Failed to process image (%s)", esp_err_to_name(err));
        utils_set_last_fetch_error(err_msg);
        return err;
    }

    // The new image is on the panel; only now may the previous display's
    // files be replaced or dropped
    if (save_to_album) {
        if (!album_has_preview) {
            // No renderable album preview exists: keep the original in the
            // published current-image slot for its format
            display_flow_retire_source(temp_upload_path, image_format, false);
        } else {
            // The album holds both the image and its preview; nothing from
            // this download stays in the .current.* scheme
            unlink(temp_upload_path);
            display_flow_drop_stale_current(NULL, false);
        }
        ESP_LOGI(TAG, "Saved to Downloads album: %s", album_image_path);
    } else {
        // Keep-original policy, matching the direct display endpoint. The
        // downloaded thumbnail takes the .current.jpg slot now, or the
        // original stays as the preview if that fails.
        if (thumb_staged) {
            thumbnail_downloaded = fetch_promote_thumbnail();
            thumb_staged = false;
        }
        display_flow_retire_source(temp_upload_path, image_format, thumbnail_downloaded);
    }
    if (thumb_staged) {
        // Its album staging failed above; the original serves as the preview
        unlink(CURRENT_THUMB_UPLOAD_PATH);
    }

    ESP_LOGI(TAG, "Image displayed via stream");
    utils_set_last_fetch_error(NULL);
    return ESP_OK;
}

// Display a downloaded EPDGZ/BMP from its file (these formats are already
// display-ready), optionally moving it into the Downloads album first
static esp_err_t fetch_display_file(image_format_t image_format, bool thumbnail_fresh)
{
    // Staging replaces the previous .current.{epdgz,bmp} original, but its
    // .jpg preview is untouched until the panel shows the new image, so on a
    // failure /api/current_image still previews the picture the panel keeps.
    const char *staged = display_flow_stage_file(CURRENT_UPLOAD_PATH, image_format);
    if (!staged) {
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Failed to stage downloaded image");
        return ESP_FAIL;
    }
    bool thumb_staged = thumbnail_fresh;

    char display_path[512];
    snprintf(display_path, sizeof(display_path), "%s", staged);

    // Optionally move into the Downloads album (with the downloaded
    // thumbnail alongside, so the album entry has a preview)
    if (storage_has_persistent_storage() && config_manager_get_save_downloaded_images()) {
        char downloads_path[256];
        snprintf(downloads_path, sizeof(downloads_path), "%s/Downloads", IMAGE_DIRECTORY);

        struct stat st;
        if (stat(downloads_path, &st) != 0 && mkdir(downloads_path, 0755) != 0) {
            ESP_LOGW(TAG, "Failed to create Downloads directory, using temp path");
        } else {
            time_t now = time(NULL);
            char filename_base[64];
            snprintf(filename_base, sizeof(filename_base), "download_%lld", (long long) now);

            const char *save_ext = (image_format == IMAGE_FORMAT_EPD_GZ) ? ".epdgz" : ".bmp";
            char final_image_path[512];
            snprintf(final_image_path, sizeof(final_image_path), "%s/%s%s", downloads_path,
                     filename_base, save_ext);

            if (rename(staged, final_image_path) != 0) {
                ESP_LOGW(TAG, "Failed to move image to Downloads album, using temp path");
            } else {
                snprintf(display_path, sizeof(display_path), "%s", final_image_path);

                // Move the downloaded thumbnail to the album alongside it
                bool thumbnail_saved_to_album = false;
                if (thumb_staged) {
                    char final_thumb_path[512];
                    snprintf(final_thumb_path, sizeof(final_thumb_path), "%s/%s.jpg",
                             downloads_path, filename_base);
                    if (rename(CURRENT_THUMB_UPLOAD_PATH, final_thumb_path) == 0) {
                        thumbnail_saved_to_album = true;
                        thumb_staged = false;
                    } else {
                        ESP_LOGW(TAG, "Failed to move thumbnail to Downloads album");
                    }
                }

                if (thumbnail_saved_to_album) {
                    ESP_LOGI(TAG, "Saved to Downloads album: %s (with thumbnail)", filename_base);
                } else {
                    ESP_LOGI(TAG, "Saved to Downloads album: %s", filename_base);
                }
            }
        }
    }

    ESP_LOGI(TAG, "Successfully processed image, displaying: %s", display_path);
    if (display_manager_show_image(display_path) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to display fetched image");
        // Drop a file still in its staged .current.* slot: a previous
        // display's link may point at this name, and it must not resolve to
        // the failed download. An album-moved file is left in the album.
        if (strcmp(display_path, staged) == 0) {
            unlink(display_path);
        }
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Failed to display fetched image");
        return ESP_FAIL;
    }

    // Keep the displayed .current file so /api/current_image can serve the
    // original (matching the direct-display policy); drop the stale
    // siblings. Album saves already moved theirs; a thumbnail still staged
    // takes the .current.jpg slot only now that the panel shows its image.
    bool keep_thumbnail = thumb_staged && fetch_promote_thumbnail();
    display_flow_drop_stale_current(display_path, keep_thumbnail);

    utils_set_last_fetch_error(NULL);  // Clear error on success
    return ESP_OK;
}

esp_err_t fetch_and_display_image_from_url(const char *url, rotation_trigger_t trigger,
                                           bool *not_modified)
{
    ESP_LOGI(TAG, "Fetching image from URL: %s", url);

    if (not_modified) {
        *not_modified = false;
    }

    // The URL this ETag will belong to. `url` is normally the configured
    // one, which the server's config push below may replace in place.
    char fetched_url[IMAGE_URL_MAX_LEN];
    snprintf(fetched_url, sizeof(fetched_url), "%s", url);

    image_format_t image_format = IMAGE_FORMAT_UNKNOWN;
    char *thumbnail_url = NULL;
    char *config_payload = NULL;
    char *etag = NULL;
    bool was_not_modified = false;
    esp_err_t err = fetch_perform_download(url, trigger, &was_not_modified, &image_format,
                                           &thumbnail_url, &config_payload, &etag);
    if (err != ESP_OK) {
        return err;
    }
    if (was_not_modified) {
        if (not_modified) {
            *not_modified = true;
        }
        free(etag);
        return ESP_OK;
    }

    bool thumbnail_downloaded = false;
    if (thumbnail_url && strlen(thumbnail_url) > 0) {
        thumbnail_downloaded = fetch_download_thumbnail(thumbnail_url);
    }
    free(thumbnail_url);

    if (config_payload && strlen(config_payload) > 0) {
        fetch_apply_remote_config(config_payload);
    }
    free(config_payload);

    esp_err_t shown;
    switch (image_format) {
    case IMAGE_FORMAT_PNG:
    case IMAGE_FORMAT_JPG:
        shown = fetch_stream_display(image_format, thumbnail_downloaded);
        break;
    case IMAGE_FORMAT_EPD_GZ:
    case IMAGE_FORMAT_BMP:
        shown = fetch_display_file(image_format, thumbnail_downloaded);
        break;
    default:
        ESP_LOGE(TAG, "Unsupported image format: %d", image_format);
        unlink(CURRENT_UPLOAD_PATH);
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Unsupported image format");
        shown = ESP_FAIL;
        break;
    }

    // Only a picture that reached the panel may claim the ETag (or clear it
    // when the server sent none). After a failure the stored one still names
    // the picture on the panel, so the next wake asks for this one again.
    // And only for the URL it came from: a config push in this very response
    // may have pointed the frame elsewhere, in which case set_image_url has
    // cleared the ETag and this one must not undo that -- offered to the new
    // URL it could match a tag of its own and turn the first fetch there into
    // a 304.
    if (shown == ESP_OK && strcmp(config_manager_get_image_url(), fetched_url) == 0) {
        config_manager_set_image_etag(etag ? etag : "");
    }
    free(etag);
    return shown;
}

const char *rotation_trigger_name(rotation_trigger_t trigger)
{
    switch (trigger) {
    case ROTATION_TRIGGER_ROTATE_BUTTON:
        return "rotate_button";
    case ROTATION_TRIGGER_API:
        return "api";
    case ROTATION_TRIGGER_SCHEDULE:
    default:
        return "schedule";
    }
}

esp_err_t trigger_image_rotation(rotation_trigger_t trigger)
{
    rotation_mode_t rotation_mode = config_manager_get_rotation_mode();
    esp_err_t result = ESP_OK;

    if (rotation_mode == ROTATION_MODE_URL) {
        // URL mode - fetch image from URL
        const char *image_url = config_manager_get_image_url();
        ESP_LOGI(TAG, "URL rotation mode - downloading from: %s", image_url);

        bool not_modified = false;
        if (fetch_and_display_image_from_url(image_url, trigger, &not_modified) == ESP_OK) {
            if (not_modified) {
                // Server confirmed cached image still current (HTTP 304).
                // Keep the existing eInk image — do not refresh, do not fall
                // back to SD rotation.
                ESP_LOGI(TAG, "Image unchanged on server, skipping display refresh");
            }
        } else {
            // Keep whatever is on the panel. Repainting a local fallback cost
            // a full e-paper refresh (~30 s at high current) on every failed
            // wake, and swapped the owner's picture for a random one with no
            // hint why (#121). The error is reported via last_fetch_error.
            ESP_LOGE(TAG, "Failed to fetch image from URL; keeping the current picture");
            result = ESP_FAIL;
        }
    } else {
        // Local storage mode - rotate through albums
        display_manager_rotate_from_storage();
        result = ESP_OK;
    }

    return result;
}

cJSON *create_battery_json(void)
{
    cJSON *json = cJSON_CreateObject();
    if (json == NULL) {
        return NULL;
    }

    int battery_percent = board_hal_get_battery_percent();
    int battery_voltage = board_hal_get_battery_voltage();
    bool is_charging = board_hal_is_charging();
    bool usb_connected = board_hal_is_usb_connected();
    bool battery_connected = board_hal_is_battery_connected();

    cJSON_AddNumberToObject(json, "battery_level", battery_percent);
    cJSON_AddNumberToObject(json, "battery_voltage", battery_voltage);
    cJSON_AddBoolToObject(json, "charging", is_charging);
    cJSON_AddBoolToObject(json, "usb_connected", usb_connected);
    cJSON_AddBoolToObject(json, "battery_connected", battery_connected);

    return json;
}

int get_seconds_until_next_wakeup(void)
{
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    cron_rule_t rules[MAX_CRON_RULES];
    int n = config_manager_get_compiled_cron_rules(rules, MAX_CRON_RULES);
    if (n == 0) {
        return CRON_FALLBACK_SEC;
    }

    return cron_seconds_until_next(&timeinfo, rules, n);
}

void sanitize_hostname(const char *device_name, char *hostname, size_t max_len)
{
    size_t i = 0, j = 0;
    bool last_was_hyphen = false;

    while (device_name[i] != '\0' && j < max_len - 1) {
        char c = device_name[i];

        if ((c >= 'A' && c <= 'Z')) {
            // Uppercase: convert to lowercase
            hostname[j++] = c + 32;
            last_was_hyphen = false;
        } else if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            // Lowercase letters and digits: keep as-is
            hostname[j++] = c;
            last_was_hyphen = false;
        } else if (!last_was_hyphen && j > 0) {
            // Replace spaces and special characters with hyphen
            // But avoid leading hyphens or consecutive hyphens
            hostname[j++] = '-';
            last_was_hyphen = true;
        }

        i++;
    }

    // Remove trailing hyphen if present
    if (j > 0 && hostname[j - 1] == '-') {
        j--;
    }

    hostname[j] = '\0';

    // If result is empty, use default
    if (j == 0) {
        strncpy(hostname, "photoframe", max_len - 1);
        hostname[max_len - 1] = '\0';
    }
}

void sanitize_dhcp_hostname(const char *device_name, char *hostname, size_t max_len)
{
    size_t i = 0, j = 0;

    while (device_name[i] != '\0' && j < max_len - 1) {
        char c = device_name[i];

        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')) {
            hostname[j++] = c;
        }

        i++;
    }

    hostname[j] = '\0';

    // If result is empty, use default
    if (j == 0) {
        strncpy(hostname, "PhotoFrame", max_len - 1);
        hostname[max_len - 1] = '\0';
    }
}

const char *get_device_id(void)
{
    static char device_id[13];
    static bool id_fetched = false;

    if (!id_fetched) {
        uint8_t mac[6];
        esp_read_mac(mac, ESP_MAC_WIFI_STA);
        snprintf(device_id, sizeof(device_id), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1], mac[2],
                 mac[3], mac[4], mac[5]);
        id_fetched = true;
    }

    return device_id;
}

const char *get_setup_ap_password(void)
{
    static char password[SETUP_AP_PASSWORD_LEN + 1];

    if (password[0] == '\0') {
        static const char alphabet[] = SETUP_AP_PASSWORD_ALPHABET;
        const uint32_t n = sizeof(alphabet) - 1;
        for (int i = 0; i < SETUP_AP_PASSWORD_LEN; i++) {
            // Reject the top of the range so every character is equally likely
            uint32_t r;
            do {
                r = esp_random();
            } while (r >= UINT32_MAX - UINT32_MAX % n);
            password[i] = alphabet[r % n];
        }
        password[SETUP_AP_PASSWORD_LEN] = '\0';
    }
    return password;
}

const char *get_setup_ap_ssid(void)
{
    static char ap_ssid[32];
    static bool built = false;

    if (!built) {
        const char *id = get_device_id();
        // Use last 5 hex chars of device ID, uppercased
        char short_id[6];
        strncpy(short_id, id + 7, 5);
        short_id[5] = '\0';
        for (int i = 0; i < 5; i++) {
            if (short_id[i] >= 'a' && short_id[i] <= 'f')
                short_id[i] -= 32;
        }
        snprintf(ap_ssid, sizeof(ap_ssid), "PhotoFrame - %s", short_id);
        built = true;
    }

    return ap_ssid;
}
