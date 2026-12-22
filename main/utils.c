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
#include "chime.h"
#include "chime_policy.h"
#include "color_palette.h"
#include "config.h"
#include "config_manager.h"
#include "cron.h"
#include "debug_log.h"
#include "display_flow.h"
#include "display_manager.h"
#include "download_name.h"
#include "download_sink.h"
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
#include "heap_log.h"
#include "http_auth.h"
#include "http_upload.h"
#include "image_processor.h"
#include "mbedtls/x509.h"
#include "mdns_service.h"
#include "nvs.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "processing_settings.h"
#include "remote_config.h"
#include "storage.h"
#include "tls_error.h"
#include "url_util.h"
#include "wifi_manager.h"

static const char *TAG = "utils";

// Shown on the auto-rotate UI. Persisted to NVS: a fetch usually fails right
// before the device sleeps, and the in-memory copy would be lost.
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
    last_fetch_error_load();

    char next[sizeof(last_fetch_error)];
    if (error) {
        strncpy(next, error, sizeof(next) - 1);
        next[sizeof(next) - 1] = '\0';
    } else {
        next[0] = '\0';
    }

    if (strcmp(next, last_fetch_error) == 0) {
        return;  // avoid an NVS write on every rotation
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

// From X-Post-Rotate-Wait-Sec: stay awake after rotating so the server can pull
// our config. Reset at the start of each fetch.
static int post_rotate_wait_sec = 0;

int utils_get_post_rotate_wait_sec(void)
{
    return post_rotate_wait_sec;
}

// X-Photoframe-Chime on the final response of this fetch, and whether the
// picture it came with then reached the panel. Reset at the start of each fetch.
static bool chime_header_seen = false;
static bool chime_requested = false;

bool utils_take_chime_request(void)
{
    bool requested = chime_requested;
    chime_requested = false;
    return requested;
}

typedef struct {
    download_sink_t *sink;
    long long free_bytes;  // storage free when the download began; -1 unknown
    int total_read;
    char *content_type;
    char *thumbnail_url;     // X-Thumbnail-URL, optional
    char *config_payload;    // X-Config-Payload, optional
    char *etag;              // optional, HTTP_ETAG_MAX_LEN bytes
    char *image_id;          // X-Image-Id, optional, DOWNLOAD_IMAGE_ID_MAX_LEN + 1 bytes
    bool tls_verify_failed;  // rejected by this attempt's trust anchor
} download_context_t;

_Static_assert(TLS_ERR_X509_CERT_VERIFY_FAILED == -MBEDTLS_ERR_X509_CERT_VERIFY_FAILED,
               "tls_error.h out of step with mbedtls");
_Static_assert(TLS_ERR_X509_FATAL_ERROR == -MBEDTLS_ERR_X509_FATAL_ERROR,
               "tls_error.h out of step with mbedtls");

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
        if (tls_error_is_certificate(mbedtls_code, verify_flags)) {
            ctx->tls_verify_failed = true;
        }
        break;
    }
    case HTTP_EVENT_HEADERS_SENT:
        // Each redirect hop is a new request: only the final response names the image
        if (ctx->image_id) {
            ctx->image_id[0] = '\0';
        }
        chime_header_seen = false;
        break;
    case HTTP_EVENT_ON_DATA:
        if (ctx->sink) {
            bool was_failed = ctx->sink->failed;
            if (!download_sink_write(ctx->sink, evt->data, evt->data_len) && !was_failed) {
                ESP_LOGE(TAG, "Storage full after %zu bytes; discarding the rest",
                         ctx->sink->written);
            }
            ctx->total_read += evt->data_len;
            // SD writes busy-poll SPI and can starve the IDLE watchdog on a
            // fast link; yield every 32 KB
            if ((ctx->total_read >> 15) != ((ctx->total_read - evt->data_len) >> 15)) {
                vTaskDelay(1);
            }
        }
        break;
    case HTTP_EVENT_ON_HEADER:
        if (strcasecmp(evt->header_key, "Content-Length") == 0) {
            if (ctx->sink) {
                download_sink_expect(ctx->sink, atoll(evt->header_value), ctx->free_bytes);
                if (ctx->sink->too_large) {
                    ESP_LOGE(TAG, "%s bytes won't fit in %lld free", evt->header_value,
                             ctx->free_bytes);
                }
            }
        } else if (strcasecmp(evt->header_key, "Content-Type") == 0) {
            snprintf(ctx->content_type, 128, "%s", evt->header_value);
        } else if (strcasecmp(evt->header_key, "X-Thumbnail-URL") == 0) {
            if (ctx->thumbnail_url && strlen(evt->header_value) > 0) {
                strncpy(ctx->thumbnail_url, evt->header_value, 511);
                ctx->thumbnail_url[511] = '\0';
                ESP_LOGI(TAG, "Thumbnail URL provided: %s", ctx->thumbnail_url);
            }
        } else if (strcasecmp(evt->header_key, "X-Image-Id") == 0) {
            // Names the album copy; an unusable id falls back to a time-based name
            if (ctx->image_id && !download_image_id_take(ctx->image_id, evt->header_value)) {
                ESP_LOGW(TAG, "Ignoring unusable X-Image-Id");
            }
        } else if (strcasecmp(evt->header_key, "X-Config-Payload") == 0) {
            size_t len = strlen(evt->header_value);
            // Cut short it would be invalid JSON: dropped whole instead
            if (ctx->config_payload && len >= REMOTE_CONFIG_MAX_LEN) {
                ESP_LOGW(TAG, "Ignoring a %zu-byte config payload (max %d)", len,
                         REMOTE_CONFIG_MAX_LEN - 1);
            } else if (ctx->config_payload && len > 0) {
                memcpy(ctx->config_payload, evt->header_value, len + 1);
                ESP_LOGI(TAG, "Config payload received from server");
            }
        } else if (strcasecmp(evt->header_key, "X-Post-Rotate-Wait-Sec") == 0) {
            int wait = atoi(evt->header_value);
            if (wait < 0) {
                wait = 0;
            } else if (wait > POST_ROTATE_WAIT_MAX_SEC) {
                wait = POST_ROTATE_WAIT_MAX_SEC;
            }
            post_rotate_wait_sec = wait;
            ESP_LOGI(TAG, "Server requested post-rotate wait: %d s", wait);
        } else if (strcasecmp(evt->header_key, "X-Photoframe-Chime") == 0) {
            chime_header_seen = chime_header_requests(evt->header_value);
            if (chime_header_seen) {
                ESP_LOGI(TAG, "Server asks for the chime after this picture");
            }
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

// Downloads into CURRENT_UPLOAD_PATH with retries; on 304 sets *not_modified.
// The thumbnail URL, config payload and ETag outputs are heap strings the
// caller frees. image_id gets a valid X-Image-Id, or "".
static esp_err_t fetch_perform_download(const schedule_t *sched, rotation_trigger_t trigger,
                                        bool *not_modified, image_format_t *format,
                                        char **thumbnail_url_out, char **config_payload_out,
                                        char **etag_out, char *image_id, uint32_t *asked)
{
    const char *url = sched->url;
    // Set by the header on either a 200 or a 304
    post_rotate_wait_sec = 0;
    chime_header_seen = false;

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

    thumbnail_url_buffer = calloc(512, 1);
    content_type = calloc(128, 1);
    config_payload_buffer = calloc(REMOTE_CONFIG_MAX_LEN, 1);
    etag_buffer = calloc(HTTP_ETAG_MAX_LEN, 1);

    if (!content_type || !thumbnail_url_buffer || !config_payload_buffer || !etag_buffer) {
        ESP_LOGE(TAG, "Failed to allocate memory for download context");
        // Every failure sets its own reason, so the UI never shows a stale one
        utils_set_last_fetch_error("Out of memory");
        free(content_type);
        free(thumbnail_url_buffer);
        free(config_payload_buffer);
        free(etag_buffer);
        return ESP_FAIL;
    }

    // Retries only within the time budget: after a slow attempt on a weak link
    // another one mostly spends battery on the same result (#121)
    int64_t fetch_start_us = esp_timer_get_time();
    // A rejected pin falls back to the CA bundle (e.g. a Let's Encrypt
    // intermediate change, #142), and is dropped if the bundle accepts. Trust
    // is only ever granted by the owner's request, never by a fetch.
    enum { TRUST_PIN, TRUST_BUNDLE } trust;
    size_t pinned_cert_len = 0;
    // The pin is its server's alone
    bool had_pin = config_manager_ca_cert_covers(url);
    bool pin_rejected = false;
    // A config request may replace the pin mid-fetch; the new one must survive
    uint32_t rejected_pin_generation = 0;
    char tls_err_msg[256] = {0};
    char storage_err_msg[96] = {0};
    trust = had_pin ? TRUST_PIN : TRUST_BUNDLE;

    int attempts = 0;
    for (int retry = 0; retry < max_retries; retry++) {
        if (retry > 0) {
            // The next attempt itself must start inside the budget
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
            continue;
        }

        memset(content_type, 0, 128);
        memset(config_payload_buffer, 0, REMOTE_CONFIG_MAX_LEN);
        memset(etag_buffer, 0, HTTP_ETAG_MAX_LEN);
        image_id[0] = '\0';

        download_sink_t sink;
        download_sink_open(&sink, file);
        uint64_t space_total = 0, space_free = 0;
        download_context_t ctx = {.sink = &sink,
                                  .free_bytes = storage_get_space(&space_total, &space_free)
                                                    ? (long long) space_free
                                                    : -1,
                                  .total_read = 0,
                                  .content_type = content_type,
                                  .thumbnail_url = thumbnail_url_buffer,
                                  .config_payload = config_payload_buffer,
                                  .etag = etag_buffer,
                                  .image_id = image_id};

        esp_http_client_config_t config = {
            .url = url,
            // Per socket operation, not the whole transfer: a slow-but-moving
            // download completes, a stalled one is abandoned
            .timeout_ms = FETCH_IO_TIMEOUT_MS,
            .event_handler = http_event_handler,
            .user_data = &ctx,
            .max_redirection_count = 5,
            .user_agent = "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36",
            .buffer_size_tx = 2048,
        };
        // Own copy: a config request can free the stored pin mid-download
        uint8_t *pinned_cert = NULL;
        uint32_t pin_generation = 0;
        if (trust == TRUST_PIN) {
            pinned_cert = config_manager_copy_ca_cert_der(url, &pinned_cert_len, &pin_generation);
            if (!pinned_cert && pinned_cert_len > 0) {
                // Never fall through to an unverified request
                ESP_LOGE(TAG, "Out of memory copying the pinned certificate");
                download_sink_close(&sink);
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
            download_sink_close(&sink);
            continue;
        }

        // Before the schedule's header, which may name its own Accept
        esp_http_client_set_header(client, "Accept", FRAME_IMAGE_ACCEPT);

        // The schedule's own token and header, for its URL alone
        const char *access_token = sched->access_token;
        if (access_token[0] != '\0') {
            char auth_header[ACCESS_TOKEN_MAX_LEN + 20];
            snprintf(auth_header, sizeof(auth_header), "Bearer %s", access_token);
            esp_http_client_set_header(client, "Authorization", auth_header);
            ESP_LOGI(TAG, "Added Authorization Bearer header (token length: %zu)",
                     strlen(access_token));
        }

        const char *header_key = sched->header_key;
        const char *header_value = sched->header_value;
        if (header_key[0] != '\0' && header_value[0] != '\0') {
            if (strcasecmp(header_key, "Authorization") == 0 && access_token[0] != '\0') {
                ESP_LOGW(TAG,
                         "Skipping custom Authorization header - access token takes precedence");
            } else {
                esp_http_client_set_header(client, header_key, header_value);
                ESP_LOGI(TAG, "Added custom HTTP header: %s", header_key);
            }
        }

        esp_http_client_set_header(client, "X-Rotation-Trigger", rotation_trigger_name(trigger));
        // The schedule in force, so a server can serve each its own (#180)
        if (sched->id[0] != '\0') {
            esp_http_client_set_header(client, "X-Rotation-Schedule", sched->id);
        }

        char width_str[16];
        char height_str[16];
        snprintf(width_str, sizeof(width_str), "%d", BOARD_HAL_DISPLAY_WIDTH);
        snprintf(height_str, sizeof(height_str), "%d", BOARD_HAL_DISPLAY_HEIGHT);
        esp_http_client_set_header(client, "X-Display-Width", width_str);
        esp_http_client_set_header(client, "X-Display-Height", height_str);
        // What to dither for: it changes when the owner picks another panel
        esp_http_client_set_header(client, "X-Display-Type", BOARD_HAL_DISPLAY_TYPE);
        esp_http_client_set_header(
            client, "X-Display-Orientation",
            config_manager_get_display_orientation() == DISPLAY_ORIENTATION_LANDSCAPE ? "landscape"
                                                                                      : "portrait");

        const esp_app_desc_t *app_desc = esp_app_get_description();
        esp_http_client_set_header(client, "X-Firmware-Version", app_desc->version);

        // Only this URL's: another server's ETag may name a different picture
        const char *stored_etag = config_manager_get_image_etag(url);
        if (stored_etag && stored_etag[0] != '\0') {
            esp_http_client_set_header(client, "If-None-Match", stored_etag);
        }

        // A payload answers this config; an edit after it wins
        *asked = config_manager_get_config_edits();
        char config_ts[24];
        snprintf(config_ts, sizeof(config_ts), "%lld",
                 (long long) config_manager_get_config_last_updated());
        esp_http_client_set_header(client, "X-Config-Last-Updated", config_ts);
        // 2: schedules are rotate_schedules, which a config push must use (#180)
        esp_http_client_set_header(client, "X-Config-Format", "2");

        processing_settings_t proc_settings;
        if (processing_settings_load(&proc_settings) != ESP_OK) {
            processing_settings_get_defaults(&proc_settings);
        }
        char *settings_json = processing_settings_to_json(&proc_settings);
        if (settings_json) {
            esp_http_client_set_header(client, "X-Processing-Settings", settings_json);
            free(settings_json);
        }

        color_palette_t palette;
        if (color_palette_load(&palette) != ESP_OK) {
            color_palette_get_defaults(&palette);
        }
        char *palette_json = color_palette_to_json(&palette);
        if (palette_json) {
            esp_http_client_set_header(client, "X-Color-Palette", palette_json);
            free(palette_json);
        }

        // Omitted when unknown (-1), so absence means "unknown" (#123)
        int battery_percent = board_hal_get_battery_percent();
        if (battery_percent >= 0 && battery_percent <= 100) {
            char batt_str[4];
            snprintf(batt_str, sizeof(batt_str), "%d", battery_percent);
            esp_http_client_set_header(client, "X-Battery-Percentage", batt_str);
        }

        // Likewise only from a sensor that answered (#157)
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

        bool stored = download_sink_close(&sink);
        esp_http_client_cleanup(client);
        free(pinned_cert);

        if (err == ESP_OK && pin_rejected) {
            if (config_manager_clear_ca_cert_der_if_unchanged(url, rejected_pin_generation)) {
                ESP_LOGW(TAG, "The CA bundle verifies the server; dropped the pinned certificate");
                config_manager_touch_config_following(asked);
            } else {
                ESP_LOGW(TAG, "Pinned certificate was replaced during the fetch; keeping it");
            }
            pin_rejected = false;
        }

        // eInk keeps the last image without power, so a 304 needs no refresh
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

        // A retry would fill the storage the same way
        if (!stored && download_sink_storage_failed(&sink, status_code)) {
            unlink(temp_upload_path);
            if (sink.too_large) {
                snprintf(storage_err_msg, sizeof(storage_err_msg),
                         "Image too large for storage (%d KB, %lld KB free)", content_length / 1024,
                         ctx.free_bytes / 1024);
            } else {
                snprintf(storage_err_msg, sizeof(storage_err_msg),
                         "Storage full while saving the image");
            }
            ESP_LOGE(TAG, "%s", storage_err_msg);
            break;
        }

        if (err == ESP_OK && status_code == 200 && total_downloaded > 0) {
            ESP_LOGI(TAG, "Downloaded %d bytes (content_length: %d), content_type: %s in %d ms",
                     total_downloaded, content_length, content_type,
                     (int) ((esp_timer_get_time() - fetch_start_us) / 1000));
            heap_log(TAG, "after download");
            break;
        }

        if (err != ESP_OK) {
            ESP_LOGE(TAG, "HTTP request failed: %s", esp_err_to_name(err));
        } else if (status_code != 200) {
            ESP_LOGE(TAG, "HTTP request failed with status code: %d", status_code);
        } else if (total_downloaded <= 0) {
            ESP_LOGE(TAG, "No data downloaded from URL");
        }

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

        // A 4xx won't change on retry (#121, #134); 5xx and transport errors retry
        if (err == ESP_OK && status_code >= 400 && status_code < 500) {
            ESP_LOGW(TAG, "HTTP %d will not change on retry; giving up", status_code);
            break;
        }
    }
    if (err != ESP_OK || status_code != 200 || total_downloaded <= 0 || storage_err_msg[0]) {
        ESP_LOGE(TAG, "Failed to download image after %d attempt(s) in %d ms", attempts,
                 (int) ((esp_timer_get_time() - fetch_start_us) / 1000));
        char err_msg[256];
        if (storage_err_msg[0] != '\0') {
            snprintf(err_msg, sizeof(err_msg), "%s", storage_err_msg);
        } else if (tls_err_msg[0] != '\0') {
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

    // Persisted by the caller only once the image is on the panel, or a failed
    // display would be followed by 304s forever (#134)
    *etag_out = etag_buffer;

    // Content-Type may be unreliable; it's only the fallback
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

// Into a staging file: .current.jpg keeps previewing the panel's picture until
// the new one shows (fetch_promote_thumbnail)
static bool fetch_download_thumbnail(const char *thumbnail_url, const schedule_t *sched)
{
    ESP_LOGI(TAG, "Downloading thumbnail from: %s", thumbnail_url);

    const char *temp_jpg_path = CURRENT_THUMB_UPLOAD_PATH;
    FILE *thumb_file = fopen(temp_jpg_path, "wb");
    if (!thumb_file) {
        return false;
    }

    char thumb_content_type[128] = {0};
    download_sink_t thumb_sink;
    download_sink_open(&thumb_sink, thumb_file);
    uint64_t space_total = 0, space_free = 0;
    download_context_t thumb_ctx = {
        .sink = &thumb_sink,
        .free_bytes = storage_get_space(&space_total, &space_free) ? (long long) space_free : -1,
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
    // On the schedule's server it carries the same token, so it's verified like
    // the image fetch: the pin if it is that server's, otherwise the CA bundle
    uint8_t *thumb_pin = NULL;
    size_t pin_len = 0;
    uint32_t pin_generation = 0;
    bool same_server = url_same_server(thumbnail_url, sched->url);
    if (strncasecmp(thumbnail_url, "https://", 8) == 0 &&
        config_manager_ca_cert_covers(thumbnail_url)) {
        thumb_pin = config_manager_copy_ca_cert_der(thumbnail_url, &pin_len, &pin_generation);
        if (!thumb_pin && pin_len > 0) {
            download_sink_close(&thumb_sink);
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
        download_sink_close(&thumb_sink);
        unlink(temp_jpg_path);
        return false;
    }

    const char *thumb_token = same_server ? sched->access_token : "";
    if (thumb_token[0] != '\0') {
        char thumb_auth[ACCESS_TOKEN_MAX_LEN + 20];
        snprintf(thumb_auth, sizeof(thumb_auth), "Bearer %s", thumb_token);
        esp_http_client_set_header(thumb_client, "Authorization", thumb_auth);
    }
    const char *thumb_hk = sched->header_key;
    const char *thumb_hv = sched->header_value;
    if (same_server && thumb_hk[0] != '\0' && thumb_hv[0] != '\0' &&
        !(strcasecmp(thumb_hk, "Authorization") == 0 && thumb_token[0] != '\0')) {
        esp_http_client_set_header(thumb_client, thumb_hk, thumb_hv);
    }

    esp_err_t thumb_err = esp_http_client_perform(thumb_client);
    int thumb_status = esp_http_client_get_status_code(thumb_client);

    bool thumb_stored = download_sink_close(&thumb_sink);
    esp_http_client_cleanup(thumb_client);
    free(thumb_pin);

    if (thumb_err == ESP_OK && thumb_status == 200 && thumb_ctx.total_read > 0 && thumb_stored) {
        ESP_LOGI(TAG, "Thumbnail downloaded successfully: %d bytes", thumb_ctx.total_read);
        return true;
    }

    ESP_LOGW(TAG, "Failed to download thumbnail (status: %d)", thumb_status);
    unlink(temp_jpg_path);
    return false;
}

// Call only once the panel shows its image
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

// { "config": {...}, "processing_settings": {...}, "color_palette": {...} }
typedef struct {
    cJSON *payload;
} remote_apply_t;

// The payload's settings, run with config writes locked
static bool fetch_apply_remote_locked(void *arg)
{
    remote_apply_t *r = arg;
    cJSON *payload = r->payload;
    bool applied = false;

    cJSON *config_obj = cJSON_GetObjectItem(payload, "config");
    if (config_obj && cJSON_IsObject(config_obj)) {
        apply_config_from_json_locked(config_obj, true);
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
    return applied;
}

// Applies config the server pushed, if it may manage the frame
static void fetch_apply_remote_config(const char *config_payload, const char *url, uint32_t asked)
{
    cJSON *payload = cJSON_Parse(config_payload);
    if (!payload) {
        ESP_LOGE(TAG, "Failed to parse config payload JSON");
        return;
    }
    remote_apply_t r = {.payload = payload};
    switch (config_apply_as_manager(url, asked, fetch_apply_remote_locked, &r)) {
    case MANAGER_NOT_ALLOWED:
        ESP_LOGW(TAG, "Ignoring config pushed by %s, not allowed to manage the frame", url);
        break;
    case MANAGER_SUPERSEDED:
        // The next request sends the edit's stamp, and the server takes it
        ESP_LOGW(TAG, "Ignoring config pushed by %s, edited on the frame since", url);
        break;
    case MANAGER_APPLIED:
        ESP_LOGI(TAG, "Remote config payload applied");
        heap_log(TAG, "after config");
        break;
    }
    cJSON_Delete(payload);
}

static bool path_exists(const char *path)
{
    struct stat st;
    return stat(path, &st) == 0;
}

// Saving is on, and the X-Image-Id photo from that server isn't there already
static bool fetch_should_save_to_album(const char *scope, const char *image_id, bool save)
{
    if (!storage_has_persistent_storage() || !save) {
        return false;
    }
    char downloads_path[256];
    snprintf(downloads_path, sizeof(downloads_path), "%s/Downloads", IMAGE_DIRECTORY);
    if (download_album_has_copy(downloads_path, scope, image_id,
                                config_manager_get_legacy_download_scope(), path_exists)) {
        ESP_LOGI(TAG, "Downloads album already has this photo; not saving it again");
        return false;
    }
    return true;
}

// Streams a PNG/JPG straight to the display; a pre-processed PNG needs only a
// validating decode. With album saving on, the frame is snapshotted to the
// album as .epdgz under the display mutex.
static esp_err_t fetch_stream_display(image_format_t image_format, bool save,
                                      bool thumbnail_downloaded, const char *scope,
                                      const char *image_id)
{
    const char *temp_upload_path = CURRENT_UPLOAD_PATH;
    const char *temp_jpg_path = CURRENT_JPG_PATH;
    const char *temp_png_path = CURRENT_PNG_PATH;

    dither_algorithm_t algo = processing_settings_get_dithering_algorithm();

    bool persistent = storage_has_persistent_storage();
    bool save_to_album = fetch_should_save_to_album(scope, image_id, save);

    // Decided before display so the current-image link is set with the refresh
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
            char base[96];
            download_album_base_name(scope, image_id, (long long) time(NULL), base, sizeof(base));
            snprintf(album_image_path, sizeof(album_image_path), "%s/%s.epdgz", downloads_path,
                     base);
            snprintf(album_thumb_path, sizeof(album_thumb_path), "%s/%s.jpg", downloads_path, base);
        }
    }

    // Without a preview, the current-image link points at the kept original
    bool album_has_preview = thumbnail_downloaded || image_format == IMAGE_FORMAT_JPG;

    // Read into RAM so the JPG file can be staged as the album preview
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
            // MemFS lives in PSRAM; drop the file now that a copy exists
            unlink(temp_upload_path);
        }
    }

    // The album preview must exist before end_rgb_stream publishes the link,
    // or /api/current_image can 404. Everything else waits for the display.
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

    // Published instead if the album snapshot fails
    const char *fallback_name =
        (persistent && image_format == IMAGE_FORMAT_JPG) ? temp_jpg_path : temp_png_path;

    display_publish_t pub = {
        .display_name = (save_to_album && album_has_preview) ? album_image_path : fallback_name,
        .save_path = save_to_album ? album_image_path : NULL,
        .fallback_name = fallback_name,
    };

    esp_err_t err;
    if (image_format == IMAGE_FORMAT_PNG) {
        err = display_flow_stream_file(temp_upload_path, image_format, algo, &pub, !persistent);
    } else {
        err = image_processor_process_to_display(file_buffer, file_size, image_format, algo, &pub);
        heap_caps_free(file_buffer);
    }

    if (err == ESP_ERR_NOT_FINISHED) {
        // Displayed, but the album snapshot failed (e.g. storage full);
        // end_rgb_stream published the fallback name, so keep the original
        ESP_LOGW(TAG, "Album snapshot failed; keeping download as current image only");
        if (preview_staged) {
            // Restore the staged preview as the current thumbnail; the old one
            // must go first, or the rename fails on FAT
            unlink(temp_jpg_path);
            if (rename(album_thumb_path, temp_jpg_path) == 0) {
                thumbnail_downloaded = true;
            } else {
                // The keep-original disposal keeps a JPG original as the preview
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

    // Only now may the previous display's files be replaced
    if (save_to_album) {
        if (!album_has_preview) {
            // The original stays in the published current-image slot
            display_flow_retire_source(temp_upload_path, image_format, false);
        } else {
            // The album holds image and preview; nothing stays in .current.*
            unlink(temp_upload_path);
            display_flow_drop_stale_current(NULL, false);
        }
        ESP_LOGI(TAG, "Saved to Downloads album: %s", album_image_path);
    } else {
        // Keep-original policy, as the direct display endpoint does; the
        // original stays the preview if promoting the thumbnail fails
        if (thumb_staged) {
            thumbnail_downloaded = fetch_promote_thumbnail();
            thumb_staged = false;
        }
        display_flow_retire_source(temp_upload_path, image_format, thumbnail_downloaded);
    }
    if (thumb_staged) {
        // Its album staging failed; the original serves as the preview
        unlink(CURRENT_THUMB_UPLOAD_PATH);
    }

    ESP_LOGI(TAG, "Image displayed via stream");
    utils_set_last_fetch_error(NULL);
    return ESP_OK;
}

// EPDGZ/BMP are display-ready, so they're shown from the file
static esp_err_t fetch_display_file(image_format_t image_format, bool save, bool thumbnail_fresh,
                                    const char *scope, const char *image_id)
{
    // The previous .jpg preview stays until the panel shows the new image
    const char *staged = display_flow_stage_file(CURRENT_UPLOAD_PATH, image_format);
    if (!staged) {
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Failed to stage downloaded image");
        return ESP_FAIL;
    }
    bool thumb_staged = thumbnail_fresh;

    char display_path[512];
    snprintf(display_path, sizeof(display_path), "%s", staged);

    char album_thumb_path[512] = {0};  // set once a thumbnail joins an id-named copy
    if (fetch_should_save_to_album(scope, image_id, save)) {
        char downloads_path[256];
        snprintf(downloads_path, sizeof(downloads_path), "%s/Downloads", IMAGE_DIRECTORY);

        struct stat st;
        if (stat(downloads_path, &st) != 0 && mkdir(downloads_path, 0755) != 0) {
            ESP_LOGW(TAG, "Failed to create Downloads directory, using temp path");
        } else {
            char filename_base[96];
            download_album_base_name(scope, image_id, (long long) time(NULL), filename_base,
                                     sizeof(filename_base));

            const char *save_ext = (image_format == IMAGE_FORMAT_EPD_GZ) ? ".epdgz" : ".bmp";
            char final_image_path[512];
            snprintf(final_image_path, sizeof(final_image_path), "%s/%s%s", downloads_path,
                     filename_base, save_ext);

            if (rename(staged, final_image_path) != 0) {
                ESP_LOGW(TAG, "Failed to move image to Downloads album, using temp path");
            } else {
                snprintf(display_path, sizeof(display_path), "%s", final_image_path);

                bool thumbnail_saved_to_album = false;
                if (thumb_staged) {
                    char final_thumb_path[512];
                    snprintf(final_thumb_path, sizeof(final_thumb_path), "%s/%s.jpg",
                             downloads_path, filename_base);
                    if (rename(CURRENT_THUMB_UPLOAD_PATH, final_thumb_path) == 0) {
                        thumbnail_saved_to_album = true;
                        thumb_staged = false;
                        if (download_image_id_is_valid(image_id)) {
                            snprintf(album_thumb_path, sizeof(album_thumb_path), "%s",
                                     final_thumb_path);
                        }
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
        // A previous link may name the staged slot and must not resolve to the
        // failed download. An id-named album copy would stop it being saved again.
        if (strcmp(display_path, staged) == 0 || download_image_id_is_valid(image_id)) {
            unlink(display_path);
        }
        if (album_thumb_path[0]) {
            unlink(album_thumb_path);
        }
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Failed to display fetched image");
        return ESP_FAIL;
    }

    // Keep the displayed original for /api/current_image; drop stale siblings
    bool keep_thumbnail = thumb_staged && fetch_promote_thumbnail();
    display_flow_drop_stale_current(display_path, keep_thumbnail);

    utils_set_last_fetch_error(NULL);
    return ESP_OK;
}

esp_err_t fetch_and_display_image_from_url(const schedule_t *sched, rotation_trigger_t trigger,
                                           bool *not_modified)
{
    const char *url = sched->url;
    if (not_modified) {
        *not_modified = false;
    }
    chime_requested = false;
    if (!url || !url[0]) {
        ESP_LOGW(TAG, "URL rotation mode, but no image URL is set");
        utils_set_last_fetch_error("No image URL set");
        return ESP_ERR_INVALID_STATE;
    }
    ESP_LOGI(TAG, "Fetching image from URL: %s", url);
    heap_log(TAG, "before fetch");

    // `url` is normally the configured one, which a config push may replace
    char fetched_url[IMAGE_URL_MAX_LEN];
    snprintf(fetched_url, sizeof(fetched_url), "%s", url);

    image_format_t image_format = IMAGE_FORMAT_UNKNOWN;
    char *thumbnail_url = NULL;
    char *config_payload = NULL;
    char *etag = NULL;
    char image_id[DOWNLOAD_IMAGE_ID_MAX_LEN + 1] = {0};
    bool was_not_modified = false;
    uint32_t asked = 0;
    esp_err_t err =
        fetch_perform_download(sched, trigger, &was_not_modified, &image_format, &thumbnail_url,
                               &config_payload, &etag, image_id, &asked);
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
        thumbnail_downloaded = fetch_download_thumbnail(thumbnail_url, sched);
    }
    free(thumbnail_url);

    // Only a server the owner let manage the frame may change its settings
    if (config_payload && strlen(config_payload) > 0) {
        fetch_apply_remote_config(config_payload, fetched_url, asked);
    }
    free(config_payload);

    // Ids are each server's own: the album copy's name says whose
    char scope[DOWNLOAD_SCOPE_LEN + 1];
    download_scope_of(fetched_url, scope);
    esp_err_t shown;
    switch (image_format) {
    case IMAGE_FORMAT_PNG:
    case IMAGE_FORMAT_JPG:
        shown = fetch_stream_display(image_format, sched->save_downloaded, thumbnail_downloaded,
                                     scope, image_id);
        break;
    case IMAGE_FORMAT_EPD_GZ:
    case IMAGE_FORMAT_BMP:
        shown = fetch_display_file(image_format, sched->save_downloaded, thumbnail_downloaded,
                                   scope, image_id);
        break;
    default:
        ESP_LOGE(TAG, "Unsupported image format: %d", image_format);
        unlink(CURRENT_UPLOAD_PATH);
        unlink(CURRENT_THUMB_UPLOAD_PATH);
        utils_set_last_fetch_error("Unsupported image format");
        shown = ESP_FAIL;
        break;
    }

    // Only a picture that reached the panel claims the ETag; after a failure the
    // stored one still names the panel's picture
    if (shown == ESP_OK) {
        config_manager_set_image_etag(etag ? etag : "", fetched_url);
    }
    free(etag);
    // Only a picture that reached the panel chimes; a 304 returned above
    chime_requested = (shown == ESP_OK) && chime_header_seen;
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
    return trigger_image_rotation_at(trigger, time(NULL));
}

esp_err_t trigger_image_rotation_at(rotation_trigger_t trigger, time_t now)
{
    // A copy: a config request may replace the schedules mid-fetch
    schedule_t *sched = malloc(sizeof(*sched));
    if (!sched) {
        return ESP_ERR_NO_MEM;
    }
    rotation_mode_t rotation_mode = config_manager_copy_schedule_at(now, sched);
    esp_err_t result = ESP_OK;

    if (rotation_mode == ROTATION_MODE_URL) {
        ESP_LOGI(TAG, "URL rotation (schedule %s) - downloading from: %s", sched->id, sched->url);

        bool not_modified = false;
        if (fetch_and_display_image_from_url(sched, trigger, &not_modified) == ESP_OK) {
            if (not_modified) {
                ESP_LOGI(TAG, "Image unchanged on server, skipping display refresh");
            }
            // The panel has finished its refresh (the driver waits on BUSY);
            // the chime plays before anything goes back to sleep
            if (chime_should_play(utils_take_chime_request(), !not_modified,
                                  config_manager_get_chime_volume())) {
                chime_play();
            }
        } else {
            // Keep the current picture rather than a random fallback costing a full
            // refresh (~30 s at high current) on every failed wake (#121)
            ESP_LOGE(TAG, "Failed to fetch image from URL; keeping the current picture");
            result = ESP_FAIL;
        }
    } else {
        // A storage picture isn't the URL's: a 304 for its ETag must not keep it
        // up. Nothing drawn leaves the URL's picture, and its ETag, in place.
        if (display_manager_rotate_from_storage(sched->sequential)) {
            config_manager_clear_image_etag();
        }
    }

    free(sched);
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
    // Kept until setup finishes, so the QR of a frame asleep mid-setup still works
    if (config_manager_get_setup_password()[0] == '\0') {
        char password[SETUP_AP_PASSWORD_LEN + 1];
        wifi_mode_make_password(password, SETUP_AP_PASSWORD_LEN, esp_random);
        config_manager_set_setup_password(password);
    }
    return config_manager_get_setup_password();
}

const char *get_setup_ap_ssid(void)
{
    static char ap_ssid[32];
    static bool built = false;

    if (!built) {
        const char *id = get_device_id();
        // Last 5 hex chars, uppercased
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
