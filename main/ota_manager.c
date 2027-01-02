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
#include "ota_attempt.h"
#include "ota_policy.h"
#include "ota_store.h"
#include "ota_trial.h"
#include "ota_wake.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "version.h"
#include "wifi_manager.h"

static const char *TAG = "ota_manager";
// Set by a scheduled wake that installed an update and restarts into it
#define OTA_NVS_SLEEP_AFTER_KEY "sleep_after"
#define OTA_CHECK_INTERVAL_SECONDS (24 * 60 * 60)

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
#define OTA_CHECK_DAILY (1u << 1)      // the daily one, a try from its start (ota_attempt.h)

// A scheduled wake from deep sleep (ota_defer_to_wake): the wake decides when
// to install and sleeps after it instead of restarting.
static bool s_wake_mode = false;
// The running check's OTA_CHECK_ flags, under ota_status_mutex: the boot's own
// check can join one the owner started
static uint32_t s_check_flags = 0;
// Tied to the current offer, consumed under ota_status_mutex by reserve().
static bool s_auto_pending = false;
static uint32_t s_channel_generation = 1;
// Under ota_status_mutex: a wake that gives up cancels the install unless it is
// finishing, and a finishing install always completes, so the boot partition
// never changes behind a wake's back
static bool s_install_cancelled = false;
static bool s_install_finishing = false;
// Under ota_status_mutex: the wake stopped waiting for installs and sleeps
// next, so none may start (ota_wait_for_install)
static bool s_installs_closed = false;
// The boot partition now points at a newly installed image; stays set until
// the restart, whatever a later check does to the status
static volatile bool s_installed = false;
static esp_timer_handle_t s_trial_timer = NULL;

static esp_err_t start_update(bool automatic, const ota_target_t *target);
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

// The v2.19.0 release metadata (16 assets) is 50 KB; the PSRAM buffer cap only
// stops a runaway read.
#define GITHUB_RESPONSE_MAX_LEN (256 * 1024)

// ESP_ERR_INVALID_RESPONSE for an answer without this board's release; asking
// again won't change it
static esp_err_t fetch_release_info(bool dev, char *latest_version, size_t version_len,
                                    char *download_url, size_t url_len)
{
    esp_err_t err = ESP_FAIL;
    char *response_buffer = NULL;
    int response_len = 0;

    esp_http_client_config_t config = {
        .url = dev ? OTA_PAGES_URL BOARD_HAL_NAME "/manifest-dev.json" : GITHUB_API_URL,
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

    // GitHub's API requires a User-Agent
    esp_http_client_set_header(client, "User-Agent", "ESP32-PhotoFrame");

    err = esp_http_client_open(client, 0);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to open HTTP connection: %s", esp_err_to_name(err));
        goto cleanup;
    }

    // Negative on a transport error, 0 for a chunked body
    int64_t content_length = esp_http_client_fetch_headers(client);
    int status_code = esp_http_client_get_status_code(client);

    if (status_code != 200) {
        ESP_LOGE(TAG, "HTTP GET failed, status = %d", status_code);
        // No status: the connection broke first
        err = status_code > 0 ? ESP_ERR_INVALID_RESPONSE : ESP_FAIL;
        goto cleanup;
    }

    if (content_length < 0) {
        ESP_LOGE(TAG, "Failed to read response headers");
        err = ESP_FAIL;
        goto cleanup;
    }

    if (content_length > GITHUB_RESPONSE_MAX_LEN) {
        ESP_LOGE(TAG, "Content length overflow: %lld", (long long) content_length);
        err = ESP_FAIL;
        goto cleanup;
    }

    if (content_length > 0) {
        // PSRAM when the board has it; internal RAM otherwise
        response_buffer = heap_caps_malloc_prefer((size_t) content_length + 1, 2, MALLOC_CAP_SPIRAM,
                                                  MALLOC_CAP_DEFAULT);
        if (response_buffer == NULL) {
            ESP_LOGE(TAG, "Failed to allocate memory for response");
            err = ESP_ERR_NO_MEM;
            goto cleanup;
        }

        response_len = esp_http_client_read_response(client, response_buffer, (int) content_length);
        if (response_len != content_length) {
            ESP_LOGE(TAG, "Failed to read response");
            err = ESP_FAIL;
            goto cleanup;
        }
    } else {
        // GitHub's edge often answers chunked (#156); read into a growing
        // buffer until esp_http_client_read() returns 0. The client de-chunks.
        size_t capacity = 4096;
        size_t total = 0;
        response_buffer =
            heap_caps_malloc_prefer(capacity, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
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
                char *grown = heap_caps_realloc_prefer(response_buffer, new_capacity, 2,
                                                       MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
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

    if (!(dev ? ota_dev_parse : ota_release_parse)(response_buffer, BOARD_HAL_NAME, latest_version,
                                                   version_len, download_url, url_len)) {
        err = ESP_ERR_INVALID_RESPONSE;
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

// Atomically move to a busy state if nothing is running, so two callers can't
// both start an install.
static bool reserve(ota_state_t busy_state, bool automatic, const ota_target_t *target)
{
    bool reserved = false;
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        // Nothing more once installed (the restart into it is due); a download
        // needs a release a check found, an upload doesn't
        if (!ota_busy() && !s_installed &&
            ota_wake_admits(busy_state == OTA_STATE_CHECKING, s_installs_closed) &&
            (!automatic || s_auto_pending) &&
            ota_target_matches(target, ota_status.dev_channel, ota_status.latest_version,
                               s_channel_generation) &&
            (busy_state != OTA_STATE_DOWNLOADING || update_available)) {
            s_auto_pending = false;
            if (busy_state == OTA_STATE_CHECKING) {
                update_available = false;
                s_check_flags = 0;
            }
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

// File uploads can fail independently of the selected channel.
static void refresh_rollback(void)
{
    const char *release = ota_trial_rolled_back(false);
    const char *dev = ota_trial_rolled_back(true);
    snprintf(ota_status.rolled_back_version, sizeof(ota_status.rolled_back_version), "%s",
             release[0] ? release : dev);
    snprintf(ota_status.other_rolled_back_version, sizeof(ota_status.other_rolled_back_version),
             "%s", release[0] ? dev : "");
}

#ifndef BOARD_HAL_OTA_MIN_BATTERY_MV
#define BOARD_HAL_OTA_MIN_BATTERY_MV OTA_AUTO_MIN_BATTERY_MV
#endif

// An unattended install skips a frame running on a low battery; the next
// daily check tries again
static bool battery_allows_auto_update(void)
{
    if (!board_hal_is_battery_connected() || board_hal_is_usb_connected()) {
        return true;
    }
    const int mv = board_hal_get_battery_voltage();
    if (ota_battery_voltage_allows_auto_update(mv, BOARD_HAL_OTA_MIN_BATTERY_MV)) {
        return true;
    }
    char reason[64];
    snprintf(reason, sizeof(reason), "Battery too low to update (%d mV)", mv);
    ota_attempt_put_off(reason);
    return false;
}

static void ota_check_task(void *pvParameter)
{
    ESP_LOGI(TAG, "Checking for firmware updates...");

    set_ota_state(OTA_STATE_CHECKING, NULL);

    char latest_version[32] = {0};
    char download_url[256] = {0};

    const bool dev = ota_status.dev_channel;
    const int64_t start = esp_timer_get_time();
    esp_err_t err;
    for (int tries = 1;; tries++) {
        err = fetch_release_info(dev, latest_version, sizeof(latest_version), download_url,
                                 sizeof(download_url));
        const int wait = ota_check_retry_sec(tries, (esp_timer_get_time() - start) / 1000000);
        if (err == ESP_OK || err == ESP_ERR_INVALID_RESPONSE || wait == 0) {
            break;
        }
        ESP_LOGW(TAG, "No whole answer, asking again in %d s", wait);
        vTaskDelay(pdMS_TO_TICKS(wait * 1000));
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to fetch release info");
        const char *message =
            dev ? "Failed to check for Dev firmware" : "Failed to check for updates";
        ota_attempt_failed(message);
        set_ota_state(OTA_STATE_ERROR, message);
        vTaskDelete(NULL);
        return;
    }

    // One locked region with the state below, so that no check joins too late
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    const uint32_t flags = s_check_flags;
    const bool automatic = (flags & OTA_CHECK_AUTOMATIC) != 0;
    const bool auto_install =
        ota_trial_should_auto_install(automatic, ota_status.current_version, dev,
                                      config_manager_get_auto_update(), latest_version);
    // Before the wake can see the result and start, or end, the install
    if (!auto_install && automatic) {
        ota_attempt_conclude();
    } else if (auto_install && !(flags & OTA_CHECK_DAILY)) {
        ota_attempt_begin();
    }

    snprintf(ota_status.latest_version, sizeof(ota_status.latest_version), "%s", latest_version);
    snprintf(firmware_url, sizeof(firmware_url), "%s", download_url);
    update_available = ota_update_available(dev, ota_status.current_version, latest_version);
    s_auto_pending = auto_install;
    ota_status.state = update_available ? OTA_STATE_UPDATE_AVAILABLE : OTA_STATE_IDLE;
    ESP_LOGI(TAG, "%s channel: %s (%s)", dev ? "Dev" : "Stable", latest_version,
             update_available ? "update available" : "up to date");
    if (ota_store_save_offer(&ota_status) != ESP_OK) {
        ESP_LOGW(TAG, "Could not save OTA check result");
    }
    xSemaphoreGive(ota_status_mutex);

    if (auto_install && !s_wake_mode && battery_allows_auto_update()) {
        start_update(true, NULL);
    }

    vTaskDelete(NULL);
}

// Put the firmware about to be installed on trial before switching to it: if it
// doesn't prove itself (ota_trial_boot), the frame boots this partition again
static esp_err_t start_trial(const char *version)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL) {
        return ESP_ERR_NOT_FOUND;
    }
    // The running firmware's own trial ends here, before its health timer can
    // erase the new records (ota_mark_healthy holds the mutex too)
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    if (s_trial_timer) {
        esp_timer_stop(s_trial_timer);
    }
    esp_err_t err = ota_trial_start(running->label, ota_status.current_version, version);
    xSemaphoreGive(ota_status_mutex);
    return err;
}

// Installing would overwrite the partition a trial goes back to
const char *const kOnTrialMessage =
    "The firmware installed last is still on trial; try again in a few minutes";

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

static bool set_boot_label(const char *label)
{
    const esp_partition_t *p =
        esp_partition_find_first(ESP_PARTITION_TYPE_APP, ESP_PARTITION_SUBTYPE_ANY, label);
    // Checks the image there before switching to it
    return p && esp_ota_set_boot_partition(p) == ESP_OK;
}

// A rollback bootloader reverts a pending-verify image that resets before this
static void confirm_running(void)
{
    esp_ota_img_states_t state;
    if (esp_ota_get_state_partition(esp_ota_get_running_partition(), &state) == ESP_OK &&
        state == ESP_OTA_IMG_PENDING_VERIFY) {
        esp_ota_mark_app_valid_cancel_rollback();
    }
}

static void restart(void)
{
    esp_restart();
}

// Software rollback for bootloaders flashed before rollback support (OTA never
// replaces them), and for firmware that crashes after ota_manager_init()
void ota_trial_on_boot(void)
{
    const esp_partition_t *running = esp_ota_get_running_partition();
    if (running == NULL) {
        return;
    }
    const ota_trial_boot_t boot = {
        .running_label = running->label,
        .current_version = esp_app_get_description()->version,
        .reset_was_crash = reset_was_crash(),
        .has_invalid_partition = has_invalid_partition,
        .set_boot = set_boot_label,
        .confirm_running = confirm_running,
        .restart = restart,
    };
    ota_trial_boot(&boot);
}

void ota_mark_healthy(void)
{
    if (ota_status_mutex == NULL) {
        return;
    }
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    if (ota_trial_mark_healthy(ota_status.current_version)) {
        ESP_LOGI(TAG, "Firmware %s is healthy", ota_status.current_version);
    }
    refresh_rollback();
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

// Recorded before the state changes: a wake may sleep as soon as it does
static void install_failed(const char *message)
{
    ota_attempt_failed(message);
    set_ota_state(OTA_STATE_ERROR, message);
}

static void ota_update_task(void *pvParameter)
{
    ESP_LOGI(TAG, "Starting OTA update...");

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
        install_failed("Failed to start OTA update");
        vTaskDelete(NULL);
        return;
    }

    if (ota_status.dev_channel) {
        // Pages replaces the same URL on every deploy. Never put a different
        // build on trial under the version the owner checked.
        esp_app_desc_t image;
        if (esp_https_ota_get_img_desc(https_ota_handle, &image) != ESP_OK ||
            !ota_image_matches(image.project_name, image.version,
                               esp_app_get_description()->project_name,
                               ota_status.latest_version)) {
            esp_https_ota_abort(https_ota_handle);
            install_failed("Dev build changed or invalid. Check again.");
            vTaskDelete(NULL);
            return;
        }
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

        power_manager_reset_sleep_timer();

        vTaskDelay(pdMS_TO_TICKS(100));
    }

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "OTA perform failed: %s", esp_err_to_name(err));
        esp_https_ota_abort(https_ota_handle);
        install_failed("OTA update failed");
        vTaskDelete(NULL);
        return;
    }

    if (!claim_finish()) {
        ESP_LOGW(TAG, "OTA update cancelled before it could finish");
        esp_https_ota_abort(https_ota_handle);
        install_failed("Firmware update took too long");
        vTaskDelete(NULL);
        return;
    }

    char version[sizeof(ota_status.latest_version)];
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    snprintf(version, sizeof(version), "%s", ota_status.latest_version);
    xSemaphoreGive(ota_status_mutex);
    err = start_trial(version);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not put %s on trial: %s", version, esp_err_to_name(err));
        esp_https_ota_abort(https_ota_handle);
        end_finish();
        install_failed("Failed to finalize OTA update");
        vTaskDelete(NULL);
        return;
    }
    // Checks the image and switches the boot partition to it
    err = esp_https_ota_finish(https_ota_handle);
    if (err == ESP_OK) {
        s_installed = true;
        ota_attempt_conclude();
    } else {
        ota_trial_cancel();
    }
    end_finish();
    if (err != ESP_OK) {
        if (err == ESP_ERR_OTA_VALIDATE_FAILED) {
            ESP_LOGE(TAG, "Image validation failed");
            install_failed("Firmware validation failed");
        } else {
            ESP_LOGE(TAG, "OTA finish failed: %s", esp_err_to_name(err));
            install_failed("Failed to finalize OTA update");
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

    memset(&ota_status, 0, sizeof(ota_status_t));
    ota_status.state = OTA_STATE_IDLE;

    ota_status_mutex = xSemaphoreCreateMutex();
    if (ota_status_mutex == NULL) {
        ESP_LOGE(TAG, "Failed to create OTA status mutex");
        return ESP_ERR_NO_MEM;
    }

    // Also keeps the board marker in the image
    ESP_LOGI(TAG, "Board %s", s_board_marker + strlen(OTA_BOARD_MARKER));

    const esp_app_desc_t *app_desc = esp_app_get_description();
    snprintf(ota_status.current_version, sizeof(ota_status.current_version), "%s",
             app_desc->version);

    ESP_LOGI(TAG, "Current firmware version: %s", ota_status.current_version);

    ota_store_load(&ota_status);

    // ota_trial_on_boot() ran at the start of app_main
    refresh_rollback();
    if (ota_trial_awaits_health(ota_status.current_version)) {
        const esp_timer_create_args_t args = {.callback = trial_timer_cb, .name = "ota_trial"};
        if (esp_timer_create(&args, &s_trial_timer) == ESP_OK) {
            esp_timer_start_once(s_trial_timer, (uint64_t) OTA_TRIAL_HEALTHY_SEC * 1000000);
        }
    }

    // A rollback-capable bootloader reverts a pending-verify update that resets
    // before here; past this point the trial above takes over
    confirm_running();

    // Checked every 24 hours; a hotspot frame has no network to check on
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
    if (!reserve(OTA_STATE_CHECKING, false, NULL)) {
        return ESP_ERR_INVALID_STATE;
    }
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    s_check_flags |= flags;  // the boot's check may have joined already
    xSemaphoreGive(ota_status_mutex);
    if (flags & OTA_CHECK_DAILY) {
        ota_attempt_begin();
    }

    if (xTaskCreate(&ota_check_task, "ota_check_task", 12288, NULL, 5, NULL) != pdPASS) {
        if (flags & OTA_CHECK_DAILY) {
            ota_attempt_failed("Failed to check for updates");
        }
        set_ota_state(OTA_STATE_ERROR, "Failed to check for updates");
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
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

static bool automatic_check_start(void *ctx)
{
    esp_err_t *err = ctx;
    *err = start_check(OTA_CHECK_AUTOMATIC);
    return *err == ESP_OK;
}

static bool automatic_check_join(void *ctx)
{
    esp_err_t *err = ctx;
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    const bool joined = ota_status.state == OTA_STATE_CHECKING;
    if (joined) {
        s_check_flags |= OTA_CHECK_AUTOMATIC;
        *err = ESP_OK;
    }
    xSemaphoreGive(ota_status_mutex);
    return joined;
}

esp_err_t ota_check_for_update_automatic(void)
{
    esp_err_t err = ESP_OK;
    const ota_check_ops_t ops = {
        .start = automatic_check_start,
        .join = automatic_check_join,
        .ctx = &err,
    };
    if (!ota_check_automatic(&ops)) {
        ESP_LOGW(TAG, "No automatic check this boot: %s", esp_err_to_name(err));
    }
    return err;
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

esp_err_t ota_start_update(const char *channel, const char *version)
{
    const ota_target_t target = {.channel = channel, .version = version};
    return start_update(false, &target);
}

static esp_err_t start_update(bool automatic, const ota_target_t *target)
{
    // Refused while a check is still writing firmware_url; reserved before the
    // task runs so ota_wait_for_install() sees the install at once
    if (ota_trial_pending()) {
        ESP_LOGW(TAG, "Not installing while firmware %s is on trial", ota_status.current_version);
        if (automatic) {
            ota_attempt_failed("The current firmware was still on trial");
        }
        return ESP_ERR_NOT_FINISHED;
    }
    if (!reserve(OTA_STATE_DOWNLOADING, automatic, target)) {
        ESP_LOGW(TAG, "No update available, or a check or update is already running");
        if (automatic) {
            ota_attempt_failed("Another check or update was running");
        }
        return ESP_ERR_INVALID_STATE;
    }

    if (xTaskCreate(&ota_update_task, "ota_update_task", 12288, NULL, 5, NULL) != pdPASS) {
        install_failed("Failed to start OTA update");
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
    if (ota_trial_pending()) {
        *error = kOnTrialMessage;
        return ESP_ERR_NOT_FINISHED;
    }
    if (!reserve(OTA_STATE_INSTALLING, false, NULL)) {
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
    err = start_trial(version);
    if (err != ESP_OK) {
        message = "Failed to finish the install";
        goto out;
    }
    err = esp_ota_set_boot_partition(partition);
    if (err != ESP_OK) {
        ota_trial_cancel();
        message = "Failed to switch to the new firmware";
        goto out;
    }

    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        snprintf(ota_status.latest_version, sizeof(ota_status.latest_version), "%s", version);
        ota_status.progress_percent = 100;
        xSemaphoreGive(ota_status_mutex);
    }
    s_installed = true;
    ota_attempt_conclude();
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

esp_err_t ota_set_channel(bool dev)
{
    if (!ota_status_mutex || xSemaphoreTake(ota_status_mutex, portMAX_DELAY) != pdTRUE) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t err = ESP_OK;
    if (ota_busy() || s_installed) {
        err = ESP_ERR_INVALID_STATE;
    } else if (dev != ota_status.dev_channel) {
        err = ota_store_switch(dev);
        if (err == ESP_OK) {
            s_channel_generation++;
            ota_status.dev_channel = dev;
            ota_status.latest_version[0] = '\0';
            ota_status.error_message[0] = '\0';
            ota_status.progress_percent = 0;
            ota_status.state = OTA_STATE_IDLE;
            firmware_url[0] = '\0';
            update_available = false;
            s_auto_pending = false;
            ota_attempt_reset();
        }
    }
    xSemaphoreGive(ota_status_mutex);
    return err;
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

bool ota_installing(void)
{
    bool installing = false;
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        installing = s_installed || ota_status.state == OTA_STATE_DOWNLOADING ||
                     ota_status.state == OTA_STATE_INSTALLING;
        xSemaphoreGive(ota_status_mutex);
    }
    return installing;
}

const char *ota_get_current_version(void)
{
    return ota_status.current_version;
}

bool ota_should_check_daily(void)
{
    return periodic_tasks_should_run(OTA_CHECK_TASK_NAME);
}

static esp_err_t ota_check_periodic_callback(void)
{
    // A second concurrent check would corrupt ota_status/firmware_url; the next
    // tick retries
    if (ota_status.state == OTA_STATE_CHECKING || ota_status.state == OTA_STATE_DOWNLOADING ||
        ota_status.state == OTA_STATE_INSTALLING) {
        ESP_LOGI(TAG, "OTA check/update already in progress, skipping periodic check");
        return ESP_ERR_INVALID_STATE;
    }

    ESP_LOGI(TAG, "Periodic OTA check triggered");

    // HA polls for the status. A check that couldn't start is tried again on
    // the next tick, not a day later. One that did sets when it is next due.
    esp_err_t err = start_check(OTA_CHECK_AUTOMATIC | OTA_CHECK_DAILY);
    return err == ESP_OK ? ESP_ERR_NOT_FINISHED : err;
}

void ota_defer_to_wake(void)
{
    s_wake_mode = true;
}

ota_channel_t ota_current_channel(void)
{
    ota_channel_t channel = {0};
    if (ota_status_mutex && xSemaphoreTake(ota_status_mutex, portMAX_DELAY) == pdTRUE) {
        channel.name = ota_status.dev_channel ? "dev" : "stable";
        channel.generation = s_channel_generation;
        xSemaphoreGive(ota_status_mutex);
    }
    return channel;
}

esp_err_t ota_install_requested(const ota_request_t *request)
{
    if (!request->channel.generation ||
        request->channel.generation != ota_current_channel().generation) {
        return ESP_ERR_INVALID_STATE;
    }
    // A second check can't start alongside one already running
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
    // A check can replace the offer while HA's request waits for rotation.
    const ota_target_t target = ota_request_target(request);
    return start_update(false, &target);
}

bool ota_wake_start_pending_update(const ota_request_t *request)
{
    for (int i = 0; i < OTA_WAKE_CHECK_WAIT_SEC && ota_status.state == OTA_STATE_CHECKING; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
    if (request->channel.generation) {
        // Like a web UI install: no auto_update, battery or rolled-back check
        return ota_install_requested(request) == ESP_OK;
    }
    xSemaphoreTake(ota_status_mutex, portMAX_DELAY);
    bool pending = s_auto_pending;
    xSemaphoreGive(ota_status_mutex);
    if (!pending) {
        return false;
    }
    // The rotation's config payload or HA may have turned it off since the check
    if (!config_manager_get_auto_update()) {
        ota_attempt_conclude();
        return false;
    }
    if (!battery_allows_auto_update()) {
        return false;
    }
    return start_update(true, NULL) == ESP_OK;
}

void ota_restart_if_installed(void)
{
    if (!s_installed) {
        return;
    }
    // Not deep sleep: RTC memory survives it, so the new firmware would start on
    // the old image's RTC variables. The restarted boot goes back to sleep rather
    // than staying up on battery as an interactive boot would.
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_OTA_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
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
    if (nvs_open(NVS_OTA_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return false;
    }
    uint8_t flag = 0;
    bool set = nvs_get_u8(nvs_handle, OTA_NVS_SLEEP_AFTER_KEY, &flag) == ESP_OK && flag;
    if (set) {
        nvs_erase_key(nvs_handle, OTA_NVS_SLEEP_AFTER_KEY);
        nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
    bool sleep = ota_wake_sleeps_after(set, esp_reset_reason() == ESP_RST_SW);
    if (set && !sleep) {
        ESP_LOGW(TAG, "Power was lost before the restart into the update; staying up");
    }
    return sleep;
}

void ota_wait_for_install(int max_sec)
{
    ota_wake_step_t step = OTA_WAKE_WAIT;
    for (int waited = 0; step == OTA_WAKE_WAIT; waited++) {
        if (!ota_status_mutex || xSemaphoreTake(ota_status_mutex, portMAX_DELAY) != pdTRUE) {
            return;
        }
        bool running =
            ota_status.state == OTA_STATE_DOWNLOADING || ota_status.state == OTA_STATE_INSTALLING;
        step = ota_wake_wait_step(running, s_install_finishing, waited >= max_sec);
        // In the same region as the look, so no install starts after it
        if (step != OTA_WAKE_WAIT) {
            s_installs_closed = true;
        }
        // A cancelled install never marks its image bootable, so the partly
        // written partition is never booted
        if (step == OTA_WAKE_CANCEL) {
            s_install_cancelled = true;
        }
        xSemaphoreGive(ota_status_mutex);

        if (step == OTA_WAKE_WAIT) {
            if (waited == 0) {
                ESP_LOGI(TAG, "Waiting up to %d s for the firmware update to finish", max_sec);
            }
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }
    if (step == OTA_WAKE_DONE) {
        return;
    }
    if (step == OTA_WAKE_CANCEL) {
        ESP_LOGW(TAG, "Firmware update still running after %d s; sleeping on the current firmware",
                 max_sec);
        ota_attempt_failed("Firmware update took too long");
        return;
    }
    // Finishing only validates the image and switches the boot partition
    ESP_LOGI(TAG, "Firmware update is finishing; waiting for it");
    while (ota_status.state == OTA_STATE_DOWNLOADING || ota_status.state == OTA_STATE_INSTALLING) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
