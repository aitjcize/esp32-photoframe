#include "ota_manager.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/time.h>
#include <time.h>

#include "board_hal.h"
#include "cJSON.h"
#include "config.h"
#include "config_manager.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_https_ota.h"
#include "esp_idf_version.h"
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "esp_partition.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ha_integration.h"
#include "http_upload.h"
#include "nvs.h"
#include "ota_policy.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "version.h"
#include "wifi_manager.h"

static const char *TAG = "ota_manager";
#define OTA_NVS_NAMESPACE "ota"
#define OTA_NVS_LATEST_VERSION_KEY "latest_ver"
#define OTA_NVS_STATE_KEY "state"
// Set by a scheduled wake that installed an update and restarts into it
#define OTA_NVS_SLEEP_AFTER_KEY "sleep_after"
// The trial of a firmware this frame installed (OTA_TRIAL_MAX_CRASHES): the
// app partition and version it updated from, the version it installed, and the
// crashes so far
#define OTA_NVS_TRIAL_FROM_KEY "trial_from"
#define OTA_NVS_TRIAL_FROM_VER_KEY "trial_from_ver"
#define OTA_NVS_TRIAL_VER_KEY "trial_ver"
#define OTA_NVS_TRIAL_CRASHES_KEY "trial_crashes"
// The last version this frame rolled back from
#define OTA_NVS_ROLLED_BACK_KEY "rolled_back"
#define OTA_CHECK_INTERVAL_SECONDS (24 * 60 * 60)  // 24 hours

static ota_status_t ota_status = {.state = OTA_STATE_IDLE,
                                  .current_version = "",
                                  .latest_version = "",
                                  .error_message = "",
                                  .progress_percent = 0};

// Found in an uploaded image by ota_board_scan_feed (see OTA_BOARD_MARKER)
static const char s_board_marker[] = OTA_BOARD_MARKER BOARD_HAL_NAME;

static SemaphoreHandle_t ota_status_mutex = NULL;
static bool update_available = false;
static char firmware_url[256] = "";

// ota_check_task flags
#define OTA_CHECK_AUTOMATIC (1u << 0)  // the daily or boot check, not a user's "Check"

// A scheduled wake from deep sleep (ota_defer_to_wake): the wake decides when
// to install and sleeps after it instead of restarting.
static bool s_wake_mode = false;
// The automatic check of this wake found a release to install
static volatile bool s_wake_update_pending = false;
// Home Assistant asked this wake to install the latest release (ota_request_install)
static bool s_install_requested = false;
// Install hand-off with a wake about to sleep, under ota_status_mutex: a wake
// that gives up cancels the install unless it is already finishing, and a
// finishing install always runs to the end, so the boot partition never
// changes behind a wake's back
static bool s_install_cancelled = false;
static bool s_install_finishing = false;
// The boot partition now points at a newly installed image; stays set until
// the restart, whatever a later check does to the status
static volatile bool s_installed = false;
// This firmware is on trial (ota_trial_on_boot) until ota_mark_healthy()
static bool s_trial_active = false;
// Read by ota_trial_on_boot(), before ota_manager_init() resets ota_status
static char s_rolled_back_version[32] = "";
static esp_timer_handle_t s_trial_timer = NULL;

// Forward declarations
static void ota_save_status_to_nvs(void);
static void ota_load_status_from_nvs(void);
static esp_err_t ota_check_periodic_callback(void);

static void set_ota_state(ota_state_t state, const char *error_msg)
{
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        ota_status.state = state;
        if (error_msg) {
            snprintf(ota_status.error_message, sizeof(ota_status.error_message), "%s", error_msg);
        } else {
            ota_status.error_message[0] = '\0';
        }
        xSemaphoreGive(ota_status_mutex);
    }
}

static esp_err_t http_event_handler(esp_http_client_event_t *evt)
{
    switch (evt->event_id) {
    case HTTP_EVENT_ERROR:
        ESP_LOGD(TAG, "HTTP_EVENT_ERROR");
        break;
    case HTTP_EVENT_ON_CONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_CONNECTED");
        break;
    case HTTP_EVENT_HEADER_SENT:
        ESP_LOGD(TAG, "HTTP_EVENT_HEADER_SENT");
        break;
    case HTTP_EVENT_ON_HEADER:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_HEADER, key=%s, value=%s", evt->header_key, evt->header_value);
        break;
    case HTTP_EVENT_ON_DATA:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_DATA, len=%d", evt->data_len);
        break;
    case HTTP_EVENT_ON_FINISH:
        ESP_LOGD(TAG, "HTTP_EVENT_ON_FINISH");
        break;
    case HTTP_EVENT_DISCONNECTED:
        ESP_LOGD(TAG, "HTTP_EVENT_DISCONNECTED");
        break;
    case HTTP_EVENT_REDIRECT:
        ESP_LOGD(TAG, "HTTP_EVENT_REDIRECT");
        break;
    default:
        break;
    }
    return ESP_OK;
}

// The v2.19.0 release (16 assets: 8 boards x merged + OTA binary) is 50 KB of response
// JSON, GitHub's per-asset metadata being verbose. The buffer lives in PSRAM, so the cap
// only needs to stop a runaway read, not save memory.
#define GITHUB_RESPONSE_MAX_LEN (256 * 1024)

static esp_err_t fetch_github_release_info(char *latest_version, size_t version_len,
                                           char *download_url, size_t url_len)
{
    esp_err_t err = ESP_FAIL;
    char *response_buffer = NULL;
    int response_len = 0;

    esp_http_client_config_t config = {
        .url = GITHUB_API_URL,
        .event_handler = http_event_handler,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 10000,
        .buffer_size = 4096,
    };

    esp_http_client_handle_t client = esp_http_client_init(&config);
    if (client == NULL) {
        ESP_LOGE(TAG, "Failed to initialize HTTP client");
        return ESP_FAIL;
    }

    // Set User-Agent header (GitHub API requires it)
    esp_http_client_set_header(client, "User-Agent", "ESP32-PhotoFrame");

    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open HTTP connection: %s", esp_err_to_name(err));
        goto cleanup;
    }

    // Negative on a transport error; 0 for a body without a Content-Length,
    // i.e. Transfer-Encoding: chunked (esp_http_client_is_chunked_response()
    // is set then); otherwise the body's length.
    int64_t content_length = esp_http_client_fetch_headers(client);
    int status_code = esp_http_client_get_status_code(client);

    if (status_code != 200) {
        ESP_LOGE(TAG, "HTTP GET failed, status = %d", status_code);
        err = ESP_FAIL;
        goto cleanup;
    }

    if (content_length < 0) {
        ESP_LOGE(TAG, "Failed to read response headers");
        err = ESP_FAIL;
        goto cleanup;
    }

    if (content_length >= INT_MAX) {
        ESP_LOGE(TAG, "Content length overflow: %lld", (long long) content_length);
        err = ESP_FAIL;
        goto cleanup;
    }

    if (content_length > 0) {
        // A fixed Content-Length, read in one call.
        response_buffer = heap_caps_malloc((size_t) content_length + 1, MALLOC_CAP_SPIRAM);
        if (response_buffer == NULL) {
            ESP_LOGE(TAG, "Failed to allocate memory for response");
            err = ESP_ERR_NO_MEM;
            goto cleanup;
        }

        response_len = esp_http_client_read_response(client, response_buffer, (int) content_length);
        if (response_len <= 0) {
            ESP_LOGE(TAG, "Failed to read response");
            err = ESP_FAIL;
            goto cleanup;
        }
    } else {
        // Chunked: GitHub's edge answers /releases/latest this way as often as
        // not (#156). Read into a growing buffer, capped well above the size of
        // a real response, until the client has no more data
        // (esp_http_client_read() returns 0); the client de-chunks the body.
        size_t capacity = 4096;
        size_t total = 0;
        response_buffer = heap_caps_malloc(capacity, MALLOC_CAP_SPIRAM);
        if (response_buffer == NULL) {
            ESP_LOGE(TAG, "Failed to allocate memory for response");
            err = ESP_ERR_NO_MEM;
            goto cleanup;
        }
        while (total + 1 < GITHUB_RESPONSE_MAX_LEN) {
            if (total + 1 >= capacity) {
                size_t new_capacity = capacity * 2;
                if (new_capacity > GITHUB_RESPONSE_MAX_LEN) {
                    new_capacity = GITHUB_RESPONSE_MAX_LEN;
                }
                char *grown = heap_caps_realloc(response_buffer, new_capacity, MALLOC_CAP_SPIRAM);
                if (grown == NULL) {
                    ESP_LOGE(TAG, "Failed to grow response buffer to %zu bytes", new_capacity);
                    err = ESP_ERR_NO_MEM;
                    goto cleanup;
                }
                response_buffer = grown;
                capacity = new_capacity;
            }
            int n =
                esp_http_client_read(client, response_buffer + total, (int) (capacity - total - 1));
            if (n < 0) {
                ESP_LOGE(TAG, "Failed to read response");
                err = ESP_FAIL;
                goto cleanup;
            }
            if (n == 0) {
                break;
            }
            total += (size_t) n;
        }
        if (total == 0) {
            ESP_LOGE(TAG, "Empty response body");
            err = ESP_FAIL;
            goto cleanup;
        }
        response_len = (int) total;
    }

    response_buffer[response_len] = '\0';
    ESP_LOGI(TAG, "Release metadata: %d bytes%s", response_len,
             content_length == 0 ? " (chunked)" : "");

    if (!ota_release_parse(response_buffer, BOARD_HAL_NAME, latest_version, version_len,
                           download_url, url_len)) {
        err = ESP_FAIL;
        goto cleanup;
    }

    err = ESP_OK;
    ESP_LOGI(TAG, "Latest version: %s", latest_version);
    ESP_LOGI(TAG, "Download URL: %s", download_url);

cleanup:
    if (response_buffer) {
        free(response_buffer);
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);

    return err;
}

static bool ota_busy(void)
{
    return ota_status.state == OTA_STATE_CHECKING || ota_status.state == OTA_STATE_DOWNLOADING ||
           ota_status.state == OTA_STATE_INSTALLING;
}

// Move to a busy state if no check or install is running, in one step under the
// mutex, so two callers (an automatic install and a user's Install, say) can't
// both start one. An install also needs a release found by the last check.
static bool reserve(ota_state_t busy_state)
{
    bool reserved = false;
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        // Nothing more once an install has finished: the restart into it is due
        // Installing a release needs one found by a check; an upload doesn't
        if (!ota_busy() && !s_installed &&
            (busy_state != OTA_STATE_DOWNLOADING || update_available)) {
            ota_status.state = busy_state;
            ota_status.error_message[0] = '\0';
            if (busy_state != OTA_STATE_CHECKING) {
                s_install_cancelled = false;
            }
            reserved = true;
        }
        xSemaphoreGive(ota_status_mutex);
    }
    return reserved;
}

// An unattended install skips a frame running on a low battery; the next
// daily check tries again
static bool battery_allows_auto_update(void)
{
    if (!board_hal_is_battery_connected() || board_hal_is_usb_connected()) {
        return true;
    }
    return ota_battery_voltage_allows_auto_update(board_hal_get_battery_voltage());
}

static void ota_check_task(void *pvParameter)
{
    const uint32_t flags = (uint32_t) (uintptr_t) pvParameter;

    ESP_LOGI(TAG, "Checking for firmware updates...");

    set_ota_state(OTA_STATE_CHECKING, NULL);

    char latest_version[32] = {0};
    char download_url[256] = {0};

    esp_err_t err = fetch_github_release_info(latest_version, sizeof(latest_version), download_url,
                                              sizeof(download_url));

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to fetch release info");
        set_ota_state(OTA_STATE_ERROR, "Failed to check for updates");
        vTaskDelete(NULL);
        return;
    }

    // Store latest version and URL
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        snprintf(ota_status.latest_version, sizeof(ota_status.latest_version), "%s",
                 latest_version);
        xSemaphoreGive(ota_status_mutex);
    }
    snprintf(firmware_url, sizeof(firmware_url), "%s", download_url);

    // Compare versions
    int cmp = version_compare(ota_status.current_version, latest_version);

    bool auto_install = ota_should_auto_install(
        (flags & OTA_CHECK_AUTOMATIC) != 0, ota_status.current_version, cmp,
        config_manager_get_auto_update(), latest_version, ota_status.rolled_back_version);
    if (auto_install && s_wake_mode) {
        // Set before the state leaves CHECKING, which is what the wake waits
        // on; it installs after rotating (ota_wake_start_pending_update)
        s_wake_update_pending = true;
    }

    if (cmp < 0) {
        ESP_LOGI(TAG, "Update available: %s -> %s", ota_status.current_version, latest_version);
        update_available = true;
        set_ota_state(OTA_STATE_UPDATE_AVAILABLE, NULL);
    } else {
        ESP_LOGI(TAG, "Already on latest version: %s", ota_status.current_version);
        update_available = false;
        set_ota_state(OTA_STATE_IDLE, NULL);
    }

    // Update last check time after successful check
    ota_update_last_check_time();

    // Save OTA status to NVS for persistence across reboots
    ota_save_status_to_nvs();

    if (auto_install && !s_wake_mode && battery_allows_auto_update()) {
        ESP_LOGI(TAG, "Installing %s automatically", latest_version);
        ota_start_update();
    }

    vTaskDelete(NULL);
}

// Put the firmware just installed on trial: if it doesn't prove itself
// (ota_trial_on_boot), the frame boots this partition again
static void start_trial(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    nvs_handle_t nvs_handle;
    if (running == NULL || nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return;
    }
    // The running firmware's own trial ends here, before its health timer can
    // erase the new records (ota_mark_healthy holds the mutex too)
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    s_trial_active = false;
    if (s_trial_timer) {
        esp_timer_stop(s_trial_timer);
    }
    nvs_set_str(nvs_handle, OTA_NVS_TRIAL_FROM_KEY, running->label);
    nvs_set_str(nvs_handle, OTA_NVS_TRIAL_FROM_VER_KEY, ota_status.current_version);
    nvs_set_str(nvs_handle, OTA_NVS_TRIAL_VER_KEY, ota_status.latest_version);
    nvs_set_u8(nvs_handle, OTA_NVS_TRIAL_CRASHES_KEY, 0);
    nvs_commit(nvs_handle);
    xSemaphoreGive(ota_status_mutex);
    nvs_close(nvs_handle);
}

static void end_trial(nvs_handle_t nvs_handle)
{
    nvs_erase_key(nvs_handle, OTA_NVS_TRIAL_FROM_KEY);
    nvs_erase_key(nvs_handle, OTA_NVS_TRIAL_FROM_VER_KEY);
    nvs_erase_key(nvs_handle, OTA_NVS_TRIAL_VER_KEY);
    nvs_erase_key(nvs_handle, OTA_NVS_TRIAL_CRASHES_KEY);
}

static void record_rolled_back(nvs_handle_t nvs_handle, const char *version)
{
    nvs_set_str(nvs_handle, OTA_NVS_ROLLED_BACK_KEY, version);
    snprintf(s_rolled_back_version, sizeof(s_rolled_back_version), "%s", version);
}

static bool reset_was_crash(void)
{
    switch (esp_reset_reason()) {
    case ESP_RST_PANIC:
    case ESP_RST_INT_WDT:
    case ESP_RST_TASK_WDT:
    case ESP_RST_WDT:
        return true;
    default:
        return false;
    }
}

static bool has_invalid_partition(void)
{
    return esp_ota_get_last_invalid_partition() != NULL;
}

// Software rollback, for frames whose bootloader can't roll back (one flashed
// before CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE; OTA never replaces it), and for
// firmware that gets past ota_manager_init() but then crashes: each crash of a
// firmware on trial counts -- deep-sleep wakes and restarts don't -- and the
// last one sends the frame back to the partition it updated from. Back on that
// partition -- after this, or after the bootloader's own rollback -- the version
// is remembered so automatic updates skip it.
void ota_trial_on_boot(void)
{
    const char *current = esp_app_get_description()->version;

    nvs_handle_t nvs_handle;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return;
    }
    size_t len = sizeof(s_rolled_back_version);
    if (nvs_get_str(nvs_handle, OTA_NVS_ROLLED_BACK_KEY, s_rolled_back_version, &len) != ESP_OK) {
        s_rolled_back_version[0] = '\0';
    } else if (ota_rolled_back_is_stale(current, s_rolled_back_version)) {
        // Since installed by hand, or passed by a newer release
        nvs_erase_key(nvs_handle, OTA_NVS_ROLLED_BACK_KEY);
        nvs_commit(nvs_handle);
        s_rolled_back_version[0] = '\0';
    }

    char from[17] = {0};
    char from_version[32] = {0};
    char version[32] = {0};
    len = sizeof(from);
    if (nvs_get_str(nvs_handle, OTA_NVS_TRIAL_FROM_KEY, from, &len) != ESP_OK) {
        nvs_close(nvs_handle);
        return;
    }
    len = sizeof(from_version);
    nvs_get_str(nvs_handle, OTA_NVS_TRIAL_FROM_VER_KEY, from_version, &len);
    len = sizeof(version);
    nvs_get_str(nvs_handle, OTA_NVS_TRIAL_VER_KEY, version, &len);

    const esp_partition_t *running = esp_ota_get_running_partition();
    uint8_t crashes = 0;
    nvs_get_u8(nvs_handle, OTA_NVS_TRIAL_CRASHES_KEY, &crashes);
    switch (ota_trial_decide(running->label, current, from, from_version, version,
                             has_invalid_partition, reset_was_crash(), &crashes)) {
    case OTA_TRIAL_ROLLED_BACK:
        ESP_LOGW(TAG, "Firmware %s was rolled back; not installing it automatically", version);
        if (version[0]) {
            record_rolled_back(nvs_handle, version);
        }
        end_trial(nvs_handle);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
        return;
    case OTA_TRIAL_DROP:
        ESP_LOGI(TAG, "Dropping the trial of %s: running %s", version, current);
        end_trial(nvs_handle);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
        return;
    case OTA_TRIAL_CONTINUE:
        ESP_LOGI(TAG, "Firmware %s on trial: %u of %d crashes", current, crashes,
                 OTA_TRIAL_MAX_CRASHES);
        nvs_set_u8(nvs_handle, OTA_NVS_TRIAL_CRASHES_KEY, crashes);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
        s_trial_active = true;
        return;
    case OTA_TRIAL_ROLL_BACK:
        break;
    }

    const esp_partition_t *previous =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, from);
    // Checks the image there before switching to it
    esp_err_t err = previous ? esp_ota_set_boot_partition(previous) : ESP_ERR_NOT_FOUND;
    end_trial(nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Firmware %s keeps crashing, but %s can't be booted (%s); keeping it",
                 current, from, esp_err_to_name(err));
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
        return;
    }
    record_rolled_back(nvs_handle, version);
    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
    ESP_LOGE(TAG, "Firmware %s crashed %d times; rolling back to %s", current,
             OTA_TRIAL_MAX_CRASHES, from);
    esp_restart();
}

void ota_mark_healthy(void)
{
    if (ota_status_mutex == NULL) {
        return;
    }
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    const bool active = s_trial_active;
    s_trial_active = false;
    nvs_handle_t nvs_handle;
    if (active && nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        end_trial(nvs_handle);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
        ESP_LOGI(TAG, "Firmware %s is healthy", ota_status.current_version);
    }
    xSemaphoreGive(ota_status_mutex);
}

static void trial_timer_cb(void *arg)
{
    ota_mark_healthy();
}

// An install about to switch the boot partition claims it, unless a wake
// about to sleep gave up on it (ota_wait_for_install)
static bool claim_finish(void)
{
    bool cancelled = true;
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        cancelled = s_install_cancelled;
        s_install_finishing = !cancelled;
        xSemaphoreGive(ota_status_mutex);
    }
    return !cancelled;
}

static void end_finish(void)
{
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        s_install_finishing = false;
        xSemaphoreGive(ota_status_mutex);
    }
}

static void ota_update_task(void *pvParameter)
{
    ESP_LOGI(TAG, "Starting OTA update...");

    // Reset sleep timer to prevent auto-sleep during OTA
    power_manager_reset_sleep_timer();

    set_ota_state(OTA_STATE_DOWNLOADING, NULL);
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        ota_status.progress_percent = 0;
        xSemaphoreGive(ota_status_mutex);
    }

    esp_http_client_config_t config = {
        .url = firmware_url,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .timeout_ms = 30000,
        .keep_alive_enable = true,
        .buffer_size = 8192,
        .buffer_size_tx = 4096,
    };

    esp_https_ota_config_t ota_config = {
        .http_config = &config,
    };

    esp_https_ota_handle_t https_ota_handle = NULL;
    esp_err_t err = esp_https_ota_begin(&ota_config, &https_ota_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA begin failed: %s", esp_err_to_name(err));
        set_ota_state(OTA_STATE_ERROR, "Failed to start OTA update");
        vTaskDelete(NULL);
        return;
    }

    int image_size = esp_https_ota_get_image_size(https_ota_handle);
    ESP_LOGI(TAG, "OTA image size: %d bytes", image_size);

    set_ota_state(OTA_STATE_INSTALLING, NULL);

    while (1) {
        err = esp_https_ota_perform(https_ota_handle);
        if (err != ESP_ERR_HTTPS_OTA_IN_PROGRESS) {
            break;
        }

        int downloaded = esp_https_ota_get_image_len_read(https_ota_handle);
        if (image_size > 0) {
            int progress = (downloaded * 100) / image_size;
            if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
                ota_status.progress_percent = progress;
                xSemaphoreGive(ota_status_mutex);
            }
            ESP_LOGI(TAG, "OTA progress: %d%%", progress);
        }

        // Reset sleep timer periodically during OTA to prevent auto-sleep
        power_manager_reset_sleep_timer();

        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA perform failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(https_ota_handle);
        set_ota_state(OTA_STATE_ERROR, "OTA update failed");
        vTaskDelete(NULL);
        return;
    }

    if (!claim_finish()) {
        ESP_LOGW(TAG, "OTA update cancelled before it could finish");
        esp_https_ota_abort(https_ota_handle);
        set_ota_state(OTA_STATE_ERROR, "Firmware update took too long");
        vTaskDelete(NULL);
        return;
    }

    err = esp_https_ota_finish(https_ota_handle);
    if (err == ESP_OK) {
        s_installed = true;
        start_trial();
    }
    end_finish();
    if (err != ESP_OK) {
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            ESP_LOGE(TAG, "Image validation failed");
            set_ota_state(OTA_STATE_ERROR, "Firmware validation failed");
        } else {
            ESP_LOGE(TAG, "OTA finish failed: %s", esp_err_to_name(err));
            set_ota_state(OTA_STATE_ERROR, "Failed to finalize OTA update");
        }
        vTaskDelete(NULL);
        return;
    }

    set_ota_state(OTA_STATE_SUCCESS, NULL);
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        ota_status.progress_percent = 100;
        xSemaphoreGive(ota_status_mutex);
    }

    if (s_wake_mode) {
        // The wake restarts once it sees the install finish
        // (ota_restart_if_installed), keeping its offline notification
        ESP_LOGI(TAG, "OTA update successful! Restarting when the wake ends");
        vTaskDelete(NULL);
        return;
    }

    ESP_LOGI(TAG, "OTA update successful! Rebooting in 3 seconds...");

    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();

    vTaskDelete(NULL);
}

esp_err_t ota_manager_init(void)
{
    ESP_LOGI(TAG, "Initializing OTA manager");

    // Zero out the entire ota_status struct to prevent garbage data
    memset(&ota_status, 0, sizeof(ota_status_t));
    ota_status.state = OTA_STATE_IDLE;

    // Create mutex for ota_status protection
    ota_status_mutex = xSemaphoreCreateMutex();
    if (ota_status_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create OTA status mutex");
        return ESP_ERR_NO_MEM;
    }

    // Also keeps the board marker in the image
    ESP_LOGI(TAG, "Board %s", s_board_marker + strlen(OTA_BOARD_MARKER));

    // Get current firmware version
    const esp_app_desc_t *app_desc = esp_app_get_description();
    snprintf(ota_status.current_version, sizeof(ota_status.current_version), "%s",
             app_desc->version);

    ESP_LOGI(TAG, "Current firmware version: %s", ota_status.current_version);

    // Load last known OTA status from NVS (latest_version, state)
    ota_load_status_from_nvs();

    // ota_trial_on_boot() ran at the start of app_main
    snprintf(ota_status.rolled_back_version, sizeof(ota_status.rolled_back_version), "%s",
             s_rolled_back_version);
    if (s_trial_active) {
        const esp_timer_create_args_t args = {.callback = trial_timer_cb, .name = "ota_trial"};
        if (esp_timer_create(&args, &s_trial_timer) == ESP_OK) {
            esp_timer_start_once(s_trial_timer, (uint64_t) OTA_TRIAL_HEALTHY_SEC * 1000000);
        }
    }

    // A bootloader with CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE boots an update as
    // pending verify and rolls it back if it resets before getting here; past
    // this point the trial above takes over
    const esp_partition_t *running = esp_ota_get_running_partition();
    esp_ota_img_states_t ota_state;
    if (esp_ota_get_state_partition(running, &ota_state) == ESP_OK) {
        if (ota_state == ESP_OTA_IMG_PENDING_VERIFY) {
            ESP_LOGI(TAG, "First boot after OTA update, marking as valid");
            esp_ota_mark_app_valid_cancel_rollback();
        }
    }

    // Register OTA check as a periodic task (24 hours); a hotspot frame has
    // no network to check on
    if (!wifi_mode_has_network(config_manager_get_wifi_op_mode())) {
        return ESP_OK;
    }
    esp_err_t err = periodic_tasks_register(OTA_CHECK_TASK_NAME, ota_check_periodic_callback,
                                            OTA_CHECK_INTERVAL_SECONDS);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to register OTA periodic task: %s", esp_err_to_name(err));
        return err;
    }

    return ESP_OK;
}

static esp_err_t start_check(uint32_t flags)
{
    // Reserved before the task runs so a caller polling the state sees the check
    if (!reserve(OTA_STATE_CHECKING)) {
        return ESP_ERR_INVALID_STATE;
    }

    update_available = false;
    if (xTaskCreate(&ota_check_task, "ota_check_task", 12288, (void *) (uintptr_t) flags, 5,
                    NULL) != pdPASS) {
        set_ota_state(OTA_STATE_ERROR, "Failed to check for updates");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

esp_err_t ota_check_for_update_automatic(void)
{
    return start_check(OTA_CHECK_AUTOMATIC);
}

static bool check_running(void *ctx)
{
    return ota_status.state == OTA_STATE_CHECKING;
}

static bool check_failed(void *ctx)
{
    return ota_status.state == OTA_STATE_ERROR;
}

static bool check_start(void *ctx)
{
    esp_err_t *err = ctx;
    *err = start_check(0);
    return *err == ESP_OK;
}

static void check_wait_1s(void *ctx)
{
    vTaskDelay(pdMS_TO_TICKS(1000));
}

esp_err_t ota_check_for_update(bool *update_available_out, int timeout)
{
    esp_err_t start_err = ESP_OK;
    const ota_check_ops_t ops = {
        .checking = check_running,
        .failed = check_failed,
        .start = check_start,
        .wait_1s = check_wait_1s,
        .ctx = &start_err,
    };

    switch (ota_check_and_wait(&ops, timeout)) {
    case OTA_CHECK_TIMED_OUT:
        return ESP_ERR_TIMEOUT;
    case OTA_CHECK_NOT_STARTED:
        return start_err;
    case OTA_CHECK_DONE:
        break;
    }

    if (update_available_out) {
        *update_available_out = update_available;
    }
    return ESP_OK;
}

esp_err_t ota_start_update(void)
{
    // Also refused while a check is still writing update_available and
    // firmware_url (the URL this is about to download from). Reserved before the
    // task runs so a wake about to sleep (ota_wait_for_install) sees the install
    // from the moment it is started.
    if (!reserve(OTA_STATE_DOWNLOADING)) {
        ESP_LOGW(TAG, "No update available, or a check or update is already running");
        return ESP_ERR_INVALID_STATE;
    }

    if (xTaskCreate(&ota_update_task, "ota_update_task", 12288, NULL, 5, NULL) != pdPASS) {
        set_ota_state(OTA_STATE_ERROR, "Failed to start OTA update");
        return ESP_ERR_NO_MEM;
    }

    return ESP_OK;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(3000));
    esp_restart();
}

// Read exactly len bytes of the upload, allowing a few idle timeouts
static bool recv_full(int (*recv)(void *, char *, size_t), void *ctx, uint8_t *buf, size_t len)
{
    int idle_timeouts = 0;
    size_t got = 0;
    while (got < len) {
        int ret = recv(ctx, (char *) buf + got, len - got);
        if (ret == HTTP_UPLOAD_RECV_TIMEOUT && ++idle_timeouts < UPLOAD_MAX_IDLE_TIMEOUTS) {
            continue;
        }
        if (ret <= 0) {
            return false;
        }
        idle_timeouts = 0;
        got += ret;
    }
    return true;
}

static esp_err_t upload_failed(esp_ota_handle_t handle, esp_err_t err, const char *message,
                               const char **error)
{
    if (handle) {
        esp_ota_abort(handle);
    }
    ESP_LOGE(TAG, "Firmware upload: %s", message);
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        ota_status.progress_percent = 0;
        xSemaphoreGive(ota_status_mutex);
    }
    set_ota_state(OTA_STATE_ERROR, message);
    *error = message;
    return err;
}

esp_err_t ota_install_upload(int (*recv)(void *, char *, size_t), void *ctx, size_t len,
                             const char **error)
{
    if (!reserve(OTA_STATE_INSTALLING)) {
        *error = "A firmware check or update is already running";
        return ESP_ERR_INVALID_STATE;
    }
    power_manager_reset_sleep_timer();
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        ota_status.progress_percent = 0;
        xSemaphoreGive(ota_status_mutex);
    }

    const esp_partition_t *partition = esp_ota_get_next_update_partition(NULL);
    if (partition == NULL) {
        return upload_failed(0, ESP_FAIL, "No partition to install into", error);
    }
    if (len < OTA_UPLOAD_HEADER_LEN || len > partition->size) {
        return upload_failed(0, ESP_ERR_INVALID_SIZE, "The file is not a firmware for this frame",
                             error);
    }

    const size_t chunk_size = 4096;
    uint8_t *buf = malloc(chunk_size);
    if (buf == NULL) {
        return upload_failed(0, ESP_ERR_NO_MEM, "Out of memory", error);
    }
    esp_ota_handle_t handle = 0;
    esp_err_t err = ESP_OK;
    const char *message = NULL;
    bool finishing = false;
    ota_board_scan_t *scan = malloc(sizeof(*scan));
    char version[32] = "";
    if (scan == NULL) {
        err = ESP_ERR_NO_MEM;
        message = "Out of memory";
        goto out;
    }
    ota_board_scan_init(scan);

    for (size_t done = 0; done < len;) {
        size_t n = len - done < chunk_size ? len - done : chunk_size;
        if (!recv_full(recv, ctx, buf, n)) {
            err = ESP_FAIL;
            message = "The upload was interrupted";
            goto out;
        }
        if (done == 0) {
            // The first chunk holds the whole header (n >= OTA_UPLOAD_HEADER_LEN)
            switch (ota_upload_check_header(buf, n, esp_app_get_description()->project_name,
                                            version, sizeof(version))) {
            case OTA_UPLOAD_IMAGE_OK:
                break;
            case OTA_UPLOAD_IMAGE_NOT_APP:
                err = ESP_ERR_INVALID_ARG;
                message =
                    "Not an app image: use the esp32-photoframe-<board>.bin file, "
                    "not the merged one";
                goto out;
            case OTA_UPLOAD_IMAGE_OTHER_PROJECT:
                err = ESP_ERR_INVALID_ARG;
                message = "The file is not a PhotoFrame firmware";
                goto out;
            }
            ESP_LOGI(TAG, "Installing uploaded firmware %s (%u bytes)", version, (unsigned) len);
            err = esp_ota_begin(partition, OTA_WITH_SEQUENTIAL_WRITES, &handle);
            if (err != ESP_OK) {
                message = "Failed to start the install";
                goto out;
            }
        }
        ota_board_scan_feed(scan, buf, n);
        err = esp_ota_write(handle, buf, n);
        if (err != ESP_OK) {
            message = "Failed to write the firmware";
            goto out;
        }
        done += n;
        power_manager_reset_sleep_timer();
        if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
            ota_status.progress_percent = (int) (done * 100 / len);
            xSemaphoreGive(ota_status_mutex);
        }
    }

    if (!ota_upload_board_ok(scan->board, BOARD_HAL_NAME)) {
        ESP_LOGE(TAG, "Uploaded firmware is for %s", scan->board);
        err = ESP_ERR_INVALID_ARG;
        message = "The firmware is for another board";
        goto out;
    }
    finishing = claim_finish();
    if (!finishing) {
        err = ESP_ERR_TIMEOUT;
        message = "Firmware update took too long";
        goto out;
    }
    // Checks the image (chip, segments, checksum) before it can be booted
    err = esp_ota_end(handle);
    handle = 0;
    if (err != ESP_OK) {
        message = err == ESP_ERR_OTA_VALIDATE_FAILED ? "Firmware validation failed"
                                                     : "Failed to finish the install";
        goto out;
    }
    err = esp_ota_set_boot_partition(partition);
    if (err != ESP_OK) {
        message = "Failed to switch to the new firmware";
        goto out;
    }

    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        snprintf(ota_status.latest_version, sizeof(ota_status.latest_version), "%s", version);
        ota_status.progress_percent = 100;
        xSemaphoreGive(ota_status_mutex);
    }
    s_installed = true;
    start_trial();
    set_ota_state(OTA_STATE_SUCCESS, NULL);
    if (s_wake_mode) {
        // The wake restarts once it sees the install finish (ota_restart_if_installed)
        ESP_LOGI(TAG, "Uploaded firmware %s installed; restarting when the wake ends", version);
    } else {
        ESP_LOGI(TAG, "Uploaded firmware %s installed; restarting in 3 seconds", version);
        if (xTaskCreate(restart_task, "ota_restart", 2048, NULL, 5, NULL) != pdPASS) {
            esp_restart();  // without the answer, but into the new firmware
        }
    }

out:
    if (finishing) {
        end_finish();
    }
    free(scan);
    free(buf);
    if (message) {
        return upload_failed(handle, err == ESP_OK ? ESP_FAIL : err, message, error);
    }
    return ESP_OK;
}

void ota_get_status(ota_status_t *status)
{
    if (status && ota_status_mutex) {
        if (xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
            memcpy(status, &ota_status, sizeof(ota_status_t));
            xSemaphoreGive(ota_status_mutex);
        }
    }
}

const char *ota_get_current_version(void)
{
    return ota_status.current_version;
}

bool ota_should_check_daily(void)
{
    return periodic_tasks_should_run(OTA_CHECK_TASK_NAME);
}

void ota_update_last_check_time(void)
{
    periodic_tasks_update_last_run(OTA_CHECK_TASK_NAME);
}

static esp_err_t ota_check_periodic_callback(void)
{
    // ota_check_for_update()/ota_start_update() both refuse to start a second check/update
    // while one is already in progress, but this periodic path used to skip that guard
    // entirely and could spawn a second concurrent ota_check_task, corrupting the shared
    // ota_status/firmware_url state mid-check or mid-update. Skip this cycle instead; the
    // next periodic tick retries.
    if (ota_status.state == OTA_STATE_CHECKING || ota_status.state == OTA_STATE_DOWNLOADING ||
        ota_status.state == OTA_STATE_INSTALLING) {
        ESP_LOGI(TAG, "OTA check/update already in progress, skipping periodic check");
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Periodic OTA check triggered");

    // Check for updates without notifying HA (HA will poll for status)
    start_check(OTA_CHECK_AUTOMATIC);

    return ESP_OK;
}

void ota_defer_to_wake(void)
{
    s_wake_mode = true;
}

esp_err_t ota_install_latest(void)
{
    // A check already running (the boot or daily one) answers first: a second
    // one can't start alongside it
    for (int i = 0; i < OTA_REQUESTED_CHECK_WAIT_SEC && ota_status.state == OTA_STATE_CHECKING;
         i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (!update_available) {
        bool available = false;
        esp_err_t err = ota_check_for_update(&available, OTA_REQUESTED_CHECK_WAIT_SEC);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "Could not check for a firmware update to install: %s",
                     esp_err_to_name(err));
            return err;
        }
        if (!available) {
            ESP_LOGI(TAG, "No firmware update to install");
            return ESP_ERR_NOT_FOUND;
        }
    }
    ESP_LOGI(TAG, "Installing %s as requested", ota_status.latest_version);
    return ota_start_update();
}

void ota_request_install(void)
{
    s_install_requested = true;
}

bool ota_wake_start_pending_update(void)
{
    for (int i = 0; i < OTA_WAKE_CHECK_WAIT_SEC && ota_status.state == OTA_STATE_CHECKING; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (s_install_requested) {
        // Asked for, so like an install from the web UI: no auto_update or
        // battery condition, and a version this frame rolled back from is fine
        s_install_requested = false;
        s_wake_update_pending = false;
        return ota_install_latest() == ESP_OK;
    }
    if (!s_wake_update_pending) {
        return false;
    }
    s_wake_update_pending = false;
    // The rotation's config payload or HA may have turned it off since the check
    if (!config_manager_get_auto_update() || !battery_allows_auto_update()) {
        return false;
    }
    ESP_LOGI(TAG, "Installing %s automatically", ota_status.latest_version);
    return ota_start_update() == ESP_OK;
}

void ota_restart_if_installed(void)
{
    if (!s_installed) {
        return;
    }
    // A plain restart, not deep sleep: the bootloader keeps RTC memory across a
    // deep-sleep reset, so the new firmware would start on the old image's RTC
    // variables. The restarted boot goes straight back to sleep
    // (ota_take_sleep_after_update) instead of an interactive boot that stays up
    // on battery.
    nvs_handle_t nvs_handle;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_set_u8(nvs_handle, OTA_NVS_SLEEP_AFTER_KEY, 1);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
    if (wifi_manager_is_connected()) {
        ha_notify_offline();
    }
    ESP_LOGI(TAG, "Restarting into the new firmware");
    esp_restart();
}

bool ota_take_sleep_after_update(void)
{
    nvs_handle_t nvs_handle;
    if (nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return false;
    }
    uint8_t flag = 0;
    bool set = nvs_get_u8(nvs_handle, OTA_NVS_SLEEP_AFTER_KEY, &flag) == ESP_OK && flag;
    if (set) {
        nvs_erase_key(nvs_handle, OTA_NVS_SLEEP_AFTER_KEY);
        nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
    return set;
}

void ota_wait_for_install(int max_sec)
{
    int waited = 0;
    while (waited < max_sec && (ota_status.state == OTA_STATE_DOWNLOADING ||
                                ota_status.state == OTA_STATE_INSTALLING)) {
        if (waited == 0) {
            ESP_LOGI(TAG, "Waiting up to %d s for the firmware update to finish", max_sec);
        }
        vTaskDelay(pdMS_TO_TICKS(1000));
        waited++;
    }
    if (ota_status.state != OTA_STATE_DOWNLOADING && ota_status.state != OTA_STATE_INSTALLING) {
        return;
    }

    // Cancel it unless it is already finishing; a cancelled install never marks
    // its image bootable, so the partly written partition is never booted
    bool finishing = false;
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        finishing = s_install_finishing;
        s_install_cancelled = !finishing;
        xSemaphoreGive(ota_status_mutex);
    }
    if (!finishing) {
        ESP_LOGW(TAG, "Firmware update still running after %d s; sleeping on the current firmware",
                 max_sec);
        return;
    }
    // Finishing only validates the image and switches the boot partition
    ESP_LOGI(TAG, "Firmware update is finishing; waiting for it");
    while (ota_status.state == OTA_STATE_DOWNLOADING || ota_status.state == OTA_STATE_INSTALLING) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}

static void ota_save_status_to_nvs(void)
{
    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(OTA_NVS_NAMESPACE, NVS_READWRITE, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open NVS for saving OTA status: %s", esp_err_to_name(err));
        return;
    }

    // Save latest_version and state
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        err = nvs_set_str(nvs_handle, OTA_NVS_LATEST_VERSION_KEY, ota_status.latest_version);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save latest_version to NVS: %s", esp_err_to_name(err));
        }

        // The check's result, not the live state: an install a wake started as
        // soon as the check finished may already be running, and a busy state
        // restored at boot would refuse every later check and install
        const ota_state_t result = update_available ? OTA_STATE_UPDATE_AVAILABLE : OTA_STATE_IDLE;
        err = nvs_set_u8(nvs_handle, OTA_NVS_STATE_KEY, (uint8_t) result);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to save state to NVS: %s", esp_err_to_name(err));
        }

        xSemaphoreGive(ota_status_mutex);
    }

    nvs_commit(nvs_handle);
    nvs_close(nvs_handle);
}

static void ota_load_status_from_nvs(void)
{
    // Initialize to safe defaults first
    ota_status.latest_version[0] = '\0';
    ota_status.state = OTA_STATE_IDLE;

    nvs_handle_t nvs_handle;
    esp_err_t err = nvs_open(OTA_NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        ESP_LOGI(TAG, "No saved OTA status in NVS (first boot or cleared), using defaults");
        return;
    }

    // Load latest_version
    size_t required_size = sizeof(ota_status.latest_version);
    err = nvs_get_str(nvs_handle, OTA_NVS_LATEST_VERSION_KEY, ota_status.latest_version,
                      &required_size);
    if (err != ESP_OK) {
        ota_status.latest_version[0] = '\0';
    }

    // Load state
    uint8_t saved_state = 0;
    err = nvs_get_u8(nvs_handle, OTA_NVS_STATE_KEY, &saved_state);
    if (err == ESP_OK) {
        ota_status.state = (ota_state_t) saved_state;
    } else {
        ota_status.state = OTA_STATE_IDLE;
    }
    // Only a check's result survives a reboot (an older firmware could save a
    // busy state), and the update it announced may be the firmware now running
    if (ota_status.state != OTA_STATE_UPDATE_AVAILABLE ||
        version_compare(ota_status.current_version, ota_status.latest_version) >= 0) {
        ota_status.state = OTA_STATE_IDLE;
    }

    nvs_close(nvs_handle);
}
