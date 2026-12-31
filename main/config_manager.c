#include "config_manager.h"

#include <ctype.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#include "board_hal.h"
#include "cJSON.h"
#include "config.h"
#include "download_name.h"
#include "esp_log.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "pin_store.h"
#include "psram.h"
#include "storage.h"
#include "url_util.h"

static const char *TAG = "config_manager";

const int *config_manager_bt_wake_pins(size_t *count)
{
#ifdef BOARD_HAL_BT_WAKE_PINS
    static const int gpios[] = {BOARD_HAL_BT_WAKE_PINS};
    *count = sizeof(gpios) / sizeof(gpios[0]);
    return gpios;
#else
    *count = 0;
    return NULL;
#endif
}

static bool bt_wake_mac_valid(const char *mac)
{
    if (!*mac) {
        return true;
    }
    for (int i = 0; i < 17; i++) {
        if (i % 3 == 2 ? mac[i] != ':' : !isxdigit((unsigned char) mac[i])) {
            return false;
        }
    }
    return mac[17] == 0 && strcmp(mac, "00:00:00:00:00:00") != 0 &&
           strcasecmp(mac, "FF:FF:FF:FF:FF:FF") != 0;
}

static bool bt_wake_mode_valid(bool on_connect)
{
#ifdef BOARD_HAL_BT_WAKE_BUILTIN
    return !on_connect;
#else
    return true;
#endif
}

static bool bt_wake_pin_valid(int gpio)
{
    size_t count;
    const int *gpios = config_manager_bt_wake_pins(&count);
    for (size_t i = 0; i < count; i++) {
        if (gpio == gpios[i]) {
            return true;
        }
    }
    return false;
}

// General
static char device_name[DEVICE_NAME_MAX_LEN] = {0};
static display_orientation_t display_orientation = BOARD_HAL_DEFAULT_ORIENTATION;
static int display_rotation_deg = BOARD_HAL_DISPLAY_ROTATION_DEG;
static char tz_string[TIMEZONE_MAX_LEN] = {0};

// Network
static char wifi_ssid[WIFI_SSID_MAX_LEN] = {0};
static char wifi_password[WIFI_PASS_MAX_LEN] = {0};
static wifi_op_mode_t wifi_op_mode = WIFI_OP_MODE_STA;
static char hotspot_password[SETUP_AP_PASSWORD_LEN + 1] = {0};
static char setup_password[SETUP_AP_PASSWORD_LEN + 1] = {0};
static bool hotspot_qr_pending = false;
static ip_mode_t ip_mode = IP_MODE_DHCP;
static char static_ip[IP_ADDR_STR_MAX_LEN] = {0};
static char static_netmask[IP_ADDR_STR_MAX_LEN] = {0};
static char static_gateway[IP_ADDR_STR_MAX_LEN] = {0};
static char dns_server[IP_ADDR_STR_MAX_LEN] = {0};
static char ntp_server[NTP_SERVER_MAX_LEN] = {0};
// Device API password
static char http_password[HTTP_PASSWORD_MAX_LEN] = {0};

// Tailscale
static tailscale_mode_t tailscale_mode;

// Home Assistant
static char ha_url[HA_URL_MAX_LEN] = {0};
static char status_url[STATUS_URL_MAX_LEN] = {0};

// Auto Rotate
static bool auto_rotate_enabled = false;
// Allocate once so pointers into the first schedule stay valid.
static schedule_t *scheds = NULL;
static int sched_count = 0;
static SemaphoreHandle_t sched_lock;
static SemaphoreHandle_t write_lock;
// Their rules in order: rotate_cron
static char cron_rules_store[MAX_CRON_RULES][CRON_RULE_MAX_LEN] = {{0}};
static int cron_rule_count = 0;
_Static_assert(SCHEDULE_MAX_RULES == MAX_CRON_RULES, "the rule budget is the schedules'");
_Static_assert(SCHEDULE_RULE_MAX_LEN == CRON_RULE_MAX_LEN, "a schedule's rule is a cron rule");
_Static_assert(SCHEDULE_URL_MAX_LEN == IMAGE_URL_MAX_LEN, "a schedule URL is an image URL");
_Static_assert(SCHEDULE_TOKEN_MAX_LEN == ACCESS_TOKEN_MAX_LEN, "a schedule token is a token");
_Static_assert(SCHEDULE_HEADER_KEY_MAX_LEN == HTTP_HEADER_KEY_MAX_LEN, "same header key");
_Static_assert(SCHEDULE_HEADER_VALUE_MAX_LEN == HTTP_HEADER_VALUE_MAX_LEN, "same header value");

// The schedule of a frame that never saved one, or came from firmware before
// schedules; unsaved, so its id must not change across boots
#define DEFAULT_SCHEDULE_ID "00000000"

// Auto Rotate - storage
static int32_t last_index = -1;

// Auto Rotate - URL
// The rotation task reads the pinned cert while the HTTP task may replace it,
// so these three move together under the lock; the buffer never leaves this file.
static SemaphoreHandle_t ca_cert_lock;
static pin_store_t pins;  // one pinned certificate per server
static bool pins_unreadable;
// The pin an older firmware dropped, found while ca_pins didn't read: gone
// from the pins once they read again
static char
    pins_deferred_drop[IMAGE_URL_MAX_LEN];  // ca_pins is stored but couldn't be read this boot
// The servers a save in progress keeps (keep_n -1: none): only their pins
// count against the limits; the rest go once its schedules are stored
static char keep_urls[MAX_CRON_RULES][IMAGE_URL_MAX_LEN];
static const char *keep_ptrs[MAX_CRON_RULES];
static int keep_n = -1;
static uint32_t ca_cert_generation = 0;  // Bumped by every change, see config_manager.h
// The server whose pin ca_cert holds for firmware before schedules
static char ca_cert_mirror[IMAGE_URL_MAX_LEN] = {0};
static uint32_t ca_cert_mirror_sum;  // its certificate's checksum
static bool ca_cert_mirror_stale;    // a write to it was cut short
static char image_etag[HTTP_ETAG_MAX_LEN] = {0};
static char etag_url[IMAGE_URL_MAX_LEN] = {0};  // the URL image_etag came from
static char legacy_download_scope[DOWNLOAD_SCOPE_LEN + 1];

// Power
static bool deep_sleep_enabled = true;
// A single NVS record keeps the module and its wiring together. A different
// board's Wake pin could be an active-high input on this one.
typedef struct {
    uint8_t wake_key;
    uint8_t enabled;
    uint8_t gpio;
    char mac[18];
    uint8_t on_connect;  // Absent in the original pulse-only record
} bt_wake_record_t;
static bt_wake_config_t bt_wake;
static bool low_battery_indicator = true;  // Badge on the picture when the battery is low
static int low_battery_threshold = LOW_BATTERY_THRESHOLD_DEFAULT;

// AI API Keys
static char openai_api_key[AI_API_KEY_MAX_LEN] = {0};
static char google_api_key[AI_API_KEY_MAX_LEN] = {0};

// Firmware updates
static bool auto_update = false;  // Install updates from the selected channel

// Debugging
static bool debug_log_enabled = false;

// Config sync
static int64_t config_last_updated = 0;
// Touches since boot: a server payload applies only if none came after its ask
static uint32_t config_edits = 0;

static void load_ap_password(nvs_handle_t nvs_handle, const char *key, char *dest)
{
    size_t len = SETUP_AP_PASSWORD_LEN + 1;
    if (nvs_get_str(nvs_handle, key, dest, &len) != ESP_OK ||
        strlen(dest) != SETUP_AP_PASSWORD_LEN) {
        dest[0] = '\0';
    }
}

// Best-effort cron rule for a legacy rotation interval (seconds)
static void cron_from_legacy_interval(int seconds, char *out, size_t out_len)
{
    if (seconds >= 3600 && seconds % 3600 == 0) {
        int hours = seconds / 3600;
        if (hours <= 1) {
            snprintf(out, out_len, "0 * *");
        } else if (hours >= 24) {
            snprintf(out, out_len, "0 0 *");
        } else {
            snprintf(out, out_len, "0 */%d *", hours);
        }
    } else if (seconds >= 60 && 3600 % seconds == 0) {
        snprintf(out, out_len, "*/%d * *", seconds / 60);
    } else {
        // e.g. 90 min: approximate to hourly
        snprintf(out, out_len, "0 * *");
    }
}

// Splits a '\n'-joined rotate_cron into normalized rules, skipping empty and
// over-long ones
static int split_rules(const char *joined, char (*out)[CRON_RULE_MAX_LEN], int max)
{
    int n = 0;
    const char *p = joined;
    while (p && *p && n < max) {
        const char *nl = strchr(p, '\n');
        size_t len = nl ? (size_t) (nl - p) : strlen(p);
        char rule[CRON_RULE_MAX_LEN];
        if (len > 0 && len < CRON_RULE_MAX_LEN) {
            memcpy(rule, p, len);
            rule[len] = '\0';
            if (schedule_rule_normalize(rule, out[n], CRON_RULE_MAX_LEN) && out[n][0] != '\0') {
                n++;
            }
        }
        p = nl ? nl + 1 : NULL;
    }
    return n;
}

static void flatten_rules(void)
{
    cron_rule_count = 0;
    for (int i = 0; i < sched_count; i++) {
        for (int r = 0; r < scheds[i].n_rules && cron_rule_count < MAX_CRON_RULES; r++) {
            memcpy(cron_rules_store[cron_rule_count++], scheds[i].rules[r], CRON_RULE_MAX_LEN);
        }
    }
}

// The NVS form of the schedules (cJSON-allocated), or NULL when it is too big
// for NVS or out of memory
static char *schedules_store_json(const schedule_t *s, int n, esp_err_t *err)
{
    cJSON *arr = schedules_to_json(s, n, false);
    char *json = arr ? cJSON_PrintUnformatted(arr) : NULL;
    cJSON_Delete(arr);
    *err = json ? ESP_OK : ESP_ERR_NO_MEM;
    if (json && strlen(json) >= SCHEDULE_STORE_MAX_LEN) {
        ESP_LOGW(TAG, "Schedules need %zu bytes, more than NVS takes", strlen(json));
        cJSON_free(json);
        *err = ESP_ERR_INVALID_SIZE;
        return NULL;
    }
    return json;
}

static uint32_t schedule_rand32(void)
{
    return esp_random();
}

// Saves the schedules, and the first one's settings and every rule under
// the keys of firmware before schedules, so a rollback runs them
static esp_err_t mirror_etag(nvs_handle_t h, const char *first_url);
static uint32_t cert_sum(const uint8_t *der, size_t len);
static void adopt_legacy_pin(const uint8_t *der, size_t len, bool erased, const char *srv,
                             const char *legacy_url, bool have_pins, bool replaced);
static esp_err_t pins_save_locked(const char *first_url, bool pins_first);
static void drop_unused_pins(const schedule_t *s, int n);

static esp_err_t schedules_persist(const schedule_t *s, int n)
{
    esp_err_t json_err;
    char *json = schedules_store_json(s, n, &json_err);
    if (!json) {
        return json_err;
    }
    char joined[MAX_CRON_RULES * CRON_RULE_MAX_LEN];
    joined[0] = '\0';
    size_t off = 0;
    for (int i = 0; i < n; i++) {
        for (int r = 0; r < s[i].n_rules; r++) {
            int w = snprintf(joined + off, sizeof(joined) - off, "%s%s", off ? "\n" : "",
                             s[i].rules[r]);
            if (w > 0 && (size_t) w < sizeof(joined) - off) {
                off += w;
            }
        }
    }
    const schedule_t *first = &s[0];
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        // The schedules first, marked as ahead of the older keys until those
        // are written too, so a power cut in between isn't taken for an older
        // firmware's edits at the next boot
        err = nvs_set_u32(h, NVS_ROTATE_MIRROR_PENDING_KEY,
                          cert_sum((const uint8_t *) json, strlen(json) + 1));
        if (err == ESP_OK) {
            err = nvs_set_str(h, NVS_ROTATE_SCHEDULES_KEY, json);
        }
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        if (err == ESP_OK) {
            esp_err_t m = nvs_set_str(h, NVS_ROTATE_CRON_KEY, joined);
            if (m == ESP_OK) {
                m = nvs_set_u8(
                    h, NVS_ROTATION_MODE_KEY,
                    first->source == RULE_SOURCE_URL ? ROTATION_MODE_URL : ROTATION_MODE_STORAGE);
            }
            if (m == ESP_OK) {
                m = nvs_set_u8(h, NVS_SD_ROTATION_MODE_KEY,
                               first->sequential ? SD_ROTATION_SEQUENTIAL : SD_ROTATION_RANDOM);
            }
            if (m == ESP_OK) {
                m = first->url[0] != '\0' ? nvs_set_str(h, NVS_IMAGE_URL_KEY, first->url)
                                          : nvs_erase_key(h, NVS_IMAGE_URL_KEY);
                m = m == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : m;
            }
            if (m == ESP_OK) {
                m = nvs_set_str(h, NVS_ACCESS_TOKEN_KEY, first->access_token);
            }
            if (m == ESP_OK) {
                m = nvs_set_str(h, NVS_HTTP_HEADER_KEY_KEY, first->header_key);
            }
            if (m == ESP_OK) {
                m = nvs_set_str(h, NVS_HTTP_HEADER_VALUE_KEY, first->header_value);
            }
            if (m == ESP_OK) {
                m = nvs_set_u8(h, NVS_SAVE_DOWNLOADED_KEY, first->save_downloaded ? 1 : 0);
            }
            if (m == ESP_OK) {
                m = mirror_etag(h, first->url);
            }
            // Left marked when they didn't all land: the next boot rewrites them
            if (m == ESP_OK) {
                nvs_erase_key(h, NVS_ROTATE_MIRROR_PENDING_KEY);
            } else {
                ESP_LOGW(TAG, "Older keys not all saved; they are rewritten at boot");
            }
            nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to save the schedules: %s", esp_err_to_name(err));
    }
    cJSON_free(json);
    return err;
}

// What firmware before schedules stored, read to migrate it, or to take what
// such a firmware changed after a rollback
typedef struct {
    bool has_cron, has_mode, has_sd, has_url, has_token, has_hk, has_hv, has_save;
    bool url_known;  // has_url, or erased: not a key that failed to read
    char cron[MAX_CRON_RULES * CRON_RULE_MAX_LEN];
    uint8_t mode, sd, save;
    char url[IMAGE_URL_MAX_LEN];
    char token[ACCESS_TOKEN_MAX_LEN];
    char hk[HTTP_HEADER_KEY_MAX_LEN];
    char hv[HTTP_HEADER_VALUE_MAX_LEN];
} legacy_settings_t;

static bool get_str(nvs_handle_t h, const char *key, char *out, size_t size)
{
    size_t len = size;
    if (nvs_get_str(h, key, out, &len) == ESP_OK) {
        return true;
    }
    out[0] = '\0';
    return false;
}

static void legacy_read(nvs_handle_t h, legacy_settings_t *l)
{
    l->has_cron = get_str(h, NVS_ROTATE_CRON_KEY, l->cron, sizeof(l->cron));
    l->has_mode = nvs_get_u8(h, NVS_ROTATION_MODE_KEY, &l->mode) == ESP_OK;
    l->has_sd = nvs_get_u8(h, NVS_SD_ROTATION_MODE_KEY, &l->sd) == ESP_OK;
    l->has_url = get_str(h, NVS_IMAGE_URL_KEY, l->url, sizeof(l->url));
    size_t probe = 0;
    l->url_known =
        l->has_url || nvs_get_str(h, NVS_IMAGE_URL_KEY, NULL, &probe) == ESP_ERR_NVS_NOT_FOUND;
    l->has_token = get_str(h, NVS_ACCESS_TOKEN_KEY, l->token, sizeof(l->token));
    l->has_hk = get_str(h, NVS_HTTP_HEADER_KEY_KEY, l->hk, sizeof(l->hk));
    l->has_hv = get_str(h, NVS_HTTP_HEADER_VALUE_KEY, l->hv, sizeof(l->hv));
    l->has_save = nvs_get_u8(h, NVS_SAVE_DOWNLOADED_KEY, &l->save) == ESP_OK;
}

// A stored setting that isn't the first schedule's was written by a firmware
// without schedules: it goes to every schedule, like an old client's write.
// Returns 1 when anything changed, 0 when not, -1 when out of memory (the
// rules unchanged).
static int legacy_apply(const legacy_settings_t *l, schedule_t *s, int *n)
{
    // Compared with the first schedule as it was: changed rules may drop it
    schedule_t *first = psram_calloc(1, sizeof(*first));
    if (!first) {
        return -1;
    }
    *first = s[0];
    bool changed = false;
    if (l->has_cron) {
        char rules[MAX_CRON_RULES][CRON_RULE_MAX_LEN];
        int nr = split_rules(l->cron, rules, MAX_CRON_RULES);
        bool same = nr == schedules_rule_count(s, *n);
        for (int i = 0, k = 0; same && i < *n; i++) {
            for (int r = 0; same && r < s[i].n_rules; r++, k++) {
                same = strcmp(s[i].rules[r], rules[k]) == 0;
            }
        }
        if (nr > 0 && !same) {
            const char *ptrs[MAX_CRON_RULES];
            for (int i = 0; i < nr; i++) {
                ptrs[i] = rules[i];
            }
            int kept = schedules_carry_rules(s, *n, ptrs, nr);
            if (kept < 0) {
                // Not saved over: the next boot tries again
                free(first);
                return -1;
            }
            *n = kept;
            changed = true;
        }
    }
#define LEGACY_SET(cond, field, value)       \
    if ((cond) && first->field != (value)) { \
        for (int i = 0; i < *n; i++) {       \
            s[i].field = (value);            \
        }                                    \
        changed = true;                      \
    }
#define LEGACY_SET_STR(cond, field, value)                           \
    if ((cond) && strcmp(first->field, (value)) != 0) {              \
        for (int i = 0; i < *n; i++) {                               \
            snprintf(s[i].field, sizeof(s[i].field), "%s", (value)); \
        }                                                            \
        changed = true;                                              \
    }
    LEGACY_SET(l->has_mode, source,
               l->mode == ROTATION_MODE_URL ? RULE_SOURCE_URL : RULE_SOURCE_STORAGE);
    LEGACY_SET(l->has_sd, sequential, l->sd == SD_ROTATION_SEQUENTIAL);
    // An older firmware clears the URL by erasing its key; one that failed to
    // read changes nothing (codex review)
    LEGACY_SET_STR(l->url_known, url, l->url);
    LEGACY_SET_STR(l->has_token, access_token, l->token);
    LEGACY_SET_STR(l->has_hk, header_key, l->hk);
    LEGACY_SET_STR(l->has_hv, header_value, l->hv);
    LEGACY_SET(l->has_save, save_downloaded, l->save != 0);
#undef LEGACY_SET
#undef LEGACY_SET_STR
    free(first);
    return changed ? 1 : 0;
}

// Whether the stored schedules couldn't be read at boot: the fallback holds
// only the first schedule's settings, so nothing else may be dropped for it
static bool scheds_partial;

// Builds the schedules at boot: the stored ones, else (a frame updated from
// firmware before them, or a fresh one) one holding the older settings
static void load_schedules(const legacy_settings_t *l, const char *stored, bool unreadable,
                           bool mirror_pending, bool from_interval, int32_t interval)
{
    int n = -1;
    if (stored) {
        cJSON *arr = cJSON_Parse(stored);
        char err[96];
        n = schedules_from_json(arr, NULL, 0, scheds, MAX_CRON_RULES, err, sizeof(err));
        cJSON_Delete(arr);
        if (n < 0) {
            // Bad, or no memory to parse it: kept for a later boot either way
            ESP_LOGW(TAG, "Stored schedules unreadable (%s); taking the older settings", err);
            unreadable = true;
        }
    }
    bool save;
    if (n > 0 && mirror_pending) {
        // The older keys lag a save that was cut short: rewritten, not taken
        save = true;
    } else if (n > 0) {
        // Out of memory: nothing taken, nothing saved over
        save = legacy_apply(l, scheds, &n) > 0;
    } else {
        memset(scheds, 0, sizeof(*scheds));
        n = 1;
        schedule_t *s = &scheds[0];
        strcpy(s->id, DEFAULT_SCHEDULE_ID);
        s->source = storage_has_persistent_storage() ? RULE_SOURCE_STORAGE : RULE_SOURCE_URL;
        // The old image server pushed config; settings that can't be read
        // aren't a migration, so their server gets no say
        s->manage_config = !unreadable && l->has_url && l->url[0] != '\0';
        // Downloads copies saved so far came from that URL's server
        if (!unreadable && !stored && l->url[0] != '\0') {
            download_scope_of(l->url, legacy_download_scope);
            nvs_handle_t h;
            if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
                nvs_set_str(h, NVS_DOWNLOAD_SCOPE0_KEY, legacy_download_scope);
                nvs_commit(h);
                nvs_close(h);
            }
        }
        if (from_interval) {
            cron_from_legacy_interval((int) interval, s->rules[0], CRON_RULE_MAX_LEN);
            s->n_rules = 1;
            ESP_LOGI(TAG, "Migrated legacy interval %d s -> cron \"%s\"", (int) interval,
                     s->rules[0]);
        } else if (l->has_cron) {
            s->n_rules = split_rules(l->cron, s->rules, MAX_CRON_RULES);
        }
        if (s->n_rules == 0) {
            // Kept in memory only; saved with the first change
            s->n_rules = split_rules(DEFAULT_ROTATE_CRON, s->rules, MAX_CRON_RULES);
        }
        legacy_apply(l, scheds, &n);
        // Not over stored schedules this boot couldn't read: the next may
        save = !unreadable && (l->has_cron || from_interval || stored);
        if (unreadable) {
            ESP_LOGW(TAG, "Stored schedules unreadable; running on the older settings");
        }
    }
    scheds_partial = unreadable;
    sched_count = n;
    save = schedules_assign_ids(scheds, n, schedule_rand32) || save;
    flatten_rules();
    if (save) {
        schedules_persist(scheds, n);
    }
    ESP_LOGI(TAG, "%d schedule(s), %d cron rule(s)", sched_count, cron_rule_count);
}

esp_err_t config_manager_init(void)
{
    ESP_LOGI(TAG, "Initializing config manager");
    ca_cert_lock = xSemaphoreCreateMutex();
    sched_lock = xSemaphoreCreateMutex();
    write_lock = xSemaphoreCreateMutex();
    if (!ca_cert_lock || !sched_lock || !write_lock) {
        return ESP_ERR_NO_MEM;
    }
    // What the pins are is read below, from nothing
    pin_store_clear(&pins);
    pins_unreadable = false;
    pins_deferred_drop[0] = '\0';
    keep_n = -1;

    // The schedules are built after the read-only handle closes, since
    // migration needs a read-write one.
    if (!scheds) {
        scheds = psram_calloc(MAX_CRON_RULES, sizeof(*scheds));
    }
    legacy_settings_t *legacy = calloc(1, sizeof(*legacy));
    if (!scheds || !legacy) {
        free(legacy);
        return ESP_ERR_NO_MEM;
    }
    char *stored_scheds = NULL;
    char legacy_etag[HTTP_ETAG_MAX_LEN] = "";
    bool stored_unreadable = false;
    bool cert_replaced = false;      // ca_cert isn't the one this firmware saved
    bool have_pins = false;          // ca_pins was stored: not a migration
    uint8_t *legacy_der = NULL;      // ca_cert, which older firmware reads and writes
    bool legacy_der_erased = false;  // not there at all: not a failed read
    size_t legacy_der_len = 0;
    char legacy_srv[IMAGE_URL_MAX_LEN] = "";
    bool mirror_pending = false;
    bool pending_stale = false;  // a checksum of schedules never stored
    int32_t legacy_interval = 0;
    bool migrate_legacy_interval = false;

    wifi_ssid[0] = '\0';
    wifi_password[0] = '\0';
    wifi_op_mode = WIFI_OP_MODE_STA;
    hotspot_password[0] = '\0';
    setup_password[0] = '\0';
    hotspot_qr_pending = false;

    size_t pin_count;
    const int *gpios = config_manager_bt_wake_pins(&pin_count);
    bt_wake = (bt_wake_config_t){.gpio = pin_count ? gpios[0] : -1};
    nvs_handle_t nvs_handle;
    tailscale_mode = TAILSCALE_OFF;
    display_orientation = BOARD_HAL_DEFAULT_ORIENTATION;
    esp_err_t open_err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    bool orientation_unset = open_err == ESP_ERR_NVS_NOT_FOUND;
    if (open_err != ESP_OK && open_err != ESP_ERR_NVS_NOT_FOUND) {
        tailscale_mode = TAILSCALE_UNREADABLE;
    }
    if (open_err == ESP_OK) {
        // General
        size_t device_name_len = DEVICE_NAME_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_DEVICE_NAME_KEY, device_name, &device_name_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded device name from NVS: %s", device_name);
        } else {
            strncpy(device_name, DEFAULT_DEVICE_NAME, DEVICE_NAME_MAX_LEN - 1);
            device_name[DEVICE_NAME_MAX_LEN - 1] = '\0';
            ESP_LOGI(TAG, "No device name in NVS, using default: %s", device_name);
        }

        uint8_t stored_orientation = DISPLAY_ORIENTATION_LANDSCAPE;
        esp_err_t orientation_err =
            nvs_get_u8(nvs_handle, NVS_DISPLAY_ORIENTATION_KEY, &stored_orientation);
        orientation_unset = orientation_err == ESP_ERR_NVS_NOT_FOUND;
        if (orientation_err == ESP_OK) {
            display_orientation = (display_orientation_t) stored_orientation;
            ESP_LOGI(
                TAG, "Loaded display orientation from NVS: %s",
                display_orientation == DISPLAY_ORIENTATION_LANDSCAPE ? "landscape" : "portrait");
        }

        int32_t stored_display_rotation_deg = 0;
        if (nvs_get_i32(nvs_handle, NVS_DISPLAY_ROTATION_DEG_KEY, &stored_display_rotation_deg) ==
            ESP_OK) {
            // A legacy 90/270 would break the native layout the streaming pipeline
            // assumes (see apply_config_from_json); keep the board default
            if (stored_display_rotation_deg == 0 || stored_display_rotation_deg == 180) {
                display_rotation_deg = stored_display_rotation_deg;
                ESP_LOGI(TAG, "Loaded display rotation from NVS: %d degrees", display_rotation_deg);
            } else {
                ESP_LOGW(TAG, "Ignoring unsupported stored display rotation %ld degrees",
                         (long) stored_display_rotation_deg);
            }
        }

        size_t tz_len = TIMEZONE_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_TIMEZONE_KEY, tz_string, &tz_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded timezone from NVS: %s", tz_string);
        } else {
            strncpy(tz_string, DEFAULT_TIMEZONE, TIMEZONE_MAX_LEN - 1);
            tz_string[TIMEZONE_MAX_LEN - 1] = '\0';
            ESP_LOGI(TAG, "No timezone in NVS, using default: %s", tz_string);
        }

        // Network
        // No WiFi network or image URL is made up: they stay empty until set
        size_t wifi_ssid_len = WIFI_SSID_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_WIFI_SSID_KEY, wifi_ssid, &wifi_ssid_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded WiFi SSID from NVS: %s", wifi_ssid);
        }

        size_t wifi_pass_len = WIFI_PASS_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_WIFI_PASS_KEY, wifi_password, &wifi_pass_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded WiFi password from NVS (length: %zu)", wifi_pass_len);
        }

        uint8_t stored_op_mode = WIFI_OP_MODE_STA;
        if (nvs_get_u8(nvs_handle, NVS_WIFI_OP_MODE_KEY, &stored_op_mode) == ESP_OK &&
            stored_op_mode == WIFI_OP_MODE_HOTSPOT) {
            wifi_op_mode = WIFI_OP_MODE_HOTSPOT;
        }
        ESP_LOGI(TAG, "WiFi mode: %s", wifi_mode_name(wifi_op_mode));

        load_ap_password(nvs_handle, NVS_HOTSPOT_PASS_KEY, hotspot_password);
        load_ap_password(nvs_handle, NVS_SETUP_PASS_KEY, setup_password);
        uint8_t stored_qr_pending = 0;
        if (nvs_get_u8(nvs_handle, NVS_HOTSPOT_QR_KEY, &stored_qr_pending) == ESP_OK) {
            hotspot_qr_pending = stored_qr_pending != 0;
        }

        uint8_t stored_ip_mode = IP_MODE_DHCP;
        if (nvs_get_u8(nvs_handle, NVS_IP_MODE_KEY, &stored_ip_mode) == ESP_OK) {
            ip_mode = (ip_mode_t) stored_ip_mode;
        }
        size_t addr_len = sizeof(static_ip);
        nvs_get_str(nvs_handle, NVS_STATIC_IP_KEY, static_ip, &addr_len);
        addr_len = sizeof(static_netmask);
        nvs_get_str(nvs_handle, NVS_STATIC_NETMASK_KEY, static_netmask, &addr_len);
        addr_len = sizeof(static_gateway);
        nvs_get_str(nvs_handle, NVS_STATIC_GATEWAY_KEY, static_gateway, &addr_len);
        addr_len = sizeof(dns_server);
        nvs_get_str(nvs_handle, NVS_DNS_SERVER_KEY, dns_server, &addr_len);
        if (ip_mode == IP_MODE_STATIC) {
            ESP_LOGI(TAG, "Static IP configured: %s/%s gw %s dns %s", static_ip, static_netmask,
                     static_gateway, dns_server[0] ? dns_server : "(auto)");
        } else if (dns_server[0]) {
            ESP_LOGI(TAG, "DNS override configured: %s", dns_server);
        }

        size_t ntp_server_len = NTP_SERVER_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_NTP_SERVER_KEY, ntp_server, &ntp_server_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded NTP server from NVS: %s", ntp_server);
        } else {
            strncpy(ntp_server, DEFAULT_NTP_SERVER, NTP_SERVER_MAX_LEN - 1);
            ntp_server[NTP_SERVER_MAX_LEN - 1] = '\0';
            ESP_LOGI(TAG, "No NTP server in NVS, using default: %s", ntp_server);
        }

        // Device API password
        size_t http_password_len = HTTP_PASSWORD_MAX_LEN;
        esp_err_t pw_err =
            nvs_get_str(nvs_handle, NVS_HTTP_PASSWORD_KEY, http_password, &http_password_len);
        if (pw_err != ESP_OK) {
            // Not found means auth off. Other errors fail open too: the routes that
            // could repair it, factory reset included, sit behind the same gate, so
            // a lockout would need a reflash.
            if (pw_err != ESP_ERR_NVS_NOT_FOUND) {
                ESP_LOGE(TAG, "Failed to read HTTP API password (%s); auth is OFF",
                         esp_err_to_name(pw_err));
            }
            http_password[0] = '\0';
        }

        // Tailscale
        uint8_t stored_tailscale;
        esp_err_t ts_err = nvs_get_u8(nvs_handle, NVS_TAILSCALE_KEY, &stored_tailscale);
        // Only a missing key means the owner never opted in. Keep private routes
        // reserved on corrupt data or read errors, and don't start a tunnel.
        if (ts_err != ESP_ERR_NVS_NOT_FOUND) {
            tailscale_mode = ts_err == ESP_OK && stored_tailscale >= TAILSCALE_ON &&
                                     stored_tailscale <= TAILSCALE_DISCONNECTED
                                 ? (tailscale_mode_t) stored_tailscale
                                 : TAILSCALE_UNREADABLE;
        }

        // Home Assistant
        size_t ha_url_len = HA_URL_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_HA_URL_KEY, ha_url, &ha_url_len) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded HA URL from NVS: %s", ha_url);
        } else {
            strncpy(ha_url, DEFAULT_HA_URL, HA_URL_MAX_LEN - 1);
            ha_url[HA_URL_MAX_LEN - 1] = '\0';
            ESP_LOGI(TAG, "No HA URL in NVS, using default (empty)");
        }
        size_t status_url_len = sizeof(status_url);
        if (nvs_get_str(nvs_handle, NVS_STATUS_URL_KEY, status_url, &status_url_len) != ESP_OK) {
            status_url[0] = '\0';
        }

        // Auto Rotate
        uint8_t stored_enabled = 0;
        if (nvs_get_u8(nvs_handle, NVS_AUTO_ROTATE_KEY, &stored_enabled) == ESP_OK) {
            auto_rotate_enabled = (stored_enabled != 0);
            ESP_LOGI(TAG, "Loaded auto-rotate enabled from NVS: %s",
                     auto_rotate_enabled ? "yes" : "no");
        }

        // Schedules, and the settings of firmware before them
        legacy_read(nvs_handle, legacy);
        // Missing only when NVS says so: one it couldn't read is left as it is
        size_t sched_len = 0;
        esp_err_t sched_err = nvs_get_str(nvs_handle, NVS_ROTATE_SCHEDULES_KEY, NULL, &sched_len);
        if (sched_err == ESP_OK) {
            stored_scheds = malloc(sched_len);
            sched_err = stored_scheds ? nvs_get_str(nvs_handle, NVS_ROTATE_SCHEDULES_KEY,
                                                    stored_scheds, &sched_len)
                                      : ESP_ERR_NO_MEM;
            if (sched_err != ESP_OK) {
                free(stored_scheds);
                stored_scheds = NULL;
            }
        }
        stored_unreadable = sched_err != ESP_OK && sched_err != ESP_ERR_NVS_NOT_FOUND;
        uint32_t pending = 0;
        bool has_pending =
            nvs_get_u32(nvs_handle, NVS_ROTATE_MIRROR_PENDING_KEY, &pending) == ESP_OK;
        // Pending only for the schedules stored: a save cut short before them
        // left the older keys as they were (and maybe an older firmware's
        // edits, still to take; TLA+)
        mirror_pending =
            has_pending && stored_scheds &&
            pending == cert_sum((const uint8_t *) stored_scheds, strlen(stored_scheds) + 1);
        pending_stale = has_pending && !mirror_pending && !stored_unreadable;
        if (!legacy->has_cron &&
            nvs_get_i32(nvs_handle, NVS_ROTATE_INTERVAL_KEY, &legacy_interval) == ESP_OK) {
            migrate_legacy_interval = true;
        }

        int32_t stored_last_index = -1;
        if (nvs_get_i32(nvs_handle, NVS_LAST_INDEX_KEY, &stored_last_index) == ESP_OK) {
            last_index = stored_last_index;
            ESP_LOGI(TAG, "Loaded last index from NVS: %ld", (long) last_index);
        }

        // The pins, and ca_cert: the first schedule's server's pin as older
        // firmware sees it
        size_t blob_len = 0;
        esp_err_t pins_err = nvs_get_blob(nvs_handle, NVS_CA_PINS_KEY, NULL, &blob_len);
        if (pins_err == ESP_OK && blob_len > 0) {
            uint8_t *blob = malloc(blob_len);
            have_pins = blob &&
                        nvs_get_blob(nvs_handle, NVS_CA_PINS_KEY, blob, &blob_len) == ESP_OK &&
                        pin_store_parse(&pins, blob, blob_len);
            free(blob);
            ESP_LOGI(TAG, "Loaded %d pinned certificate(s)", pins.count);
        }
        // Stored but not read: kept for a later boot, never saved over
        pins_unreadable = pins_err != ESP_ERR_NVS_NOT_FOUND && !have_pins;
        blob_len = 0;
        esp_err_t cert_err = nvs_get_blob(nvs_handle, NVS_CA_CERT_KEY, NULL, &blob_len);
        legacy_der_erased = cert_err == ESP_ERR_NVS_NOT_FOUND;
        if (cert_err == ESP_OK && blob_len > 0) {
            legacy_der = malloc(blob_len);
            if (legacy_der &&
                nvs_get_blob(nvs_handle, NVS_CA_CERT_KEY, legacy_der, &blob_len) == ESP_OK) {
                legacy_der_len = blob_len;
            } else {
                free(legacy_der);
                legacy_der = NULL;
            }
        }

        get_str(nvs_handle, NVS_CA_CERT_SERVER_KEY, legacy_srv, sizeof(legacy_srv));
        snprintf(ca_cert_mirror, sizeof(ca_cert_mirror), "%s", legacy_der ? legacy_srv : "");
        ca_cert_mirror_sum = legacy_der ? cert_sum(legacy_der, legacy_der_len) : 0;
        ca_cert_mirror_stale = (legacy_der != NULL) != (legacy_srv[0] != '\0');
        uint32_t sum = 0;
        cert_replaced =
            legacy_der && (nvs_get_u32(nvs_handle, NVS_CA_CERT_SUM_KEY, &sum) != ESP_OK ||
                           sum != cert_sum(legacy_der, legacy_der_len));

        // The ETag is "<url>\n<etag>" under etag_url; image_etag, which older
        // firmware reads, holds it only while it is the first schedule's URL's
        get_str(nvs_handle, NVS_IMAGE_ETAG_KEY, legacy_etag, sizeof(legacy_etag));
        image_etag[0] = '\0';
        etag_url[0] = '\0';
        char owner[IMAGE_URL_MAX_LEN + HTTP_ETAG_MAX_LEN + 1];
        if (get_str(nvs_handle, NVS_ETAG_URL_KEY, owner, sizeof(owner))) {
            char *nl = strchr(owner, '\n');
            size_t url_len = nl ? (size_t) (nl - owner) : 0;
            if (nl && url_len < sizeof(etag_url) && strlen(nl + 1) < sizeof(image_etag)) {
                memcpy(etag_url, owner, url_len);
                etag_url[url_len] = '\0';
                snprintf(image_etag, sizeof(image_etag), "%s", nl + 1);
            }
        }
        get_str(nvs_handle, NVS_DOWNLOAD_SCOPE0_KEY, legacy_download_scope,
                sizeof(legacy_download_scope));

        // Power
        uint8_t deep_sleep_val = 1;
        if (nvs_get_u8(nvs_handle, NVS_DEEP_SLEEP_KEY, &deep_sleep_val) == ESP_OK) {
            deep_sleep_enabled = (deep_sleep_val != 0);
            ESP_LOGI(TAG, "Loaded deep sleep setting from NVS: %s",
                     deep_sleep_enabled ? "enabled" : "disabled");
        }

        bt_wake_record_t stored = {0};
        size_t size = sizeof(stored);
        if (pin_count && nvs_get_blob(nvs_handle, NVS_BT_WAKE_KEY, &stored, &size) == ESP_OK &&
            (size == offsetof(bt_wake_record_t, on_connect) || size == sizeof(stored)) &&
            stored.on_connect <= 1 && bt_wake_mode_valid(stored.on_connect) &&
            stored.wake_key == gpios[0] && stored.enabled <= 1 && bt_wake_pin_valid(stored.gpio) &&
            bt_wake_mac_valid(stored.mac)) {
            bt_wake.enabled = stored.enabled;
            bt_wake.gpio = stored.gpio;
            bt_wake.on_connect = stored.on_connect;
            memcpy(bt_wake.mac, stored.mac, sizeof(bt_wake.mac));
        }

        // Low battery badge
        uint8_t low_batt_ind_val = 1;
        if (nvs_get_u8(nvs_handle, NVS_LOW_BATT_IND_KEY, &low_batt_ind_val) == ESP_OK) {
            low_battery_indicator = (low_batt_ind_val != 0);
        }
        uint8_t low_batt_thr_val = LOW_BATTERY_THRESHOLD_DEFAULT;
        if (nvs_get_u8(nvs_handle, NVS_LOW_BATT_THR_KEY, &low_batt_thr_val) == ESP_OK &&
            low_batt_thr_val >= LOW_BATTERY_THRESHOLD_MIN &&
            low_batt_thr_val <= LOW_BATTERY_THRESHOLD_MAX) {
            low_battery_threshold = low_batt_thr_val;
        }
        ESP_LOGI(TAG, "Low battery badge: %s, threshold %d%%", low_battery_indicator ? "on" : "off",
                 low_battery_threshold);

        // AI API Keys
        size_t openai_key_len = AI_API_KEY_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_OPENAI_API_KEY_KEY, openai_api_key, &openai_key_len) ==
            ESP_OK) {
            ESP_LOGI(TAG, "Loaded OpenAI API Key from NVS");
        }

        size_t google_key_len = AI_API_KEY_MAX_LEN;
        if (nvs_get_str(nvs_handle, NVS_GOOGLE_API_KEY_KEY, google_api_key, &google_key_len) ==
            ESP_OK) {
            ESP_LOGI(TAG, "Loaded Google API Key from NVS");
        }

        // Firmware updates. ota_store loads the channel with its cached offer.
        uint8_t stored_auto_update = 0;
        if (nvs_get_u8(nvs_handle, NVS_AUTO_UPDATE_KEY, &stored_auto_update) == ESP_OK) {
            auto_update = (stored_auto_update != 0);
        }
        ESP_LOGI(TAG, "Automatic firmware updates: %s", auto_update ? "on" : "off");

        // Debugging
        uint8_t debug_log_val = 0;
        if (nvs_get_u8(nvs_handle, NVS_DEBUG_LOG_KEY, &debug_log_val) == ESP_OK) {
            debug_log_enabled = (debug_log_val != 0);
            ESP_LOGI(TAG, "Loaded debug log setting from NVS: %s",
                     debug_log_enabled ? "enabled" : "disabled");
        }

        // Config sync
        if (nvs_get_i64(nvs_handle, NVS_CONFIG_LAST_UPDATED_KEY, &config_last_updated) == ESP_OK) {
            ESP_LOGI(TAG, "Loaded config_last_updated: %lld", (long long) config_last_updated);
        }

        nvs_close(nvs_handle);
    }

    if (orientation_unset && BOARD_HAL_DEFAULT_ORIENTATION != DISPLAY_ORIENTATION_LANDSCAPE) {
        // A frame set up before boards had a default hangs in landscape; an
        // update must not turn its pictures. Saved, so setup can't look like that.
        bool set_up = wifi_ssid[0] != '\0' || wifi_op_mode == WIFI_OP_MODE_HOTSPOT;
        config_manager_set_display_orientation(set_up ? DISPLAY_ORIENTATION_LANDSCAPE
                                                      : BOARD_HAL_DEFAULT_ORIENTATION);
    }

    load_schedules(legacy, stored_scheds, stored_unreadable, mirror_pending,
                   migrate_legacy_interval, legacy_interval);
    // The older key other than what this firmware left there: firmware
    // before schedules (or a rollback to one) wrote it, for its image URL
    // Not while the older keys lag a save cut short: they're stale, not edits
    const char *mirrored = strcmp(etag_url, legacy->url) == 0 ? image_etag : "";
    // Which picture it validates is unknown (such firmware kept it past
    // other pictures), so it goes rather than send a wrong 304 (TLA+)
    if (!mirror_pending && strcmp(legacy_etag, mirrored) != 0) {
        config_manager_set_image_etag("", NULL);
    }
    adopt_legacy_pin(legacy_der, legacy_der_len, legacy_der_erased, legacy_srv, legacy->url,
                     have_pins, cert_replaced);
    free(legacy_der);
    if (!scheds_partial && !pins_unreadable) {
        drop_unused_pins(scheds, sched_count);
    }
    free(stored_scheds);
    free(legacy);

    // Drop the legacy quiet-hours keys; cron rules carry their own hours now
    {
        nvs_handle_t erase_handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &erase_handle) == ESP_OK) {
            bool erased = false;
            const char *legacy_keys[] = {
                NVS_SLEEP_SCHEDULE_ENABLED_KEY,
                NVS_SLEEP_SCHEDULE_START_KEY,
                NVS_SLEEP_SCHEDULE_END_KEY,
                NVS_ROTATE_MIRROR_OLD_KEY,
            };
            for (size_t i = 0; i < sizeof(legacy_keys) / sizeof(legacy_keys[0]); i++) {
                if (nvs_erase_key(erase_handle, legacy_keys[i]) == ESP_OK) {
                    erased = true;
                }
            }
            if (pending_stale &&
                nvs_erase_key(erase_handle, NVS_ROTATE_MIRROR_PENDING_KEY) == ESP_OK) {
                erased = true;
            }
            if (erased) {
                nvs_commit(erase_handle);
                ESP_LOGI(TAG, "Erased legacy sleep-schedule keys from NVS");
            }
            nvs_close(erase_handle);
        }
    }

    setenv("TZ", tz_string, 1);
    tzset();
    ESP_LOGI(TAG, "Timezone set to: %s", tz_string);

    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    char strftime_buf[64];
    strftime(strftime_buf, sizeof(strftime_buf), "%Y-%m-%d %H:%M:%S", &timeinfo);

    struct tm utc_timeinfo;
    gmtime_r(&now, &utc_timeinfo);
    int offset_hours = timeinfo.tm_hour - utc_timeinfo.tm_hour;

    if (offset_hours > 12)
        offset_hours -= 24;
    if (offset_hours < -12)
        offset_hours += 24;

    ESP_LOGI(TAG, "Config manager initialized");
    return ESP_OK;
}
// ============================================================================
// General
// ============================================================================

void config_manager_set_device_name(const char *name)
{
    if (name == NULL) {
        return;
    }

    strncpy(device_name, name, DEVICE_NAME_MAX_LEN - 1);
    device_name[DEVICE_NAME_MAX_LEN - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_DEVICE_NAME_KEY, device_name);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Device name set to: %s", device_name);
}
const char *config_manager_get_device_name(void)
{
    return device_name;
}

void config_manager_set_display_orientation(display_orientation_t orientation)
{
    display_orientation = orientation;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_DISPLAY_ORIENTATION_KEY, (uint8_t) orientation);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Display orientation set to: %s",
             orientation == DISPLAY_ORIENTATION_LANDSCAPE ? "landscape" : "portrait");
}

display_orientation_t config_manager_get_display_orientation(void)
{
    return display_orientation;
}

void config_manager_set_display_rotation_deg(int rotation_deg)
{
    display_rotation_deg = rotation_deg;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_i32(nvs_handle, NVS_DISPLAY_ROTATION_DEG_KEY, rotation_deg);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Display rotation set to %d degrees", rotation_deg);
}

int config_manager_get_display_rotation_deg(void)
{
    return display_rotation_deg;
}

esp_err_t config_manager_set_timezone(const char *tz)
{
    if (tz == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    // A truncated POSIX rule silently loses its DST transitions, so refuse it
    if (strlen(tz) >= TIMEZONE_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }

    strcpy(tz_string, tz);

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_TIMEZONE_KEY, tz_string);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Timezone set to: %s", tz_string);
    return ESP_OK;
}
const char *config_manager_get_timezone(void)
{
    if (tz_string[0] == '\0') {
        return "UTC0";
    }
    return tz_string;
}

// ============================================================================
// Network
// ============================================================================

esp_err_t config_manager_set_wifi_credentials(const char *ssid, const char *password)
{
    if (ssid == NULL || password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    // Copies first: either may be the saved value this overwrites
    char new_ssid[WIFI_SSID_MAX_LEN];
    char new_password[WIFI_PASS_MAX_LEN];
    strlcpy(new_ssid, ssid, sizeof(new_ssid));
    strlcpy(new_password, password, sizeof(new_password));

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_erase_key(nvs_handle, NVS_WIFI_SSID_KEY);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    }
    if (err == ESP_OK) {
        err = nvs_set_str(nvs_handle, NVS_WIFI_PASS_KEY, new_password);
    }
    if (err == ESP_OK) {
        err = nvs_set_str(nvs_handle, NVS_WIFI_SSID_KEY, new_ssid);
    }
    if (err == ESP_OK) {
        err = nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to save the WiFi network: %s", esp_err_to_name(err));
        return err;
    }

    strlcpy(wifi_ssid, new_ssid, sizeof(wifi_ssid));
    strlcpy(wifi_password, new_password, sizeof(wifi_password));
    ESP_LOGI(TAG, "WiFi network set to: %s", wifi_ssid);
    return ESP_OK;
}

const char *config_manager_get_wifi_ssid(void)
{
    return wifi_ssid;
}

const char *config_manager_get_wifi_password(void)
{
    return wifi_password;
}

void config_manager_set_wifi_op_mode(wifi_op_mode_t mode)
{
    wifi_op_mode = mode;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_WIFI_OP_MODE_KEY, (uint8_t) mode);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "WiFi mode set to: %s", wifi_mode_name(mode));
}

wifi_op_mode_t config_manager_get_wifi_op_mode(void)
{
    return wifi_op_mode;
}

// SETUP_AP_PASSWORD_LEN characters or "" for none; any other length is
// rejected, so a new one is drawn
static void save_ap_password(const char *key, char *dest, const char *password)
{
    if (password == NULL || (password[0] && strlen(password) != SETUP_AP_PASSWORD_LEN)) {
        ESP_LOGE(TAG, "Hotspot password must be %d characters", SETUP_AP_PASSWORD_LEN);
        return;
    }
    strlcpy(dest, password, SETUP_AP_PASSWORD_LEN + 1);

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (dest[0]) {
            nvs_set_str(nvs_handle, key, dest);
        } else {
            nvs_erase_key(nvs_handle, key);
        }
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

void config_manager_set_hotspot_password(const char *password)
{
    save_ap_password(NVS_HOTSPOT_PASS_KEY, hotspot_password, password);
}

const char *config_manager_get_hotspot_password(void)
{
    return hotspot_password;
}

void config_manager_set_setup_password(const char *password)
{
    save_ap_password(NVS_SETUP_PASS_KEY, setup_password, password);
}

const char *config_manager_get_setup_password(void)
{
    return setup_password;
}

void config_manager_set_hotspot_qr_pending(bool pending)
{
    hotspot_qr_pending = pending;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (pending) {
            nvs_set_u8(nvs_handle, NVS_HOTSPOT_QR_KEY, 1);
        } else {
            nvs_erase_key(nvs_handle, NVS_HOTSPOT_QR_KEY);
        }
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

bool config_manager_get_hotspot_qr_pending(void)
{
    return hotspot_qr_pending;
}

// ----------------------------------------------------------------------------
// Static IP and DNS override
// ----------------------------------------------------------------------------

static void set_ip_str(const char *nvs_key, char *cache, const char *value)
{
    if (value == NULL) {
        value = "";
    }
    strncpy(cache, value, IP_ADDR_STR_MAX_LEN - 1);
    cache[IP_ADDR_STR_MAX_LEN - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, nvs_key, cache);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

void config_manager_set_ip_mode(ip_mode_t mode)
{
    ip_mode = mode;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_IP_MODE_KEY, (uint8_t) mode);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
    ESP_LOGI(TAG, "IP mode set to: %s", mode == IP_MODE_STATIC ? "static" : "dhcp");
}

ip_mode_t config_manager_get_ip_mode(void)
{
    return ip_mode;
}

void config_manager_set_static_ip(const char *ip)
{
    set_ip_str(NVS_STATIC_IP_KEY, static_ip, ip);
}

const char *config_manager_get_static_ip(void)
{
    return static_ip;
}

void config_manager_set_static_netmask(const char *mask)
{
    set_ip_str(NVS_STATIC_NETMASK_KEY, static_netmask, mask);
}

const char *config_manager_get_static_netmask(void)
{
    return static_netmask;
}

void config_manager_set_static_gateway(const char *gw)
{
    set_ip_str(NVS_STATIC_GATEWAY_KEY, static_gateway, gw);
}

const char *config_manager_get_static_gateway(void)
{
    return static_gateway;
}

void config_manager_set_dns_server(const char *dns)
{
    set_ip_str(NVS_DNS_SERVER_KEY, dns_server, dns);
}

const char *config_manager_get_dns_server(void)
{
    return dns_server;
}

void config_manager_set_ntp_server(const char *server)
{
    if (server == NULL) {
        return;
    }

    strncpy(ntp_server, server, NTP_SERVER_MAX_LEN - 1);
    ntp_server[NTP_SERVER_MAX_LEN - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_NTP_SERVER_KEY, ntp_server);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "NTP server set to: %s", ntp_server);
}

const char *config_manager_get_ntp_server(void)
{
    if (ntp_server[0] == '\0') {
        return DEFAULT_NTP_SERVER;
    }
    return ntp_server;
}

// ============================================================================
// Device API password
// ============================================================================

esp_err_t config_manager_set_http_password(const char *password)
{
    if (password == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    if (strlen(password) >= HTTP_PASSWORD_MAX_LEN) {
        return ESP_ERR_INVALID_SIZE;
    }

    // Persist first so a failed write can't leave a password that vanishes on
    // the next boot
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err == ESP_OK) {
        err = nvs_set_str(nvs_handle, NVS_HTTP_PASSWORD_KEY, password);
        if (err == ESP_OK) {
            err = nvs_commit(nvs_handle);
        }
        nvs_close(nvs_handle);
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to store HTTP API password: %s", esp_err_to_name(err));
        return err;
    }

    strcpy(http_password, password);

    // Never log the value itself
    ESP_LOGI(TAG, "HTTP API password %s", http_password[0] ? "set" : "cleared");
    return ESP_OK;
}

const char *config_manager_get_http_password(void)
{
    return http_password;
}

// ============================================================================
// Tailscale
// ============================================================================

tailscale_mode_t config_manager_get_tailscale(void)
{
    return tailscale_mode;
}

esp_err_t config_manager_set_tailscale(tailscale_mode_t mode)
{
    if (mode != TAILSCALE_DISCONNECTED && mode != TAILSCALE_ON && mode != TAILSCALE_FORGET) {
        return ESP_ERR_INVALID_ARG;
    }
    if (tailscale_mode == TAILSCALE_UNREADABLE && mode != TAILSCALE_FORGET) {
        return ESP_ERR_INVALID_STATE;
    }
    if (mode == TAILSCALE_ON &&
        (wifi_op_mode != WIFI_OP_MODE_STA || tailscale_mode == TAILSCALE_FORGET)) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, NVS_TAILSCALE_KEY, mode);
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err == ESP_OK) {
        tailscale_mode = mode;
    }
    return err;
}

// ============================================================================
// Home Assistant
// ============================================================================

void config_manager_set_ha_url(const char *url)
{
    if (url) {
        strncpy(ha_url, url, HA_URL_MAX_LEN - 1);
        ha_url[HA_URL_MAX_LEN - 1] = '\0';

        // Strip trailing slashes: callers append "/api/...", and Home Assistant
        // 404s on a doubled slash
        size_t len = strlen(ha_url);
        while (len > 0 && ha_url[len - 1] == '/') {
            ha_url[--len] = '\0';
        }

        nvs_handle_t nvs_handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
            nvs_set_str(nvs_handle, NVS_HA_URL_KEY, ha_url);
            nvs_commit(nvs_handle);
            nvs_close(nvs_handle);
        }

        ESP_LOGI(TAG, "HA URL set to: %s", ha_url);
    }
}
const char *config_manager_get_ha_url(void)
{
    return ha_url;
}

// The HTTP task replaces the status URL and the schedules while the rotation
// and sleep tasks read them: both under this lock
#define SCHEDS_LOCK() xSemaphoreTake(sched_lock, portMAX_DELAY)
#define SCHEDS_UNLOCK() xSemaphoreGive(sched_lock)

static bool http_url_valid(const char *url)
{
    const char *host = strncasecmp(url, "http://", 7) == 0    ? url + 7
                       : strncasecmp(url, "https://", 8) == 0 ? url + 8
                                                              : "";
    if (strcspn(host, "/?#") == 0) {
        return false;
    }
    for (const char *p = host; *p; p++) {
        if (*p <= ' ' || *p > '~') {
            return false;
        }
    }
    return true;
}

esp_err_t config_manager_set_status_url(const char *url)
{
    size_t len = strlen(url);
    if (len >= sizeof(status_url) || (len > 0 && !http_url_valid(url))) {
        return ESP_ERR_INVALID_ARG;
    }
    // Every push from the image server repeats it
    if (strcmp(url, status_url) == 0) {
        return ESP_OK;
    }
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(nvs_handle, NVS_STATUS_URL_KEY, url);
    if (err == ESP_OK) {
        err = nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
    if (err == ESP_OK) {
        SCHEDS_LOCK();
        memcpy(status_url, url, len + 1);
        SCHEDS_UNLOCK();
    }
    return err;
}

bool config_manager_copy_status_url(char out[STATUS_URL_MAX_LEN])
{
    SCHEDS_LOCK();
    memcpy(out, status_url, STATUS_URL_MAX_LEN);
    SCHEDS_UNLOCK();
    return out[0] != '\0';
}

// ============================================================================
// Auto Rotate
// ============================================================================

void config_manager_set_auto_rotate(bool enabled)
{
    auto_rotate_enabled = enabled;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_AUTO_ROTATE_KEY, enabled ? 1 : 0);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Auto-rotate %s", enabled ? "enabled" : "disabled");
}

bool config_manager_get_auto_rotate(void)
{
    return auto_rotate_enabled;
}

int config_manager_get_cron_rule_count(void)
{
    return cron_rule_count;
}

const char *config_manager_get_cron_rule(int index)
{
    if (index < 0 || index >= cron_rule_count) {
        return NULL;
    }
    return cron_rules_store[index];
}

// A copy of the schedules with `apply` run on each, saved if it fits NVS
static esp_err_t update_all(void (*apply)(schedule_t *, const void *), const void *arg)
{
    schedule_t *copy = psram_calloc(MAX_CRON_RULES, sizeof(*copy));
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    int n = config_manager_copy_schedules(copy);
    for (int i = 0; i < n; i++) {
        apply(&copy[i], arg);
    }
    esp_err_t err = config_manager_set_schedules(copy, n);
    free(copy);
    return err;
}

esp_err_t config_manager_set_cron_rules(const char *const *rules, int count)
{
    char norm[MAX_CRON_RULES][CRON_RULE_MAX_LEN];
    const char *ptrs[MAX_CRON_RULES];
    int n = 0;
    for (int i = 0; i < count && n < MAX_CRON_RULES; i++) {
        if (rules[i] && schedule_rule_normalize(rules[i], norm[n], CRON_RULE_MAX_LEN) &&
            norm[n][0] != '\0') {
            ptrs[n] = norm[n];
            n++;
        }
    }
    if (n == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    schedule_t *copy = psram_calloc(MAX_CRON_RULES, sizeof(*copy));
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    int kept = schedules_carry_rules(copy, config_manager_copy_schedules(copy), ptrs, n);
    esp_err_t err = kept < 0 ? ESP_ERR_NO_MEM : config_manager_set_schedules(copy, kept);
    free(copy);
    return err;
}

esp_err_t config_manager_set_cron_rules_from_interval(int seconds)
{
    char rule[CRON_RULE_MAX_LEN];
    cron_from_legacy_interval(seconds, rule, sizeof(rule));
    const char *one[1] = {rule};
    return config_manager_set_cron_rules(one, 1);
}

// Pins no schedule's URL uses any more go; ca_cert follows the first schedule
static void drop_unused_pins(const schedule_t *s, int n)
{
    const char *urls[MAX_CRON_RULES];
    for (int i = 0; i < n; i++) {
        urls[i] = s[i].url;
    }
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    keep_n = -1;
    int dropped = pin_store_keep_used(&pins, urls, n);
    int first = pin_store_find(&pins, s[0].url);
    const char *mirror = first >= 0 ? pins.pins[first].server : "";
    if (dropped > 0 || strcmp(mirror, ca_cert_mirror) != 0 || ca_cert_mirror_stale) {
        ca_cert_generation++;
        pins_save_locked(s[0].url, false);
    }
    xSemaphoreGive(ca_cert_lock);
    if (dropped > 0) {
        ESP_LOGI(TAG, "Dropped %d pin(s) no schedule uses any more", dropped);
    }
}

void config_manager_lock_writes(void)
{
    xSemaphoreTake(write_lock, portMAX_DELAY);
}

void config_manager_unlock_writes(void)
{
    xSemaphoreGive(write_lock);
}

esp_err_t config_manager_set_schedules(const schedule_t *s, int n)
{
    if (n < 1 || n > MAX_CRON_RULES || schedules_rule_count(s, n) > MAX_CRON_RULES) {
        return ESP_ERR_INVALID_ARG;
    }
    for (int i = 0; i < n; i++) {
        if (s[i].n_rules < 1) {
            return ESP_ERR_INVALID_ARG;
        }
    }
    schedule_t *copy = psram_calloc(n, sizeof(*copy));
    if (!copy) {
        return ESP_ERR_NO_MEM;
    }
    memcpy(copy, s, sizeof(*copy) * n);
    schedules_assign_ids(copy, n, schedule_rand32);
    esp_err_t json_err;
    char *json = schedules_store_json(copy, n, &json_err);
    if (!json) {
        free(copy);
        return json_err;
    }
    cJSON_free(json);
    // Saved before it is used: settings that would be gone after a reboot
    // are refused now
    esp_err_t err = schedules_persist(copy, n);
    if (err != ESP_OK) {
        free(copy);
        return err;
    }
    SCHEDS_LOCK();
    memcpy(scheds, copy, sizeof(*copy) * n);
    sched_count = n;
    flatten_rules();
    SCHEDS_UNLOCK();
    drop_unused_pins(copy, n);
    free(copy);
    ESP_LOGI(TAG, "%d schedule(s), %d cron rule(s)", n, cron_rule_count);
    return ESP_OK;
}

int config_manager_get_schedule_count(void)
{
    return sched_count;
}

int config_manager_copy_schedules(schedule_t *out)
{
    SCHEDS_LOCK();
    int n = sched_count;
    memcpy(out, scheds, sizeof(*out) * n);
    SCHEDS_UNLOCK();
    return n;
}

bool config_manager_may_manage(const char *url)
{
    SCHEDS_LOCK();
    bool may = schedules_may_manage(scheds, sched_count, url);
    SCHEDS_UNLOCK();
    return may;
}

bool config_manager_copy_schedule(int index, schedule_t *out)
{
    SCHEDS_LOCK();
    bool ok = index >= 0 && index < sched_count;
    if (ok) {
        *out = scheds[index];
    }
    SCHEDS_UNLOCK();
    return ok;
}

bool config_manager_get_schedule_sequential(int index)
{
    SCHEDS_LOCK();
    bool sequential = index >= 0 && index < sched_count && scheds[index].sequential;
    SCHEDS_UNLOCK();
    return sequential;
}

int config_manager_get_compiled_cron_rules(cron_rule_t *out, int max)
{
    int n = 0;
    SCHEDS_LOCK();
    for (int i = 0; i < cron_rule_count && n < max; i++) {
        if (cron_parse(cron_rules_store[i], &out[n])) {
            n++;
        }
    }
    SCHEDS_UNLOCK();
    return n;
}

// What a schedule's slots run: storage needs a frame with storage
static rotation_mode_t source_mode(rule_source_t source)
{
    rotation_mode_t mode = source == RULE_SOURCE_STORAGE && storage_has_persistent_storage()
                               ? ROTATION_MODE_STORAGE
                               : ROTATION_MODE_URL;
    return wifi_mode_rotation(mode, wifi_op_mode);
}

static rotation_mode_t schedule_mode(int i)
{
    SCHEDS_LOCK();
    rule_source_t source = scheds[i < sched_count ? i : 0].source;
    SCHEDS_UNLOCK();
    return source_mode(source);
}

static void set_source(schedule_t *s, const void *arg)
{
    s->source = *(const rule_source_t *) arg;
}

esp_err_t config_manager_set_rotation_mode(rotation_mode_t mode)
{
    if (!storage_has_persistent_storage() && mode == ROTATION_MODE_STORAGE) {
        ESP_LOGE(TAG, "Cannot set rotation mode to STORAGE: Local storage not supported");
        return ESP_ERR_NOT_SUPPORTED;
    }
    rule_source_t source = mode == ROTATION_MODE_URL ? RULE_SOURCE_URL : RULE_SOURCE_STORAGE;
    return update_all(set_source, &source);
}

rotation_mode_t config_manager_get_rotation_mode(void)
{
    return schedule_mode(0);
}

void config_manager_get_rules_by_source(cron_rule_t *url, int *n_url, cron_rule_t *storage,
                                        int *n_storage)
{
    *n_url = 0;
    *n_storage = 0;
    SCHEDS_LOCK();
    for (int i = 0; i < sched_count; i++) {
        bool is_url = source_mode(scheds[i].source) == ROTATION_MODE_URL;
        for (int r = 0; r < scheds[i].n_rules && *n_url + *n_storage < MAX_CRON_RULES; r++) {
            cron_rule_t rule;
            if (!cron_parse(scheds[i].rules[r], &rule)) {
                continue;
            }
            if (is_url) {
                url[(*n_url)++] = rule;
            } else {
                storage[(*n_storage)++] = rule;
            }
        }
    }
    SCHEDS_UNLOCK();
}

int config_manager_get_schedule_at(time_t now)
{
    if (!auto_rotate_enabled) {
        return 0;
    }
    SCHEDS_LOCK();
    int i =
        sched_count > 1 ? schedules_latest(scheds, sched_count, now + EARLY_WAKE_TOLERANCE_SEC) : 0;
    SCHEDS_UNLOCK();
    return i >= 0 ? i : 0;
}

rotation_mode_t config_manager_copy_schedule_at(time_t now, schedule_t *out)
{
    SCHEDS_LOCK();
    int i = auto_rotate_enabled && sched_count > 1
                ? schedules_latest(scheds, sched_count, now + EARLY_WAKE_TOLERANCE_SEC)
                : 0;
    *out = scheds[i >= 0 ? i : 0];
    SCHEDS_UNLOCK();
    return source_mode(out->source);
}

rotation_mode_t config_manager_get_rotation_mode_at(time_t now, int *schedule)
{
    int i = config_manager_get_schedule_at(now);
    if (schedule) {
        *schedule = i;
    }
    return schedule_mode(i);
}

// ============================================================================
// Auto Rotate - storage
// ============================================================================

static void set_order(schedule_t *s, const void *arg)
{
    s->sequential = *(const bool *) arg;
}

esp_err_t config_manager_set_sd_rotation_mode(sd_rotation_mode_t mode)
{
    bool sequential = mode == SD_ROTATION_SEQUENTIAL;
    return update_all(set_order, &sequential);
}

sd_rotation_mode_t config_manager_get_sd_rotation_mode(void)
{
    return config_manager_get_schedule_sequential(0) ? SD_ROTATION_SEQUENTIAL : SD_ROTATION_RANDOM;
}

void config_manager_set_last_index(int32_t index)
{
    last_index = index;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_i32(nvs_handle, NVS_LAST_INDEX_KEY, index);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

int32_t config_manager_get_last_index(void)
{
    return last_index;
}

// ============================================================================
// Auto Rotate - URL
// ============================================================================

static void set_url(schedule_t *s, const void *arg)
{
    snprintf(s->url, sizeof(s->url), "%s", (const char *) arg);
}

esp_err_t config_manager_set_image_url(const char *url)
{
    return update_all(set_url, url ? url : "");
}

const char *config_manager_get_image_url(void)
{
    return scheds[0].url;
}

// FNV-1a: tells this firmware's pin from one older firmware wrote over it
static uint32_t cert_sum(const uint8_t *der, size_t len)
{
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < len; i++) {
        h = (h ^ der[i]) * 16777619u;
    }
    return h;
}

// The first schedule's URL, whose server's pin is ca_cert
static void first_schedule_url(char *out, size_t size)
{
    SCHEDS_LOCK();
    snprintf(out, size, "%s", sched_count > 0 ? scheds[0].url : "");
    SCHEDS_UNLOCK();
}

// ca_cert as the first schedule's server's pin (with its server and
// checksum), for firmware before schedules: server erased first, checksum
// written first, so a reset midway never looks like an older firmware's edit
static esp_err_t mirror_save_locked(nvs_handle_t h, const char *first_url)
{
    int i = pin_store_find(&pins, first_url);
    uint32_t sum = i >= 0 ? cert_sum(pins.pins[i].der, pins.pins[i].len) : 0;
    bool same = ca_cert_mirror_stale ? false
                : i >= 0
                    ? strcmp(ca_cert_mirror, pins.pins[i].server) == 0 && ca_cert_mirror_sum == sum
                    : ca_cert_mirror[0] == '\0';
    if (same) {
        return ESP_OK;
    }
    esp_err_t err = ESP_OK;
    const char *const erase[] = {NVS_CA_CERT_SERVER_KEY, NVS_CA_CERT_KEY, NVS_CA_CERT_SUM_KEY};
    for (int k = 0; k < 3 && err == ESP_OK; k++) {
        err = nvs_erase_key(h, erase[k]);
        err = err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    }
    if (i >= 0 && err == ESP_OK) {
        err = nvs_set_u32(h, NVS_CA_CERT_SUM_KEY, sum);
    }
    if (i >= 0 && err == ESP_OK) {
        err = nvs_set_blob(h, NVS_CA_CERT_KEY, pins.pins[i].der, pins.pins[i].len);
    }
    if (i >= 0 && err == ESP_OK) {
        err = nvs_set_str(h, NVS_CA_CERT_SERVER_KEY, pins.pins[i].server);
    }
    snprintf(ca_cert_mirror, sizeof(ca_cert_mirror), "%s", i >= 0 ? pins.pins[i].server : "");
    ca_cert_mirror_sum = sum;
    // Half written: rewritten whole next time
    ca_cert_mirror_stale = err != ESP_OK;
    return err;
}

// Saves the pins and ca_cert, never over pins that didn't read. What ca_cert
// held of an older firmware's (pins_first) is stored before ca_cert loses it;
// otherwise ca_cert goes first, so an older firmware's edit still in it isn't
// read again over the pins stored after it (TLA+).
static esp_err_t pins_save_locked(const char *first_url, bool pins_first)
{
    if (pins_unreadable) {
        return ESP_ERR_INVALID_STATE;
    }
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    if (!pins_first) {
        err = mirror_save_locked(h, first_url);
    }
    if (err == ESP_OK && pins.count == 0) {
        err = nvs_erase_key(h, NVS_CA_PINS_KEY);
        err = err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    } else if (err == ESP_OK) {
        size_t len = 0;
        uint8_t *blob = pin_store_serialize(&pins, &len);
        err = blob ? nvs_set_blob(h, NVS_CA_PINS_KEY, blob, len) : ESP_ERR_NO_MEM;
        free(blob);
    }
    if (err == ESP_OK && pins_first) {
        err = mirror_save_locked(h, first_url);
    }
    esp_err_t c = nvs_commit(h);
    nvs_close(h);
    return err != ESP_OK ? err : c;
}

// At boot: ca_cert as firmware before schedules left it. Without stored pins
// it is the one pin (a migration); otherwise a different one, or one for a
// changed URL, is what an older firmware pinned for its image URL, and one
// it erased was its URL's pin dropped
static void adopt_legacy_pin(const uint8_t *der, size_t len, bool erased, const char *srv,
                             const char *legacy_url, bool have_pins, bool replaced)
{
    bool save = false;
    // ca_cert matching its checksum is this firmware's copy, ca_cert_srv's (or
    // a copy cut short, nobody's); otherwise older firmware wrote it, for its
    // image URL (TLA+)
    const char *server = !replaced ? srv : legacy_url;
    if (pins_unreadable) {
        // In memory only, until ca_pins reads again
        if (der && server[0] != '\0') {
            pin_store_put(&pins, server, der, len, NULL, 0);
        } else if (erased && srv[0] != '\0') {
            snprintf(pins_deferred_drop, sizeof(pins_deferred_drop), "%s", legacy_url);
        }
        return;
    }
    if (!have_pins) {
        save =
            der && server[0] != '\0' && pin_store_put(&pins, server, der, len, NULL, 0) == ESP_OK;
    } else if (der && replaced && legacy_url[0] != '\0') {
        save = pin_store_put(&pins, legacy_url, der, len, NULL, 0) == ESP_OK;
    } else if (erased && srv[0] != '\0') {
        // Older firmware pins only for its image URL, and leaves ca_cert_srv
        // as it was: the pin it dropped is that URL's server's (TLA+)
        save = pin_store_remove(&pins, legacy_url);
    }
    if (save) {
        char first[IMAGE_URL_MAX_LEN];
        first_schedule_url(first, sizeof(first));
        xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
        ca_cert_generation++;
        pins_save_locked(first, true);
        xSemaphoreGive(ca_cert_lock);
    }
}

// ca_pins read again after it didn't at boot; false while it still doesn't.
// What the boot took from ca_cert meanwhile stays over it (TLA+).
static bool pins_reread_locked(const char *first_url)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK) {
        return false;
    }
    size_t len = 0;
    bool ok = false;
    if (nvs_get_blob(h, NVS_CA_PINS_KEY, NULL, &len) == ESP_OK && len > 0) {
        uint8_t *blob = malloc(len);
        // A pin store is ~4 KB: off the task stack (codex review)
        pin_store_t *fresh = psram_calloc(1, sizeof(*fresh));
        if (blob && fresh && nvs_get_blob(h, NVS_CA_PINS_KEY, blob, &len) == ESP_OK &&
            pin_store_parse(fresh, blob, len)) {
            ok = true;
            for (int i = 0; ok && i < pins.count; i++) {
                ok = pin_store_put(fresh, pins.pins[i].server, pins.pins[i].der, pins.pins[i].len,
                                   NULL, 0) == ESP_OK;
            }
            if (ok) {
                if (pins_deferred_drop[0] != '\0') {
                    pin_store_remove(fresh, pins_deferred_drop);
                    pins_deferred_drop[0] = '\0';
                }
                pin_store_clear(&pins);
                pins = *fresh;
                pins_unreadable = false;
                // What the boot took from ca_cert is stored now, and ca_cert
                // rewritten, before a change moves the image URL it was for
                pins_save_locked(first_url, true);
            } else {
                pin_store_clear(fresh);
            }
        }
        free(fresh);
        free(blob);
    }
    nvs_close(h);
    return ok;
}

esp_err_t config_manager_set_ca_cert_der(const uint8_t *der, size_t len, const char *server)
{
    char first[IMAGE_URL_MAX_LEN];
    first_schedule_url(first, sizeof(first));
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    // A change over pins that didn't read would lose the others'
    if (pins_unreadable && !pins_reread_locked(first)) {
        xSemaphoreGive(ca_cert_lock);
        return ESP_ERR_INVALID_STATE;
    }
    // Put back if it can't be stored: pinned only in memory, it would be gone
    // at the next boot while the schedules needing it stay (codex review)
    pin_store_t *before = psram_calloc(1, sizeof(*before));
    if (!before || !pin_store_copy(before, &pins)) {
        free(before);
        xSemaphoreGive(ca_cert_lock);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = ESP_OK;
    if (der && len > 0) {
        err = pin_store_put(&pins, server, der, len, keep_n >= 0 ? keep_ptrs : NULL, keep_n);
    } else if (server) {
        pin_store_remove(&pins, server);
    } else {
        pin_store_clear(&pins);
    }
    if (err == ESP_OK) {
        ca_cert_generation++;
        err = pins_save_locked(first, false);
        if (err != ESP_OK) {
            pin_store_clear(&pins);
            pins = *before;
            memset(before, 0, sizeof(*before));
            // ca_cert may hold the refused pin already: put it back too
            // (codex review)
            nvs_handle_t h;
            ca_cert_mirror_stale = true;
            if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
                if (mirror_save_locked(h, first) == ESP_OK) {
                    nvs_commit(h);
                }
                nvs_close(h);
            }
        }
    }
    pin_store_clear(before);
    free(before);
    xSemaphoreGive(ca_cert_lock);
    ESP_LOGI(TAG, "Pinned certificates: %d (%s)", pins.count, esp_err_to_name(err));
    return err;
}

bool config_manager_has_ca_cert(void)
{
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    bool set = pins.count > 0;
    xSemaphoreGive(ca_cert_lock);
    return set;
}

bool config_manager_ca_cert_covers(const char *url)
{
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    bool covers = pin_store_find(&pins, url) >= 0;
    xSemaphoreGive(ca_cert_lock);
    return covers;
}

int config_manager_get_ca_cert_servers(char (*out)[IMAGE_URL_MAX_LEN], int max)
{
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    int n = pins.count < max ? pins.count : max;
    for (int i = 0; i < n; i++) {
        snprintf(out[i], IMAGE_URL_MAX_LEN, "%s", pins.pins[i].server);
    }
    xSemaphoreGive(ca_cert_lock);
    return n;
}

uint8_t *config_manager_copy_ca_cert_der(const char *url, size_t *out_len, uint32_t *generation)
{
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    int i = pin_store_find(&pins, url);
    *out_len = i >= 0 ? pins.pins[i].len : 0;
    *generation = ca_cert_generation;
    uint8_t *copy = NULL;
    if (i >= 0) {
        copy = malloc(pins.pins[i].len);
        if (copy) {
            memcpy(copy, pins.pins[i].der, pins.pins[i].len);
        }
    }
    xSemaphoreGive(ca_cert_lock);
    return copy;
}

bool config_manager_clear_ca_cert_der_if_unchanged(const char *url, uint32_t generation)
{
    char first[IMAGE_URL_MAX_LEN];
    first_schedule_url(first, sizeof(first));
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    bool unchanged = generation == ca_cert_generation;
    if (unchanged && pin_store_remove(&pins, url)) {
        ca_cert_generation++;
        pins_save_locked(first, false);
    }
    xSemaphoreGive(ca_cert_lock);
    return unchanged;
}

void config_manager_keep_pins_for(const char *const *urls, int n)
{
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    keep_n = n < MAX_CRON_RULES ? n : MAX_CRON_RULES;
    for (int i = 0; i < keep_n; i++) {
        snprintf(keep_urls[i], sizeof(keep_urls[i]), "%s", urls[i] ? urls[i] : "");
        keep_ptrs[i] = keep_urls[i];
    }
    xSemaphoreGive(ca_cert_lock);
}

void *config_manager_pins_snapshot(uint32_t *generation)
{
    char first[IMAGE_URL_MAX_LEN];
    first_schedule_url(first, sizeof(first));
    pin_store_t *copy = psram_calloc(1, sizeof(*copy));
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    // Whole, if the pins read now: restoring a part over them would lose the
    // rest (codex review)
    if (pins_unreadable) {
        pins_reread_locked(first);
    }
    *generation = ca_cert_generation;
    if (copy && !pin_store_copy(copy, &pins)) {
        free(copy);
        copy = NULL;
    }
    xSemaphoreGive(ca_cert_lock);
    return copy;
}

void config_manager_pins_settle(void *snapshot, uint32_t generation, bool restore)
{
    pin_store_t *snap = snapshot;
    if (!snap) {
        return;
    }
    char first[IMAGE_URL_MAX_LEN];
    first_schedule_url(first, sizeof(first));
    xSemaphoreTake(ca_cert_lock, portMAX_DELAY);
    keep_n = -1;
    if (restore && generation != ca_cert_generation) {
        pin_store_clear(&pins);
        pins = *snap;
        memset(snap, 0, sizeof(*snap));
        ca_cert_generation++;
        pins_save_locked(first, false);
    }
    xSemaphoreGive(ca_cert_lock);
    pin_store_clear(snap);
    free(snap);
}

static void set_token(schedule_t *s, const void *arg)
{
    snprintf(s->access_token, sizeof(s->access_token), "%s", (const char *) arg);
}

esp_err_t config_manager_set_access_token(const char *token)
{
    return token ? update_all(set_token, token) : ESP_OK;
}

const char *config_manager_get_access_token(void)
{
    return scheds[0].access_token;
}

static void set_header_key(schedule_t *s, const void *arg)
{
    snprintf(s->header_key, sizeof(s->header_key), "%s", (const char *) arg);
}

esp_err_t config_manager_set_http_header_key(const char *key)
{
    return key ? update_all(set_header_key, key) : ESP_OK;
}

const char *config_manager_get_http_header_key(void)
{
    return scheds[0].header_key;
}

static void set_header_value(schedule_t *s, const void *arg)
{
    snprintf(s->header_value, sizeof(s->header_value), "%s", (const char *) arg);
}

esp_err_t config_manager_set_http_header_value(const char *value)
{
    return value ? update_all(set_header_value, value) : ESP_OK;
}

const char *config_manager_get_http_header_value(void)
{
    return scheds[0].header_value;
}

static void set_save(schedule_t *s, const void *arg)
{
    s->save_downloaded = *(const bool *) arg;
}

esp_err_t config_manager_set_save_downloaded_images(bool enabled)
{
    return update_all(set_save, &enabled);
}

bool config_manager_get_save_downloaded_images(void)
{
    return scheds[0].save_downloaded;
}

// The older key keeps the ETag only for the first schedule's URL, which is
// what firmware before schedules fetches
static esp_err_t mirror_etag(nvs_handle_t h, const char *first_url)
{
    if (image_etag[0] != '\0' && strcmp(etag_url, first_url) == 0) {
        return nvs_set_str(h, NVS_IMAGE_ETAG_KEY, image_etag);
    }
    esp_err_t err = nvs_erase_key(h, NVS_IMAGE_ETAG_KEY);
    return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
}

void config_manager_set_image_etag(const char *etag, const char *url)
{
    const char *new_etag = etag ? etag : "";
    const char *new_url = new_etag[0] && url ? url : "";

    // Skip unchanged values (including no ETag at all) to avoid NVS wear on every 200
    if (strcmp(image_etag, new_etag) == 0 && strcmp(etag_url, new_url) == 0) {
        return;
    }
    snprintf(image_etag, sizeof(image_etag), "%s", new_etag);
    snprintf(etag_url, sizeof(etag_url), "%s", new_url);

    char first_url[IMAGE_URL_MAX_LEN];
    SCHEDS_LOCK();
    snprintf(first_url, sizeof(first_url), "%s", sched_count ? scheds[0].url : "");
    SCHEDS_UNLOCK();
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (image_etag[0] != '\0') {
            char owner[IMAGE_URL_MAX_LEN + HTTP_ETAG_MAX_LEN + 1];
            snprintf(owner, sizeof(owner), "%s\n%s", etag_url, image_etag);
            nvs_set_str(nvs_handle, NVS_ETAG_URL_KEY, owner);
        } else {
            nvs_erase_key(nvs_handle, NVS_ETAG_URL_KEY);
        }
        mirror_etag(nvs_handle, first_url);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

void config_manager_clear_image_etag(void)
{
    config_manager_set_image_etag("", NULL);
}

const char *config_manager_get_image_etag(const char *url)
{
    return url && etag_url[0] != '\0' && strcmp(url, etag_url) == 0 ? image_etag : "";
}

void config_manager_note_reset_boot(void)
{
    // A reset may have cut in between a picture drawn and its ETag stored, or
    // older firmware may have run: the ETag can't be trusted (TLA+)
    config_manager_clear_image_etag();
}

const char *config_manager_get_legacy_download_scope(void)
{
    return legacy_download_scope;
}

// ============================================================================
// Power
// ============================================================================

void config_manager_set_deep_sleep_enabled(bool enabled)
{
    deep_sleep_enabled = enabled;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_DEEP_SLEEP_KEY, enabled ? 1 : 0);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Deep sleep %s", enabled ? "enabled" : "disabled");
}

bool config_manager_get_deep_sleep_enabled(void)
{
    return deep_sleep_enabled;
}

bt_wake_config_t config_manager_get_bt_wake(void)
{
    config_manager_lock_writes();
    bt_wake_config_t config = bt_wake;
    config_manager_unlock_writes();
    return config;
}

esp_err_t config_manager_update_bt_wake(const bool *enabled, const int *gpio, const char *mode,
                                        const char *mac)
{
    size_t count;
    const int *gpios = config_manager_bt_wake_pins(&count);
    if (!count) {
        return ESP_ERR_NOT_SUPPORTED;
    }
    bt_wake_config_t next = bt_wake;
    if (enabled) {
        next.enabled = *enabled;
    }
    if (gpio) {
        next.gpio = *gpio;
    }
    if (mode) {
        if (strcmp(mode, "link") == 0) {
            next.on_connect = true;
        } else if (strcmp(mode, "pulse") == 0) {
            next.on_connect = false;
        } else {
            return ESP_ERR_INVALID_ARG;
        }
    }
    if (!bt_wake_mode_valid(next.on_connect) || !bt_wake_pin_valid(next.gpio) ||
        (mac && !bt_wake_mac_valid(mac))) {
        return ESP_ERR_INVALID_ARG;
    }
    if (mac) {
        memset(next.mac, 0, sizeof(next.mac));
        for (int i = 0; mac[i]; i++) {
            next.mac[i] = toupper((unsigned char) mac[i]);
        }
    }
    if (next.enabled == bt_wake.enabled && next.gpio == bt_wake.gpio &&
        next.on_connect == bt_wake.on_connect && strcmp(next.mac, bt_wake.mac) == 0) {
        return ESP_OK;
    }
    bt_wake_record_t record = {.wake_key = gpios[0],
                               .enabled = next.enabled,
                               .gpio = next.gpio,
                               .on_connect = next.on_connect};
    memcpy(record.mac, next.mac, sizeof(record.mac));
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h);
    if (err == ESP_OK) {
        err = nvs_set_blob(h, NVS_BT_WAKE_KEY, &record, sizeof(record));
        if (err == ESP_OK) {
            err = nvs_commit(h);
        }
        nvs_close(h);
    }
    if (err == ESP_OK) {
        bt_wake = next;
#ifdef BOARD_HAL_BT_WAKE_BUILTIN
        board_hal_set_bt_power(next.enabled);
#endif
    }
    return err;
}

void config_manager_set_low_battery_indicator(bool enabled)
{
    low_battery_indicator = enabled;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_LOW_BATT_IND_KEY, enabled ? 1 : 0);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

bool config_manager_get_low_battery_indicator(void)
{
    return low_battery_indicator;
}

void config_manager_set_low_battery_threshold(int percent)
{
    if (percent < LOW_BATTERY_THRESHOLD_MIN || percent > LOW_BATTERY_THRESHOLD_MAX) {
        return;
    }
    low_battery_threshold = percent;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_LOW_BATT_THR_KEY, (uint8_t) percent);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

int config_manager_get_low_battery_threshold(void)
{
    return low_battery_threshold;
}

// ============================================================================
// AI API Keys
// ============================================================================

void config_manager_set_openai_api_key(const char *key)
{
    if (key == NULL) {
        return;
    }

    strncpy(openai_api_key, key, AI_API_KEY_MAX_LEN - 1);
    openai_api_key[AI_API_KEY_MAX_LEN - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_OPENAI_API_KEY_KEY, openai_api_key);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "OpenAI API Key set");
}

const char *config_manager_get_openai_api_key(void)
{
    return openai_api_key;
}

void config_manager_set_google_api_key(const char *key)
{
    if (key == NULL) {
        return;
    }

    strncpy(google_api_key, key, AI_API_KEY_MAX_LEN - 1);
    google_api_key[AI_API_KEY_MAX_LEN - 1] = '\0';

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_str(nvs_handle, NVS_GOOGLE_API_KEY_KEY, google_api_key);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Google API Key set");
}

const char *config_manager_get_google_api_key(void)
{
    return google_api_key;
}

// ============================================================================
// Firmware updates
// ============================================================================

esp_err_t config_manager_set_dev_channel(nvs_handle_t ota, bool dev)
{
    return nvs_set_u8(ota, NVS_OTA_DEV_CHANNEL_KEY, dev);
}

bool config_manager_get_dev_channel(nvs_handle_t ota)
{
    uint8_t channel = 0;
    return nvs_get_u8(ota, NVS_OTA_DEV_CHANNEL_KEY, &channel) == ESP_OK && channel == 1;
}

void config_manager_set_auto_update(bool enabled)
{
    auto_update = enabled;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_AUTO_UPDATE_KEY, enabled ? 1 : 0);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Automatic firmware updates %s", enabled ? "on" : "off");
}

bool config_manager_get_auto_update(void)
{
    return auto_update;
}

// ============================================================================
// Debugging
// ============================================================================

void config_manager_set_debug_log_enabled(bool enabled)
{
    debug_log_enabled = enabled;

    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, NVS_DEBUG_LOG_KEY, enabled ? 1 : 0);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }

    ESP_LOGI(TAG, "Debug log %s", enabled ? "enabled" : "disabled");
}

bool config_manager_get_debug_log_enabled(void)
{
    return debug_log_enabled;
}

// ============================================================================
// Config sync
// ============================================================================

void config_manager_set_config_last_updated(int64_t timestamp)
{
    config_last_updated = timestamp;
    config_edits++;
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_i64(nvs_handle, NVS_CONFIG_LAST_UPDATED_KEY, config_last_updated);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

int64_t config_manager_get_config_last_updated(void)
{
    return config_last_updated;
}

uint32_t config_manager_get_config_edits(void)
{
    return config_edits;
}

void config_manager_touch_config(void)
{
    time_t now;
    time(&now);
    config_manager_set_config_last_updated((int64_t) now);
}

void config_manager_touch_config_following(uint32_t *asked)
{
    config_manager_lock_writes();
    bool ours = config_edits == *asked;
    config_manager_touch_config();
    if (ours) {
        *asked = config_edits;
    }
    config_manager_unlock_writes();
}
