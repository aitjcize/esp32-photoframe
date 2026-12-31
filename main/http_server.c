#include "http_server.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "album_manager.h"
#include "album_name.h"
#include "board_hal.h"
#include "bt_wake_info.h"
#include "cJSON.h"
#include "cert_pin.h"
#include "color_palette.h"
#include "config.h"
#include "config_manager.h"
#include "crash_log.h"
#include "debug_log.h"
#include "display_flow.h"
#include "display_manager.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_ota_ops.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_vfs.h"
#include "freertos/task.h"
#include "ha_integration.h"
#include "heap_watch.h"
#include "http_auth.h"
#include "http_header.h"
#include "http_upload.h"
#include "image_processor.h"
#include "image_routes.h"
#include "lwip/sockets.h"
#include "nvs_flash.h"
#include "ota_attempt.h"
#include "ota_manager.h"
#include "ota_policy.h"
#include "panel_store.h"
#include "periodic_tasks.h"
#include "pin_store.h"
#include "power_manager.h"
#include "processing_settings.h"
#include "request_guard.h"
#include "reset_reason.h"
#include "rtc_clock.h"
#include "sdcard.h"
#include "storage.h"
#include "tailscale.h"
#include "utils.h"
#include "wake_policy.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"
#include "wifi_store.h"

#ifndef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#endif

static const char *TAG = "http_server";
static httpd_handle_t server = NULL;
static bool system_ready = false;

#define HTTPD_503 "503 Service Unavailable"

extern const uint8_t index_html_start[] asm("_binary_index_html_gz_start");
extern const uint8_t index_html_end[] asm("_binary_index_html_gz_end");
extern const uint8_t index_css_start[] asm("_binary_index_css_gz_start");
extern const uint8_t index_css_end[] asm("_binary_index_css_gz_end");
extern const uint8_t index_js_start[] asm("_binary_index_js_gz_start");
extern const uint8_t index_js_end[] asm("_binary_index_js_gz_end");
extern const uint8_t index2_js_start[] asm("_binary_index2_js_gz_start");
extern const uint8_t index2_js_end[] asm("_binary_index2_js_gz_end");
extern const uint8_t exif_reader_js_start[] asm("_binary_exif_reader_js_gz_start");
extern const uint8_t exif_reader_js_end[] asm("_binary_exif_reader_js_gz_end");
extern const uint8_t browser_js_start[] asm("_binary_browser_js_gz_start");
extern const uint8_t browser_js_end[] asm("_binary_browser_js_gz_end");
extern const uint8_t vite_browser_external_js_start[] asm(
    "_binary___vite_browser_external_js_gz_start");
extern const uint8_t vite_browser_external_js_end[] asm(
    "_binary___vite_browser_external_js_gz_end");
extern const uint8_t icon_svg_start[] asm("_binary_icon_svg_gz_start");
extern const uint8_t icon_svg_end[] asm("_binary_icon_svg_gz_end");
extern const uint8_t measurement_sample_jpg_start[] asm("_binary_measurement_sample_jpg_start");
extern const uint8_t measurement_sample_jpg_end[] asm("_binary_measurement_sample_jpg_end");

// Optional HTTP Basic auth (#130), off unless the owner sets a password; the
// username is ignored. Basic because browsers prompt for it natively (no login
// page or session). Plain HTTP, so it only deters casual access on the LAN;
// device TLS was rejected (cert trust, RAM, battery). The captive-portal
// provisioning httpd is separate and intentionally ungated.

typedef esp_err_t (*http_handler_fn)(httpd_req_t *);

// Client address for the brute-force limiter (IPv4 v4-mapped); all-zero, one
// shared bucket, if the peer can't be read.
static void client_addr(httpd_req_t *req, uint8_t out[HTTP_AUTH_ADDR_LEN])
{
    memset(out, 0, HTTP_AUTH_ADDR_LEN);
    struct sockaddr_storage peer;
    socklen_t len = sizeof(peer);
    if (getpeername(httpd_req_to_sockfd(req), (struct sockaddr *) &peer, &len) != 0) {
        return;
    }
    if (peer.ss_family == AF_INET6) {
        memcpy(out, &((struct sockaddr_in6 *) &peer)->sin6_addr, HTTP_AUTH_ADDR_LEN);
    } else if (peer.ss_family == AF_INET) {
        out[10] = 0xff;
        out[11] = 0xff;
        memcpy(out + 12, &((struct sockaddr_in *) &peer)->sin_addr, 4);
    }
}

typedef enum { AUTH_OK, AUTH_DENIED, AUTH_LOCKED_OUT } auth_result_t;

static auth_result_t http_auth_check(httpd_req_t *req, int64_t *retry_after_ms)
{
    const char *expected = config_manager_get_http_password();
    if (expected == NULL || expected[0] == '\0') {
        return AUTH_OK;
    }

    size_t len = httpd_req_get_hdr_value_len(req, "Authorization");
    if (len == 0) {
        // The browser's first request before it prompts; not a guess.
        return AUTH_DENIED;
    }

    uint8_t addr[HTTP_AUTH_ADDR_LEN];
    client_addr(req, addr);
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (!http_auth_limiter_allowed(addr, now_ms, retry_after_ms)) {
        return AUTH_LOCKED_OUT;
    }

    bool ok = false;
    char header[257];
    if (len <= 256 &&
        httpd_req_get_hdr_value_str(req, "Authorization", header, sizeof(header)) == ESP_OK) {
        ok = http_auth_header_matches(header, expected);
    }
    http_auth_limiter_record(addr, ok, now_ms);
    if (!ok) {
        ESP_LOGW(TAG, "Wrong device password from a client");
    }
    return ok ? AUTH_OK : AUTH_DENIED;
}

// Refuse requests a web page made rather than the owner (DNS rebinding or a
// cross-site write; see request_guard.h).
static bool refuse_foreign_request(httpd_req_t *req)
{
    char host[256];
    bool has_host = get_header(req, "Host", host, sizeof(host));
    if (has_host) {
        // The frame's own names, under whatever domain the router gives it. Not
        // while it has the default name, which every frame shares.
        char mdns_name[64], dhcp_name[64];
        const char *device_name = config_manager_get_device_name();
        size_t own_count = hostname_own_names(device_name ? device_name : "", DEFAULT_DEVICE_NAME,
                                              mdns_name, dhcp_name, sizeof(mdns_name));
        const char *own[] = {mdns_name, dhcp_name};
        if (!request_guard_host_allowed(host, own, own_count) &&
            !request_guard_tailnet_host(host)) {
            ESP_LOGW(TAG, "Refused a request addressed to another host name");
            httpd_resp_set_status(req, "403 Forbidden");
            httpd_resp_set_type(req, "application/json");
            httpd_resp_sendstr(req,
                               "{\"error\":\"use the frame's IP address or local name (or rename "
                               "the frame to reach it by its router DNS name)\"}");
            return true;
        }
    }

    if (req->method == HTTP_POST || req->method == HTTP_PUT || req->method == HTTP_PATCH ||
        req->method == HTTP_DELETE) {
        char origin[256];
        bool has_origin = get_header(req, "Origin", origin, sizeof(origin));
        if (has_origin && !request_guard_origin_allowed(origin, has_host ? host : NULL)) {
            ESP_LOGW(TAG, "Refused a write from another site");
            httpd_resp_set_status(req, "403 Forbidden");
            httpd_resp_set_type(req, "application/json");
            httpd_resp_sendstr(req, "{\"error\":\"requests from other sites are not allowed\"}");
            return true;
        }
    }
    return false;
}

// Dispatch trampoline: the real handler travels in user_ctx (no route used it).
static esp_err_t auth_gate(httpd_req_t *req)
{
    if (refuse_foreign_request(req)) {
        return ESP_OK;
    }
    int64_t retry_after_ms = 0;
    auth_result_t result = http_auth_check(req, &retry_after_ms);
    if (result == AUTH_LOCKED_OUT) {
        // Lockouts are capped at HTTP_AUTH_LOCKOUT_MAX_MS, so this fits.
        char retry_after[12];
        snprintf(retry_after, sizeof(retry_after), "%u",
                 (unsigned) ((retry_after_ms + 999) / 1000));
        httpd_resp_set_status(req, "429 Too Many Requests");
        httpd_resp_set_hdr(req, "Retry-After", retry_after);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"error\":\"too many wrong passwords, try again later\"}");
        return ESP_OK;
    }
    if (result == AUTH_DENIED) {
        httpd_resp_set_status(req, "401 Unauthorized");
        httpd_resp_set_hdr(req, "WWW-Authenticate", "Basic realm=\"ESP32 PhotoFrame\"");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"error\":\"authentication required\"}");
        return ESP_OK;
    }
    return ((http_handler_fn) req->user_ctx)(req);
}

// Every route goes through here so a new endpoint can't miss the auth gate.
static void register_uri(const char *uri, httpd_method_t method, http_handler_fn handler)
{
    httpd_uri_t u = {
        .uri = uri, .method = method, .handler = auth_gate, .user_ctx = (void *) handler};
    httpd_register_uri_handler(server, &u);
}

static esp_err_t index_handler(httpd_req_t *req)
{
    const size_t index_html_size = (index_html_end - index_html_start);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_html_start, index_html_size);
    return ESP_OK;
}

static esp_err_t index_css_handler(httpd_req_t *req)
{
    const size_t index_css_size = (index_css_end - index_css_start);
    httpd_resp_set_type(req, "text/css");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_css_start, index_css_size);
    return ESP_OK;
}

static esp_err_t index_js_handler(httpd_req_t *req)
{
    const size_t index_js_size = (index_js_end - index_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_js_start, index_js_size);
    return ESP_OK;
}

static esp_err_t index2_js_handler(httpd_req_t *req)
{
    const size_t index2_js_size = (index2_js_end - index2_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index2_js_start, index2_js_size);
    return ESP_OK;
}

static esp_err_t exif_reader_js_handler(httpd_req_t *req)
{
    const size_t exif_reader_js_size = (exif_reader_js_end - exif_reader_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) exif_reader_js_start, exif_reader_js_size);
    return ESP_OK;
}

static esp_err_t browser_js_handler(httpd_req_t *req)
{
    const size_t browser_js_size = (browser_js_end - browser_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) browser_js_start, browser_js_size);
    return ESP_OK;
}

static esp_err_t vite_browser_external_js_handler(httpd_req_t *req)
{
    const size_t vite_browser_external_js_size =
        (vite_browser_external_js_end - vite_browser_external_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) vite_browser_external_js_start,
                    vite_browser_external_js_size);
    return ESP_OK;
}

static esp_err_t icon_handler(httpd_req_t *req)
{
    const size_t icon_svg_size = (icon_svg_end - icon_svg_start);
    httpd_resp_set_type(req, "image/svg+xml");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) icon_svg_start, icon_svg_size);
    return ESP_OK;
}

static esp_err_t measurement_sample_handler(httpd_req_t *req)
{
    const size_t measurement_sample_jpg_size =
        (measurement_sample_jpg_end - measurement_sample_jpg_start);
    httpd_resp_set_type(req, "image/jpeg");
    httpd_resp_send(req, (const char *) measurement_sample_jpg_start, measurement_sample_jpg_size);
    return ESP_OK;
}

_Static_assert(HTTPD_SOCK_ERR_TIMEOUT == HTTP_UPLOAD_RECV_TIMEOUT,
               "http_upload expects httpd's receive-timeout code");

static int upload_recv(void *ctx, char *buf, size_t len)
{
    return httpd_req_recv((httpd_req_t *) ctx, buf, len);
}

static void send_upload_error(httpd_req_t *req, const http_upload_error_t *err)
{
    httpd_resp_send_err(req,
                        err->status == HTTP_UPLOAD_BAD_REQUEST ? HTTPD_400_BAD_REQUEST
                                                               : HTTPD_500_INTERNAL_SERVER_ERROR,
                        err->message);
}

// Sends the error response on failure
static esp_err_t parse_multipart_upload(httpd_req_t *req, const char *base_dir,
                                        const char *image_filename, const char *thumb_filename,
                                        multipart_result_t *result, bool require_png)
{
    char content_type[128] = {0};
    bool has_content_type = httpd_req_get_hdr_value_str(req, "Content-Type", content_type,
                                                        sizeof(content_type)) == ESP_OK;
    http_upload_error_t err;
    if (!http_upload_parse_multipart(upload_recv, req, req->content_len,
                                     has_content_type ? content_type : NULL, base_dir,
                                     image_filename, thumb_filename, result, require_png, &err)) {
        send_upload_error(req, &err);
        return ESP_FAIL;
    }
    return ESP_OK;
}

// Answers a request that can't be taken now: one that draws or stores a picture, or
// takes the memory an install needs
static bool refuse_while_busy(httpd_req_t *req, bool display_busy)
{
    const char *why = image_routes_busy_message(ota_installing(), display_busy);
    if (!why) {
        return false;
    }
    ESP_LOGW(TAG, "Rejecting %s: %s", req->uri, why);
    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "busy");
    cJSON_AddStringToObject(response, "message", why);
    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_status(req, "503 Service Unavailable");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return true;
}

static esp_err_t send_display_success(httpd_req_t *req)
{
    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    cJSON_AddStringToObject(response, "message", "Image displayed successfully");
    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    esp_err_t send_err = httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    if (send_err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to send response (connection likely closed): %d", send_err);
    }
    return ESP_OK;
}

static void send_process_error(httpd_req_t *req, esp_err_t err)
{
    ESP_LOGE(TAG, "Failed to process image: %s", esp_err_to_name(err));
    if (err == ESP_ERR_INVALID_SIZE) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "Image is too large. Please resize and try again.");
    } else if (err == ESP_ERR_NO_MEM) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "Image requires too much memory to process.");
    } else if (err == ESP_ERR_NOT_SUPPORTED && !image_processor_can_convert()) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, image_processor_get_last_error());
    } else if (err == DISPLAY_ERR_PANEL) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to display image");
    } else {
        const char *detail = image_processor_get_last_error();
        char errmsg[160];
        snprintf(errmsg, sizeof(errmsg), "Failed to process image%s%s", detail[0] ? ": " : "",
                 detail);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, errmsg);
    }
}

// Display the received image and answer the request. Consumes both files.
static esp_err_t display_received_image(httpd_req_t *req, const char *image_path,
                                        image_format_t format, const char *thumbnail_path)
{
    bool has_thumbnail = thumbnail_path != NULL;

    if (format == IMAGE_FORMAT_EPD_GZ || format == IMAGE_FORMAT_BMP) {
        const char *display_path = display_flow_stage_file(image_path, format);
        if (!display_path) {
            if (has_thumbnail)
                unlink(thumbnail_path);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                format == IMAGE_FORMAT_EPD_GZ ? "Failed to process EPDGZ"
                                                              : "Failed to process BMP");
            return ESP_FAIL;
        }

        if (display_manager_show_image(display_path) != ESP_OK) {
            // A previous display's link may point at this name; it must not
            // resolve to the failed upload
            unlink(display_path);
            if (has_thumbnail)
                unlink(thumbnail_path);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to display image");
            return ESP_FAIL;
        }

        // Only after a successful display, to keep the previous thumbnail on failure
        if (has_thumbnail) {
            unlink(CURRENT_JPG_PATH);
            if (rename(thumbnail_path, CURRENT_JPG_PATH) != 0) {
                ESP_LOGW(TAG, "Failed to save thumbnail");
                unlink(thumbnail_path);
                has_thumbnail = false;
            }
        }

        // Kept on an SD card, for a hotspot session to put back (#90)
        display_flow_drop_stale_current(display_path, has_thumbnail);
    } else {
        // /api/current_image tries the .jpg sibling first, then the published
        // name with its native content type
        display_publish_t pub = {.display_name = (format == IMAGE_FORMAT_JPG) ? CURRENT_JPG_PATH
                                                                              : CURRENT_PNG_PATH};

        esp_err_t err = display_flow_stream_file(image_path, format,
                                                 processing_settings_get_dithering_algorithm(),
                                                 &pub, !storage_has_persistent_storage());
        if (err != ESP_OK) {
            unlink(image_path);
            if (has_thumbnail)
                unlink(thumbnail_path);
            send_process_error(req, err);
            return ESP_FAIL;
        }

        // The device can't encode JPEG, so the original serves /api/current_image
        // unless a thumbnail was provided
        display_flow_retire_source(image_path, format, has_thumbnail);
        if (has_thumbnail) {
            unlink(CURRENT_JPG_PATH);
            if (rename(thumbnail_path, CURRENT_JPG_PATH) != 0) {
                ESP_LOGW(TAG, "Failed to save thumbnail");
                unlink(thumbnail_path);
            }
        }
    }

    // The picture isn't the image URL's: a 304 for its ETag must not keep this up
    config_manager_clear_image_etag();
    ha_notify_update();
    return send_display_success(req);
}

// Sends the error response on failure
static esp_err_t receive_raw_body(httpd_req_t *req, const char *dest_path)
{
    http_upload_error_t err;
    if (!http_upload_receive_raw(upload_recv, req, req->content_len, dest_path, &err)) {
        send_upload_error(req, &err);
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t display_image_direct_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    power_manager_reset_sleep_timer();

    if (refuse_while_busy(req, display_manager_is_busy())) {
        return ESP_OK;
    }

    char content_type[128] = {0};
    if (httpd_req_get_hdr_value_str(req, "Content-Type", content_type, sizeof(content_type)) !=
        ESP_OK) {
        strcpy(content_type, "image/jpeg");
    }

    if (strstr(content_type, "multipart/form-data") != NULL) {
        multipart_result_t result;
        esp_err_t err = parse_multipart_upload(req, FS_MOUNT_POINT, CURRENT_MULTIPART_UPLOAD_NAME,
                                               ".current_thumb.tmp", &result, false);
        if (err != ESP_OK) {
            return ESP_FAIL;
        }

        if (!result.has_image) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No image file in multipart upload");
            return ESP_FAIL;
        }

        image_format_t format = image_processor_detect_format(result.image_path);
        if (format == IMAGE_FORMAT_UNKNOWN) {
            unlink(result.image_path);
            if (result.has_thumbnail)
                unlink(result.thumbnail_path);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unsupported image format");
            return ESP_FAIL;
        }

        return display_received_image(req, result.image_path, format,
                                      result.has_thumbnail ? result.thumbnail_path : NULL);
    }

    // Falls back to the file magic when the content type is missing or generic
    image_format_t format = http_upload_format_from_content_type(content_type);

    if (receive_raw_body(req, CURRENT_UPLOAD_PATH) != ESP_OK) {
        return ESP_FAIL;
    }

    if (format == IMAGE_FORMAT_UNKNOWN) {
        format = image_processor_detect_format(CURRENT_UPLOAD_PATH);
        if (format == IMAGE_FORMAT_UNKNOWN) {
            ESP_LOGE(TAG, "Unsupported image format or format detection failed");
            unlink(CURRENT_UPLOAD_PATH);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unsupported image format");
            return ESP_FAIL;
        }
    }

    return display_received_image(req, CURRENT_UPLOAD_PATH, format, NULL);
}

static esp_err_t upload_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    power_manager_reset_sleep_timer();

    if (refuse_while_busy(req, false)) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Upload started, content length: %d", req->content_len);

    char album_name[128] = DEFAULT_ALBUM_NAME;
    char query[256];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        char album_param[128];
        if (httpd_query_key_value(query, "album", album_param, sizeof(album_param)) == ESP_OK) {
            http_upload_url_decode(album_name, album_param, sizeof(album_name));
        }
    }

    ESP_LOGI(TAG, "Uploading to album: %s", album_name);
    char album_path[256];

    if (album_manager_get_album_path(album_name, album_path, sizeof(album_path)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid album name");
        return ESP_FAIL;
    }
    struct stat st;
    if (stat(album_path, &st) != 0) {
        ESP_LOGI(TAG, "Creating album directory: %s", album_path);
        if (mkdir(album_path, 0755) != 0) {
            ESP_LOGE(TAG, "Failed to create directory: %s, errno: %d", album_path, errno);
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                "Failed to create album directory");
            return ESP_FAIL;
        }
    }

    multipart_result_t result;
    esp_err_t err =
        parse_multipart_upload(req, album_path, "temp_full.png", "temp_thumb.jpg", &result, true);
    if (err != ESP_OK) {
        return ESP_FAIL;
    }

    if (!result.has_image || !result.has_thumbnail) {
        if (result.has_image)
            unlink(result.image_path);
        if (result.has_thumbnail)
            unlink(result.thumbnail_path);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "Upload incomplete - expected image and thumbnail");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Upload complete, saving PNG directly");

    char filename_base[120];
    char file_ext[16];
    if (!http_upload_album_file_name(result.original_filename, filename_base, sizeof(filename_base),
                                     file_ext, sizeof(file_ext))) {
        unlink(result.image_path);
        unlink(result.thumbnail_path);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid file name");
        return ESP_FAIL;
    }

    char dest_filename[256];
    char jpg_filename[256];
    char final_dest_path[512];
    char final_thumb_path[512];

    // Overwrites an existing file of the same name
    snprintf(dest_filename, sizeof(dest_filename), "%s%s", filename_base, file_ext);
    snprintf(jpg_filename, sizeof(jpg_filename), "%s.jpg", filename_base);
    snprintf(final_dest_path, sizeof(final_dest_path), "%s/%s", album_path, dest_filename);
    snprintf(final_thumb_path, sizeof(final_thumb_path), "%s/%s", album_path, jpg_filename);

    unlink(final_dest_path);
    unlink(final_thumb_path);

    ESP_LOGI(TAG, "Saving image: %s -> %s", result.image_path, final_dest_path);
    if (rename(result.image_path, final_dest_path) != 0) {
        ESP_LOGE(TAG, "Failed to move image to album");
        unlink(result.image_path);
        unlink(result.thumbnail_path);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to save image");
        return ESP_FAIL;
    }

    if (rename(result.thumbnail_path, final_thumb_path) != 0) {
        ESP_LOGW(TAG, "Failed to move thumbnail");
        unlink(result.thumbnail_path);
    }

    ESP_LOGI(TAG, "Image saved successfully: %s (thumbnail: %s)", dest_filename, jpg_filename);

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    cJSON_AddStringToObject(response, "filepath", final_dest_path);

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    return ESP_OK;
}
static esp_err_t serve_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    char filename[128];
    size_t buf_len = sizeof(filename);

    if (httpd_req_get_url_query_str(req, filename, buf_len) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No filename specified");
        return ESP_FAIL;
    }

    // "album/filename"
    char param_value[128];
    if (httpd_query_key_value(filename, "filepath", param_value, sizeof(param_value)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing filepath parameter");
        return ESP_FAIL;
    }

    char decoded_filename[256];
    http_upload_url_decode(decoded_filename, param_value, sizeof(decoded_filename));

    if (!http_upload_path_is_safe(decoded_filename)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid filepath");
        return ESP_FAIL;
    }

    const char *content_type;
    FILE *fp = image_routes_open(IMAGE_DIRECTORY, decoded_filename, &content_type);

    if (!fp) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Image not found");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=3600");

    char buffer[1024];
    size_t read_bytes;
    while ((read_bytes = fread(buffer, 1, sizeof(buffer), fp)) > 0) {
        if (httpd_resp_send_chunk(req, buffer, read_bytes) != ESP_OK) {
            fclose(fp);
            return ESP_FAIL;
        }
    }

    fclose(fp);
    httpd_resp_send_chunk(req, NULL, 0);

    return ESP_OK;
}

static esp_err_t delete_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }

    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data received");
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    const char *filepath_error = NULL;
    const char *filepath_str = image_routes_request_filepath(root, &filepath_error);
    if (!filepath_str) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, filepath_error);
        return ESP_FAIL;
    }

    char filepath_copy[256];
    strncpy(filepath_copy, filepath_str, sizeof(filepath_copy) - 1);
    filepath_copy[sizeof(filepath_copy) - 1] = '\0';

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s", IMAGE_DIRECTORY, filepath_copy);

    char jpg_filename[256];
    image_routes_thumbnail_name(filepath_copy, jpg_filename, sizeof(jpg_filename));

    char jpg_path[512];
    snprintf(jpg_path, sizeof(jpg_path), "%s/%s", IMAGE_DIRECTORY, jpg_filename);

    cJSON_Delete(root);

    if (unlink(filepath) != 0) {
        ESP_LOGE(TAG, "Failed to delete file: %s", filepath);
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to delete file");
        return ESP_FAIL;
    }

    // The thumbnail may not exist
    unlink(jpg_path);

    ESP_LOGI(TAG, "Image deleted successfully: %s", filepath_copy);

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    return ESP_OK;
}

// POST /api/move {"filepath": "Album/a.png", "album": "Trip"}: the image and
// its thumbnail move to another album (#182)
static esp_err_t move_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }
    char buf[512];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data received");
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }
    const char *filepath_error = NULL;
    const char *filepath_str = image_routes_request_filepath(root, &filepath_error);
    const char *album = cJSON_GetStringValue(cJSON_GetObjectItem(root, "album"));
    if (!filepath_str || !album) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            filepath_str ? "Missing album" : filepath_error);
        return ESP_FAIL;
    }

    // Held through the move: a refresh may be reading the image
    if (display_manager_try_lock() != ESP_OK) {
        cJSON_Delete(root);
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "Display is currently updating, please wait");
        return ESP_FAIL;
    }
    char dest[256];
    image_move_status_t status =
        image_routes_move(IMAGE_DIRECTORY, filepath_str, album,
                          storage_get_type() == STORAGE_TYPE_SDCARD, dest, sizeof(dest));
    if (status == IMAGE_MOVE_OK) {
        char from[512], to[512];
        snprintf(from, sizeof(from), "%s/%s", IMAGE_DIRECTORY, filepath_str);
        snprintf(to, sizeof(to), "%s/%s", IMAGE_DIRECTORY, dest);
        display_manager_note_moved(from, to);
        ESP_LOGI(TAG, "Image moved: %s -> %s", filepath_str, dest);
    }
    display_manager_unlock();
    cJSON_Delete(root);

    switch (status) {
    case IMAGE_MOVE_OK:
        break;
    case IMAGE_MOVE_NOT_IMAGE:
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Not an album image");
        return ESP_FAIL;
    case IMAGE_MOVE_BAD_ALBUM:
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid album name");
        return ESP_FAIL;
    case IMAGE_MOVE_NO_IMAGE:
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Image not found");
        return ESP_FAIL;
    case IMAGE_MOVE_NO_ALBUM:
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Album not found");
        return ESP_FAIL;
    case IMAGE_MOVE_SAME_ALBUM:
    case IMAGE_MOVE_EXISTS:
        httpd_resp_set_status(req, "409 Conflict");
        httpd_resp_sendstr(req, status == IMAGE_MOVE_SAME_ALBUM
                                    ? "The image is already in that album"
                                    : "That album has an image of the same name");
        return ESP_FAIL;
    default:
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to move image");
        return ESP_FAIL;
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    cJSON_AddStringToObject(response, "filepath", dest);
    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t display_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    power_manager_reset_sleep_timer();

    if (refuse_while_busy(req, display_manager_is_busy())) {
        return ESP_OK;
    }

    char buf[256];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data received");
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    const char *filepath_error = NULL;
    const char *filepath_str = image_routes_request_filepath(root, &filepath_error);
    if (!filepath_str) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, filepath_error);
        return ESP_FAIL;
    }

    char filepath[512];
    snprintf(filepath, sizeof(filepath), "%s/%s", IMAGE_DIRECTORY, filepath_str);

    esp_err_t err = display_manager_show_image(filepath);

    cJSON_Delete(root);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to display image");
        return ESP_FAIL;
    }
    config_manager_clear_image_etag();

    ha_notify_update();

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");

    esp_err_t send_err = httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    if (send_err != ESP_OK) {
        ESP_LOGW(TAG, "Failed to send response (connection likely closed): %d", send_err);
    }

    return ESP_OK;
}

static esp_err_t battery_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    cJSON *response = create_battery_json();
    if (response == NULL) {
        httpd_resp_set_status(req, HTTPD_500);
        httpd_resp_sendstr(req, "Failed to create battery JSON");
        return ESP_FAIL;
    }

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    return ESP_OK;
}

static esp_err_t sensor_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    cJSON *response = cJSON_CreateObject();
    if (response == NULL) {
        httpd_resp_set_status(req, HTTPD_500);
        httpd_resp_sendstr(req, "Failed to create JSON response");
        return ESP_FAIL;
    }

    float temperature, humidity;
    bool has_temp = (board_hal_get_temperature(&temperature) == ESP_OK);
    bool has_hum = (board_hal_get_humidity(&humidity) == ESP_OK);

    if (has_temp && has_hum) {
        cJSON_AddNumberToObject(response, "temperature", temperature);
        cJSON_AddNumberToObject(response, "humidity", humidity);
        cJSON_AddStringToObject(response, "status", "ok");
    } else {
        cJSON_AddNullToObject(response, "temperature");
        cJSON_AddNullToObject(response, "humidity");
        cJSON_AddStringToObject(response, "status", "read_error");
    }

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    return ESP_OK;
}

static void delayed_sleep_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1000));

    ESP_LOGI(TAG, "Delayed sleep task: entering sleep now");
    power_manager_enter_sleep();

    vTaskDelete(NULL);
}

static esp_err_t sleep_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    cJSON_AddStringToObject(response, "message", "Entering sleep mode");

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    // Sleep after the response has gone out
    xTaskCreate(delayed_sleep_task, "delayed_sleep", POWER_MANAGER_SLEEP_TASK_STACK, NULL, 5, NULL);

    return ESP_OK;
}

static esp_err_t format_storage_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    storage_type_t storage_type = storage_get_type();
    if (storage_type != STORAGE_TYPE_LITTLEFS && storage_type != STORAGE_TYPE_SDCARD) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                            "Format requires a persistent storage (SD card or flash)");
        return ESP_FAIL;
    }

    esp_err_t ret = storage_format();
    cJSON *response = cJSON_CreateObject();

    if (ret == ESP_OK) {
        cJSON_AddStringToObject(response, "status", "success");
        cJSON_AddStringToObject(response, "message", "Storage formatted successfully");
    } else {
        cJSON_AddStringToObject(response, "status", "error");
        cJSON_AddStringToObject(response, "message", "Failed to format storage");
    }

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    return ret == ESP_OK ? ESP_OK : ESP_FAIL;
}

static esp_err_t rotate_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "Manual rotation triggered via API");

    power_manager_reset_sleep_timer();

    // A refresh under way is waited for, an update isn't
    if (refuse_while_busy(req, false)) {
        return ESP_OK;
    }

    esp_err_t rotated = trigger_image_rotation(ROTATION_TRIGGER_API);
    if (rotated == ESP_OK) {
        // Clears the backoff a failed timer-wake fetch armed. A failure adds
        // nothing the wake hasn't recorded already.
        power_manager_record_network_wake(true);
    }
    ha_notify_update();

    cJSON *response = cJSON_CreateObject();
    if (rotated == ESP_OK) {
        cJSON_AddStringToObject(response, "status", "success");
        cJSON_AddStringToObject(response, "message", "Image rotation triggered");
    } else {
        // A failed fetch keeps the current picture; tell the caller nothing changed,
        // with the reason the fetch left in last_fetch_error.
        const char *why = utils_get_last_fetch_error();
        httpd_resp_set_status(req, "502 Bad Gateway");
        cJSON_AddStringToObject(response, "status", "error");
        cJSON_AddStringToObject(response, "message",
                                why && why[0] ? why : "Failed to fetch image from URL");
    }

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);

    // An error here would only close a keep-alive client's session.
    return ESP_OK;
}

static esp_err_t current_image_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    const char *content_type = NULL;
    FILE *fp = display_flow_open_current(&content_type);
    if (!fp) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No image currently displayed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Serving current image (%s)", content_type);

    httpd_resp_set_type(req, content_type);
    httpd_resp_set_hdr(req, "Cache-Control", "public, max-age=30");

    char buffer[1024];
    size_t read_bytes;
    while ((read_bytes = fread(buffer, 1, sizeof(buffer), fp)) > 0) {
        if (httpd_resp_send_chunk(req, buffer, read_bytes) != ESP_OK) {
            fclose(fp);
            return ESP_FAIL;
        }
    }

    fclose(fp);
    httpd_resp_send_chunk(req, NULL, 0);

    return ESP_OK;
}

static esp_err_t debug_log_download_handler(httpd_req_t *req)
{
    const char *paths[] = {debug_log_old_path(), debug_log_current_path()};

    struct stat st;
    bool any = false;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
        if (stat(paths[i], &st) == 0) {
            any = true;
        }
    }
    if (!any) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "No debug logs available");
        return ESP_FAIL;
    }

    // Sending hundreds of KB takes the internal RAM the download's TLS needs
    if (refuse_while_busy(req, false)) {
        return ESP_OK;
    }

    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"debug.log\"");

    // Keep the writer task from rotating the files mid-stream.
    debug_log_lock();
    esp_err_t ret = ESP_OK;
    for (size_t i = 0; i < sizeof(paths) / sizeof(paths[0]) && ret == ESP_OK; i++) {
        FILE *fp = fopen(paths[i], "r");
        if (!fp) {
            continue;
        }
        char buffer[1024];
        size_t read_bytes;
        while ((read_bytes = fread(buffer, 1, sizeof(buffer), fp)) > 0) {
            if (httpd_resp_send_chunk(req, buffer, read_bytes) != ESP_OK) {
                ret = ESP_FAIL;
                break;
            }
        }
        fclose(fp);
    }
    debug_log_unlock();

    if (ret != ESP_OK) {
        return ESP_FAIL;
    }
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t debug_log_clear_handler(httpd_req_t *req)
{
    debug_log_clear();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"success\"}");
    return ESP_OK;
}

static esp_err_t crash_clear_handler(httpd_req_t *req)
{
    if (crash_log_clear() != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"success\"}");
    return ESP_OK;
}

// The pinned servers: ca_cert_servers lists them, ca_cert_server (older
// clients) is the first; with `url`, whether that URL's server is the pinned
static void add_pin_fields(cJSON *root, const char *url)
{
    char(*servers)[IMAGE_URL_MAX_LEN] = malloc(sizeof(*servers) * PIN_STORE_MAX);
    int n = servers ? config_manager_get_ca_cert_servers(servers, PIN_STORE_MAX) : 0;
    bool covered = url && config_manager_ca_cert_covers(url);
    cJSON_AddBoolToObject(root, "ca_cert_set", url ? covered : n > 0);
    cJSON_AddStringToObject(root, "ca_cert_server",
                            url     ? (covered ? url : "")
                            : n > 0 ? servers[0]
                                    : "");
    cJSON *list = cJSON_AddArrayToObject(root, "ca_cert_servers");
    for (int i = 0; list && i < n; i++) {
        cJSON_AddItemToArray(list, cJSON_CreateString(servers[i]));
    }
    free(servers);
}

// A config change that brings in servers puts the pin back if it fails: the
// two take turns, so this trust isn't undone by one running at the time
static bool trust_url(const char *url, char *err, size_t err_len)
{
    config_manager_lock_writes();
    bool ok = cert_pin_fetch_and_store(url, err, err_len) == ESP_OK;
    config_manager_unlock_writes();
    return ok;
}

// Re-runs the trust decision for a schedule's URL ({"url": ...}, else the
// first URL schedule's). Saving an unchanged URL does nothing, so this is the
// way to accept a self-signed server's new certificate.
static esp_err_t trust_certificate_handler(httpd_req_t *req)
{
    cJSON *resp = cJSON_CreateObject();
    char wanted[IMAGE_URL_MAX_LEN] = "";
    const char *body_err = NULL;
    char body[IMAGE_URL_MAX_LEN + 64];
    if (req->content_len >= sizeof(body)) {
        body_err = "Request body too large";
    } else if (req->content_len > 0) {
        // The body may come in pieces
        size_t got = 0;
        while (got < req->content_len) {
            int r = httpd_req_recv(req, body + got, req->content_len - got);
            if (r == HTTPD_SOCK_ERR_TIMEOUT) {
                continue;
            }
            if (r <= 0) {
                break;
            }
            got += r;
        }
        body[got] = '\0';
        cJSON *json = got == req->content_len ? cJSON_Parse(body) : NULL;
        cJSON *u = cJSON_GetObjectItem(json, "url");
        if (!cJSON_IsObject(json) || (u && !cJSON_IsString(u))) {
            body_err = "Invalid JSON";
        } else if (u) {
            snprintf(wanted, sizeof(wanted), "%s", u->valuestring);
        }
        cJSON_Delete(json);
    }
    // Only a URL the owner configured: the pin is trust on first use
    char url[IMAGE_URL_MAX_LEN] = "";
    schedule_t *scheds = malloc(sizeof(*scheds) * MAX_CRON_RULES);
    int sched_n = scheds ? config_manager_copy_schedules(scheds) : 0;
    for (int i = 0; i < sched_n && url[0] == '\0'; i++) {
        if (wanted[0] != '\0' ? strcmp(scheds[i].url, wanted) == 0
                              : scheds[i].source == RULE_SOURCE_URL && scheds[i].url[0] != '\0') {
            snprintf(url, sizeof(url), "%s", scheds[i].url);
        }
    }
    free(scheds);
    char err[256];
    bool ok = false;
    if (body_err) {
        cJSON_AddStringToObject(resp, "message", body_err);
    } else if (wanted[0] != '\0' && url[0] == '\0') {
        cJSON_AddStringToObject(resp, "message", "No schedule has that URL");
    } else if (strncmp(url, "https://", 8) != 0) {
        cJSON_AddStringToObject(resp, "message", "Image URL is not an HTTPS URL");
    } else if (!trust_url(url, err, sizeof(err))) {
        cJSON_AddStringToObject(resp, "message", err);
    } else {
        ok = true;
        add_pin_fields(resp, url);
        utils_set_last_fetch_error(NULL);
    }
    cJSON_AddStringToObject(resp, "status", ok ? "success" : "error");
    char *json = cJSON_PrintUnformatted(resp);
    cJSON_Delete(resp);
    httpd_resp_set_type(req, "application/json");
    if (!ok) {
        httpd_resp_set_status(req, "400 Bad Request");
    }
    httpd_resp_sendstr(req, json);
    free(json);
    return ok ? ESP_OK : ESP_FAIL;
}

static esp_err_t config_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    if (req->method == HTTP_GET) {
        cJSON *root = cJSON_CreateObject();
        // General
        const char *device_name = config_manager_get_device_name();
        cJSON_AddStringToObject(root, "device_name", device_name ? device_name : "PhotoFrame");
        // device_id is reported by /api/system-info.

        cJSON_AddStringToObject(
            root, "display_orientation",
            config_manager_get_display_orientation() == DISPLAY_ORIENTATION_LANDSCAPE ? "landscape"
                                                                                      : "portrait");
        cJSON_AddNumberToObject(root, "display_rotation_deg",
                                config_manager_get_display_rotation_deg());

        const char *timezone = config_manager_get_timezone();
        cJSON_AddStringToObject(root, "timezone", timezone ? timezone : "UTC0");

        // Network
        const char *wifi_ssid = config_manager_get_wifi_ssid();
        cJSON_AddStringToObject(root, "wifi_ssid", wifi_ssid ? wifi_ssid : "");
        cJSON_AddStringToObject(root, "wifi_mode",
                                wifi_mode_name(config_manager_get_wifi_op_mode()));

        cJSON_AddStringToObject(root, "ip_mode",
                                config_manager_get_ip_mode() == IP_MODE_STATIC ? "static" : "dhcp");
        cJSON_AddStringToObject(root, "static_ip", config_manager_get_static_ip());
        cJSON_AddStringToObject(root, "static_netmask", config_manager_get_static_netmask());
        cJSON_AddStringToObject(root, "static_gateway", config_manager_get_static_gateway());
        cJSON_AddStringToObject(root, "dns_server", config_manager_get_dns_server());

        const char *ntp_server = config_manager_get_ntp_server();
        cJSON_AddStringToObject(root, "ntp_server", ntp_server ? ntp_server : DEFAULT_NTP_SERVER);

        // Never return the password that guards this very endpoint, only
        // whether one is set. (The access token is server-issued and rotatable.)
        const char *http_password = config_manager_get_http_password();
        cJSON_AddBoolToObject(root, "http_auth_enabled", http_password && http_password[0] != '\0');

        // Home Assistant
        const char *ha_url = config_manager_get_ha_url();
        cJSON_AddStringToObject(root, "ha_url", ha_url ? ha_url : "");
        char status_url[STATUS_URL_MAX_LEN];
        config_manager_copy_status_url(status_url);
        cJSON_AddStringToObject(root, "status_url", status_url);

        // Auto Rotate
        cJSON_AddBoolToObject(root, "auto_rotate", config_manager_get_auto_rotate());
        cJSON *cron_arr = cJSON_CreateArray();
        int cron_count = config_manager_get_cron_rule_count();
        for (int i = 0; i < cron_count; i++) {
            const char *rule = config_manager_get_cron_rule(i);
            if (rule) {
                cJSON_AddItemToArray(cron_arr, cJSON_CreateString(rule));
            }
        }
        cJSON_AddItemToObject(root, "rotate_cron", cron_arr);
        // Every source setting is the schedule's (#180); a copy, as a config
        // push on the rotation task may replace them meanwhile
        schedule_t *scheds = malloc(sizeof(*scheds) * MAX_CRON_RULES);
        if (scheds) {
            int sched_n = config_manager_copy_schedules(scheds);
            cJSON_AddItemToObject(root, "rotate_schedules",
                                  schedules_to_json(scheds, sched_n, true));
            free(scheds);
        }
        // The first schedule's, for clients that don't know rotate_schedules
        cJSON_AddStringToObject(
            root, "rotation_mode",
            config_manager_get_rotation_mode() == ROTATION_MODE_URL ? "url" : "storage");
        cJSON_AddStringToObject(root, "sd_rotation_mode",
                                config_manager_get_sd_rotation_mode() == SD_ROTATION_SEQUENTIAL
                                    ? "sequential"
                                    : "random");
        cJSON_AddStringToObject(root, "image_url", config_manager_get_image_url());

        add_pin_fields(root, NULL);

        cJSON_AddStringToObject(root, "access_token", config_manager_get_access_token());
        cJSON_AddStringToObject(root, "http_header_key", config_manager_get_http_header_key());
        cJSON_AddStringToObject(root, "http_header_value", config_manager_get_http_header_value());

        cJSON_AddBoolToObject(root, "save_downloaded_images",
                              config_manager_get_save_downloaded_images());

        const char *fetch_error = utils_get_last_fetch_error();
        if (fetch_error && strlen(fetch_error) > 0) {
            cJSON_AddStringToObject(root, "last_fetch_error", fetch_error);
        }

        // Power
        cJSON_AddBoolToObject(root, "deep_sleep_enabled", config_manager_get_deep_sleep_enabled());
        size_t pin_count;
        const int *gpios = config_manager_bt_wake_pins(&pin_count);
        if (pin_count) {
            bt_wake_config_t bt = config_manager_get_bt_wake();
#ifdef BOARD_HAL_BT_WAKE_BUILTIN
            cJSON_AddBoolToObject(root, "bt_wake_builtin", true);
#endif
            cJSON_AddBoolToObject(root, "bt_wake_enabled", bt.enabled);
            cJSON_AddNumberToObject(root, "bt_wake_gpio", bt.gpio);
#ifndef BOARD_HAL_BT_WAKE_BUILTIN
            // Which module is wired is the owner's choice; the frame can't tell
            cJSON_AddStringToObject(root, "bt_wake_mode", bt.on_connect ? "link" : "pulse");
#endif
            cJSON_AddStringToObject(root, "bt_wake_mac", bt.mac);
            cJSON_AddItemToObject(root, "bt_wake_pins", cJSON_CreateIntArray(gpios, pin_count));
        }
        cJSON_AddBoolToObject(root, "low_battery_indicator",
                              config_manager_get_low_battery_indicator());
        cJSON_AddNumberToObject(root, "low_battery_threshold",
                                config_manager_get_low_battery_threshold());

        // AI API Keys
        const char *openai_key = config_manager_get_openai_api_key();
        const char *google_key = config_manager_get_google_api_key();
        cJSON_AddStringToObject(root, "openai_api_key", openai_key ? openai_key : "");
        cJSON_AddStringToObject(root, "google_api_key", google_key ? google_key : "");

        // Firmware updates. The channel and its offer are returned by /api/ota/status.
        cJSON_AddBoolToObject(root, "auto_update", config_manager_get_auto_update());

        // Debugging
        cJSON_AddBoolToObject(root, "debug_log_enabled", config_manager_get_debug_log_enabled());

        char *json_str = cJSON_Print(root);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(root);

        return ESP_OK;
    } else if (req->method == HTTP_POST || req->method == HTTP_PATCH) {
        size_t buf_size = req->content_len + 1;
        // Seven schedules with every setting
        if (buf_size > 16384) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request body too large");
            return ESP_FAIL;
        }
        char *buf = malloc(buf_size);
        if (!buf) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
            return ESP_FAIL;
        }

        int received = 0;
        while (received < req->content_len) {
            int ret = httpd_req_recv(req, buf + received, req->content_len - received);
            if (ret <= 0) {
                free(buf);
                httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to receive data");
                return ESP_FAIL;
            }
            received += ret;
        }
        buf[received] = '\0';

        // Never log the body: it carries secrets, and the debug log is persisted
        // and served back over /api/debug/log.
        ESP_LOGD(TAG, "Config %s request (%d bytes)", req->method == HTTP_PATCH ? "PATCH" : "POST",
                 received);

        cJSON *root = cJSON_Parse(buf);
        free(buf);
        if (!root) {
            ESP_LOGW(TAG, "Config request rejected: invalid JSON");
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
            return ESP_FAIL;
        }

        esp_err_t apply_result = apply_config_from_json(root, false);
        cJSON_Delete(root);

        if (apply_result != ESP_OK) {
            cJSON *error_response = cJSON_CreateObject();
            cJSON_AddStringToObject(error_response, "status", "error");

            const char *config_err = utils_consume_config_error();
            const char *cert_err = utils_consume_cert_pin_error();
            ESP_LOGW(TAG, "Config apply failed (config_err='%s', cert_err='%s')", config_err,
                     cert_err);
            if (config_err && config_err[0] != '\0') {
                cJSON_AddStringToObject(error_response, "message", config_err);
            } else if (cert_err && cert_err[0] != '\0') {
                char msg[384];
                snprintf(msg, sizeof(msg), "Failed to pin TLS certificate for image URL: %s",
                         cert_err);
                cJSON_AddStringToObject(error_response, "message", msg);
            } else {
                cJSON_AddStringToObject(
                    error_response, "message",
                    "Failed to connect to WiFi network. Please check SSID and password.");
            }

            char *json_str = cJSON_Print(error_response);
            httpd_resp_set_type(req, "application/json");
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_sendstr(req, json_str);

            free(json_str);
            cJSON_Delete(error_response);
            return ESP_FAIL;
        }

        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "status", "success");

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(response);

        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}
static esp_err_t albums_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System not ready");
        return ESP_OK;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }

    if (req->method == HTTP_GET) {
        char **albums = NULL;
        int count = 0;
        if (album_manager_list_albums(&albums, &count) != ESP_OK) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to list albums");
            return ESP_FAIL;
        }

        cJSON *response = cJSON_CreateArray();
        for (int i = 0; i < count; i++) {
            cJSON *album_obj = cJSON_CreateObject();
            cJSON_AddStringToObject(album_obj, "name", albums[i]);
            cJSON_AddBoolToObject(album_obj, "enabled", album_manager_is_album_enabled(albums[i]));
            cJSON_AddItemToArray(response, album_obj);
        }
        album_manager_free_album_list(albums, count);

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);
        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    } else if (req->method == HTTP_POST) {
        char buf[256];
        int ret = httpd_req_recv(req, buf, MIN(req->content_len, sizeof(buf) - 1));
        if (ret <= 0) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to read request");
            return ESP_FAIL;
        }
        buf[ret] = '\0';

        cJSON *root = cJSON_Parse(buf);
        if (!root) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
            return ESP_FAIL;
        }

        cJSON *name_json = cJSON_GetObjectItem(root, "name");
        if (!name_json || !cJSON_IsString(name_json)) {
            cJSON_Delete(root);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album name");
            return ESP_FAIL;
        }

        const char *album_name = name_json->valuestring;
        esp_err_t err = album_manager_create_album(album_name);
        cJSON_Delete(root);

        if (err == ESP_ERR_INVALID_ARG) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid album name");
            return ESP_FAIL;
        }
        if (err != ESP_OK) {
            httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to create album");
            return ESP_FAIL;
        }

        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "status", "success");
        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);
        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

static esp_err_t album_delete_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System not ready");
        return ESP_OK;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }

    // A query parameter, since httpd has no path parameters
    char query[256];
    char album_name[128];

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album name");
        return ESP_FAIL;
    }

    if (httpd_query_key_value(query, "name", album_name, sizeof(album_name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album name parameter");
        return ESP_FAIL;
    }

    char decoded_album_name[128];
    http_upload_url_decode(decoded_album_name, album_name, sizeof(decoded_album_name));

    esp_err_t err = album_manager_delete_album(decoded_album_name);
    if (err == ESP_ERR_INVALID_ARG) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid album name");
        return ESP_FAIL;
    }
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to delete album");
        return ESP_FAIL;
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t album_enabled_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System not ready");
        return ESP_OK;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }

    char query[256];
    char album_name[128];

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album name");
        return ESP_FAIL;
    }

    if (httpd_query_key_value(query, "name", album_name, sizeof(album_name)) != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album name parameter");
        return ESP_FAIL;
    }

    char decoded_album_name[128];
    http_upload_url_decode(decoded_album_name, album_name, sizeof(decoded_album_name));

    char buf[256];
    int ret = httpd_req_recv(req, buf, MIN(req->content_len, sizeof(buf) - 1));
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to read request");
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    cJSON *root = cJSON_Parse(buf);
    if (!root) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
        return ESP_FAIL;
    }

    cJSON *enabled_json = cJSON_GetObjectItem(root, "enabled");

    if (!enabled_json || !cJSON_IsBool(enabled_json)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing enabled field");
        return ESP_FAIL;
    }

    bool enabled = cJSON_IsTrue(enabled_json);

    esp_err_t err = album_manager_set_album_enabled(decoded_album_name, enabled);
    cJSON_Delete(root);

    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to update album");
        return ESP_FAIL;
    }

    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", "success");
    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t album_images_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System not ready");
        return ESP_OK;
    }
    if (!storage_has_persistent_storage()) {
        httpd_resp_send_err(req, HTTPD_404_NOT_FOUND, "Storage not found");
        return ESP_FAIL;
    }

    char query[256];
    char album_name[128] = "";

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) == ESP_OK) {
        httpd_query_key_value(query, "album", album_name, sizeof(album_name));
    }

    if (strlen(album_name) == 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing album parameter");
        return ESP_FAIL;
    }

    char decoded_album_name[128];
    http_upload_url_decode(decoded_album_name, album_name, sizeof(decoded_album_name));

    char album_path[256];
    if (album_manager_get_album_path(decoded_album_name, album_path, sizeof(album_path)) !=
        ESP_OK) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid album");
        return ESP_FAIL;
    }

    // FAT on the SD card matches thumbnails case-insensitively; LittleFS and
    // memfs do not
    image_listing_status_t listing_status;
    cJSON *response = image_routes_album_listing(
        album_path, decoded_album_name, storage_get_type() == STORAGE_TYPE_SDCARD, &listing_status);
    if (!response) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                            listing_status == IMAGE_LISTING_NO_DIRECTORY
                                ? "Failed to open album directory"
                                : "Out of memory");
        return ESP_FAIL;
    }

    // About a third of the bytes of the formatted output
    char *json_str = cJSON_PrintUnformatted(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static void add_last_crash(cJSON *response)
{
    crash_record_t rec;
    if (!crash_log_load(&rec)) {
        cJSON_AddNullToObject(response, "last_crash");
        return;
    }
    cJSON *crash = cJSON_AddObjectToObject(response, "last_crash");
    char buf[CRASH_RECORD_LINE_MAX];
    crash_record_format(&rec, BOARD_HAL_NAME, buf, sizeof(buf));
    cJSON_AddStringToObject(crash, "summary", buf);
    cJSON_AddStringToObject(crash, "reason", rec.reason);
    cJSON_AddStringToObject(crash, "task", rec.task);
    snprintf(buf, sizeof(buf), "0x%08x", (unsigned) rec.pc);
    cJSON_AddStringToObject(crash, "pc", buf);
    cJSON *bt = cJSON_AddArrayToObject(crash, "backtrace");
    for (unsigned i = 0; i < rec.bt_depth && i < CRASH_RECORD_BT_MAX; i++) {
        snprintf(buf, sizeof(buf), "0x%08x", (unsigned) rec.bt[i]);
        cJSON_AddItemToArray(bt, cJSON_CreateString(buf));
    }
    cJSON_AddBoolToObject(crash, "backtrace_corrupted", rec.bt_corrupted);
    if (rec.firmware[0]) {
        cJSON_AddStringToObject(crash, "firmware", rec.firmware);
    } else {
        cJSON_AddNullToObject(crash, "firmware");
    }
    if (rec.elf_sha[0]) {
        cJSON_AddStringToObject(crash, "elf_sha256", rec.elf_sha);
    } else {
        cJSON_AddNullToObject(crash, "elf_sha256");
    }
    if (rec.found_at > 0) {
        cJSON_AddNumberToObject(crash, "time", (double) rec.found_at);
    } else {
        cJSON_AddNullToObject(crash, "time");
    }
    cJSON_AddNumberToObject(crash, "dump_size", rec.dump_size);
}

static esp_err_t system_info_handler(httpd_req_t *req)
{
    const esp_app_desc_t *app_desc = esp_app_get_description();
    cJSON *response = cJSON_CreateObject();

    cJSON_AddStringToObject(response, "device_name", config_manager_get_device_name());
    cJSON_AddStringToObject(response, "device_id", get_device_id());
    // Home Assistant trusts the frame's notifications only from the addresses
    // reported here; it may notify over IPv4 or any IPv6 address
    char ip[16];
    if (wifi_manager_get_ip(ip, sizeof(ip)) == ESP_OK && ip[0] != '\0') {
        cJSON_AddStringToObject(response, "ip", ip);
    }
    esp_netif_t *sta = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_ip6_addr_t ip6[LWIP_IPV6_NUM_ADDRESSES];
    int ip6_count = sta ? esp_netif_get_all_ip6(sta, ip6) : 0;
    if (ip6_count > 0) {
        cJSON *list = cJSON_AddArrayToObject(response, "ip6");
        for (int i = 0; list && i < ip6_count; i++) {
            char addr[48];
            snprintf(addr, sizeof(addr), IPV6STR, IPV62STR(ip6[i]));
            cJSON_AddItemToArray(list, cJSON_CreateString(addr));
        }
    }
    cJSON_AddNumberToObject(response, "width", BOARD_HAL_DISPLAY_WIDTH);
    cJSON_AddNumberToObject(response, "height", BOARD_HAL_DISPLAY_HEIGHT);
    cJSON_AddStringToObject(response, "board_name", BOARD_HAL_NAME);
    cJSON_AddStringToObject(response, "display_type", BOARD_HAL_DISPLAY_TYPE);
    cJSON_AddStringToObject(response, "image_accept", FRAME_IMAGE_ACCEPT);
#if FRAME_TAILSCALE
    cJSON_AddBoolToObject(response, "tailscale_supported", true);
#endif
    panel_store_add_json(response);
    cJSON_AddStringToObject(response, "wakeup_key_name", BOARD_HAL_WAKEUP_KEY_NAME);
#ifdef BOARD_HAL_BT_WAKE_FIXED
    char bt_name[12];
    wake_policy_radio_name(bt_name, get_setup_ap_ssid(), false);
    const char *bt_mac = board_hal_get_bt_wake_mac();
    bt_wake_info_add(response, true, false, bt_mac[0] ? bt_mac : NULL, bt_name);
#elif defined(BOARD_HAL_BT_WAKE_PINS)
    const bt_wake_config_t bt = config_manager_get_bt_wake();
    bt_wake_info_add(response, bt.enabled, bt.on_connect, bt.mac, NULL);
#endif

    storage_type_t storage_type = storage_get_type();
    bool sdcard_inserted = (storage_type == STORAGE_TYPE_SDCARD);
    bool has_flash_storage = (storage_type == STORAGE_TYPE_LITTLEFS);
    uint64_t storage_total = 0;
    uint64_t storage_used = 0;

    uint64_t storage_free = 0;
    if (storage_get_space(&storage_total, &storage_free)) {
        storage_used = storage_total - storage_free;
    }

#ifdef CONFIG_HAS_SDCARD
    cJSON_AddBoolToObject(response, "has_sdcard", true);
#else
    cJSON_AddBoolToObject(response, "has_sdcard", false);
#endif
    cJSON_AddBoolToObject(response, "sdcard_inserted", sdcard_inserted);
    cJSON_AddBoolToObject(response, "has_flash_storage", has_flash_storage);

    cJSON_AddNumberToObject(response, "storage_total", storage_total);
    cJSON_AddNumberToObject(response, "storage_used", storage_used);

    cJSON_AddStringToObject(response, "version", app_desc->version);
    cJSON_AddStringToObject(response, "project_name", app_desc->project_name);
    cJSON_AddStringToObject(response, "compile_time", app_desc->time);
    cJSON_AddStringToObject(response, "compile_date", app_desc->date);
    cJSON_AddStringToObject(response, "idf_version", app_desc->idf_ver);
    cJSON_AddStringToObject(response, "reset_reason", reset_reason_name(esp_reset_reason()));
    // Internal RAM apart from PSRAM: Wi-Fi, esp_timer and task stacks need it,
    // and the total hides it running out (#186)
    const uint32_t internal = MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT;
    cJSON_AddNumberToObject(response, "heap_internal_free", heap_caps_get_free_size(internal));
    cJSON_AddNumberToObject(response, "heap_internal_largest",
                            heap_caps_get_largest_free_block(internal));
    cJSON_AddNumberToObject(response, "heap_internal_min_free",
                            heap_caps_get_minimum_free_size(internal));
    cJSON_AddNumberToObject(response, "heap_psram_free",
                            heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    heap_failure_t last = heap_watch_last();
    cJSON_AddNumberToObject(response, "heap_alloc_failures", last.failures);
    if (last.failures) {
        cJSON_AddNumberToObject(response, "heap_last_failed_bytes", last.bytes);
        cJSON_AddNumberToObject(response, "heap_last_failed_caps", last.caps);
    }
    add_last_crash(response);

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t ota_status_handler(httpd_req_t *req)
{
    ota_status_t status;
    ota_get_status(&status);

    cJSON *response = cJSON_CreateObject();

    const char *state_str = "idle";
    switch (status.state) {
    case OTA_STATE_IDLE:
        state_str = "idle";
        break;
    case OTA_STATE_CHECKING:
        state_str = "checking";
        break;
    case OTA_STATE_UPDATE_AVAILABLE:
        state_str = "update_available";
        break;
    case OTA_STATE_DOWNLOADING:
        state_str = "downloading";
        break;
    case OTA_STATE_INSTALLING:
        state_str = "installing";
        break;
    case OTA_STATE_SUCCESS:
        state_str = "success";
        break;
    case OTA_STATE_ERROR:
        state_str = "error";
        break;
    }

    cJSON_AddStringToObject(response, "state", state_str);
    cJSON_AddStringToObject(response, "current_version", status.current_version);
    cJSON_AddStringToObject(response, "latest_version", status.latest_version);
    cJSON_AddStringToObject(response, "device_id", get_device_id());
    cJSON_AddStringToObject(response, "channel", status.dev_channel ? "dev" : "stable");
    cJSON_AddNumberToObject(response, "progress_percent", status.progress_percent);
    if (status.rolled_back_version[0] != '\0') {
        cJSON_AddStringToObject(response, "rolled_back_version", status.rolled_back_version);
    }
    if (status.other_rolled_back_version[0]) {
        cJSON_AddStringToObject(response, "other_rolled_back_version",
                                status.other_rolled_back_version);
    }

    if (status.error_message[0] != '\0') {
        cJSON_AddStringToObject(response, "error_message", status.error_message);
    }
    char auto_error[128];
    if (config_manager_get_auto_update() &&
        ota_attempt_last_error(auto_error, sizeof(auto_error))) {
        cJSON_AddStringToObject(response, "auto_update_error", auto_error);
    }

    char *json_str = cJSON_Print(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);

    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t ota_check_handler(httpd_req_t *req)
{
    if (req->method == HTTP_POST) {
        bool update_available = false;
        esp_err_t err = ota_check_for_update(&update_available, 30);

        cJSON *response = cJSON_CreateObject();
        if (err == ESP_OK) {
            cJSON_AddBoolToObject(response, "update_available", update_available);
            cJSON_AddStringToObject(response, "status", "success");
        } else {
            cJSON_AddStringToObject(response, "status", "error");
            cJSON_AddStringToObject(response, "message", "Failed to check for updates");
        }

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

// POST /api/ota/upload: the body is esp32-photoframe-<board>.bin, for a frame
// that can't reach GitHub (#181)
static esp_err_t ota_upload_handler(httpd_req_t *req)
{
    const char *message = NULL;
    esp_err_t err = ota_install_upload(upload_recv, req, req->content_len, &message);

    if (err != ESP_OK) {
        // Read what's left, so the browser gets the answer instead of a reset
        char sink[512];
        int ret, idle_timeouts = 0;
        while ((ret = httpd_req_recv(req, sink, sizeof(sink))) > 0 ||
               (ret == HTTPD_SOCK_ERR_TIMEOUT && ++idle_timeouts < UPLOAD_MAX_IDLE_TIMEOUTS)) {
        }
        httpd_resp_set_status(req, err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NOT_FINISHED
                                       ? "409 Conflict"
                                   : err == ESP_ERR_INVALID_ARG || err == ESP_ERR_INVALID_SIZE ||
                                           err == ESP_ERR_OTA_VALIDATE_FAILED
                                       ? "400 Bad Request"
                                       : "500 Internal Server Error");
    }
    cJSON *response = cJSON_CreateObject();
    cJSON_AddStringToObject(response, "status", err == ESP_OK ? "success" : "error");
    cJSON_AddStringToObject(response, "message",
                            err == ESP_OK ? "Firmware installed, restarting" : message);
    char *json_str = cJSON_PrintUnformatted(response);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json_str);
    free(json_str);
    cJSON_Delete(response);
    return ESP_OK;
}

static esp_err_t ota_update_handler(httpd_req_t *req)
{
    if (req->method == HTTP_POST) {
        char channel[8], version[32];
        bool has_channel = get_header(req, "X-OTA-Channel", channel, sizeof(channel));
        bool has_version = get_header(req, "X-OTA-Version", version, sizeof(version));
        esp_err_t err =
            ota_start_update(has_channel ? channel : NULL, has_version ? version : NULL);

        cJSON *response = cJSON_CreateObject();
        if (err == ESP_OK) {
            cJSON_AddStringToObject(response, "status", "success");
            cJSON_AddStringToObject(response, "message", "OTA update started");
        } else if (err == ESP_ERR_NOT_FINISHED) {
            cJSON_AddStringToObject(response, "status", "error");
            cJSON_AddStringToObject(response, "message", kOnTrialMessage);
        } else if (err == ESP_ERR_INVALID_STATE) {
            cJSON_AddStringToObject(response, "status", "error");
            cJSON_AddStringToObject(
                response, "message",
                "No matching update available or update in progress. Check again.");
        } else {
            cJSON_AddStringToObject(response, "status", "error");
            cJSON_AddStringToObject(response, "message", "Failed to start OTA update");
        }

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

static esp_err_t keep_alive_handler(httpd_req_t *req)
{
    if (!system_ready) {
        httpd_resp_set_status(req, HTTPD_503);
        httpd_resp_sendstr(req, "System is still initializing");
        return ESP_FAIL;
    }

    // Keep the device awake while the webapp is in use
    power_manager_reset_sleep_timer();

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"ok\"}");

    return ESP_OK;
}

static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(1000));  // let the response go out
    ESP_LOGI(TAG, "Restarting device...");
    esp_restart();
}

static char *recv_settings_body(httpd_req_t *req);

// Choose the panel on a board that takes more than one; restarts to apply it
static esp_err_t panel_handler(httpd_req_t *req)
{
    char *body = recv_settings_body(req);
    if (!body) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    const cJSON *item = root ? cJSON_GetObjectItem(root, "panel") : NULL;
    if (!cJSON_IsString(item)) {
        cJSON_Delete(root);
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing panel");
        return ESP_FAIL;
    }

    const epaper_panel_t *current = epaper_get_panel();
    bool restart = !current || strcmp(current->id, item->valuestring) != 0;
    esp_err_t err = panel_store_save(item->valuestring);
    cJSON_Delete(root);
    if (err == ESP_ERR_NOT_FOUND) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown panel");
        return ESP_FAIL;
    }
    if (err != ESP_OK) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, restart ? "{\"status\":\"success\",\"restart\":true}"
                                    : "{\"status\":\"success\",\"restart\":false}");
    if (restart) {
        xTaskCreate(restart_task, "restart_task", 2048, NULL, 5, NULL);
    }
    return ESP_OK;
}

static void send_json_error(httpd_req_t *req, const char *status, const char *message)
{
    cJSON *body = cJSON_CreateObject();
    cJSON_AddStringToObject(body, "error", message);
    char *json = cJSON_PrintUnformatted(body);
    cJSON_Delete(body);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json ? json : "{}");
    free(json);
}

typedef struct {
    httpd_req_t *req;
    char hotspot_pass[SETUP_AP_PASSWORD_LEN + 1];
} wifi_mode_reply_t;

// The switch's reply, sent before the mode is saved (wifi_store_switch_mode)
static bool send_wifi_mode_reply(void *ctx)
{
    wifi_mode_reply_t *r = ctx;
    cJSON *reply = cJSON_CreateObject();
    cJSON_AddStringToObject(reply, "status", "success");
    cJSON_AddBoolToObject(reply, "restart", true);
    if (r->hotspot_pass[0]) {
        cJSON_AddStringToObject(reply, "ssid", get_setup_ap_ssid());
        cJSON_AddStringToObject(reply, "password", r->hotspot_pass);
    }
    char *json = cJSON_PrintUnformatted(reply);
    cJSON_Delete(reply);
    if (!json) {
        // Without the password the owner couldn't join the hotspot
        httpd_resp_send_500(r->req);
        return false;
    }
    httpd_resp_set_type(r->req, "application/json");
    esp_err_t err = httpd_resp_sendstr(r->req, json);
    free(json);
    return err == ESP_OK;
}

// Switch between the owner's network and the standalone hotspot (#90), then
// restart. {"mode":"hotspot"}, or {"mode":"sta","ssid":...,"password":...}: the
// network is test-joined with the hotspot kept up; nothing changes on failure.
static esp_err_t wifi_mode_handler(httpd_req_t *req)
{
    char *body = recv_settings_body(req);
    if (!body) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    wifi_op_mode_t mode;
    const cJSON *mode_item = root ? cJSON_GetObjectItem(root, "mode") : NULL;
    if (!cJSON_IsString(mode_item) || !wifi_mode_parse(mode_item->valuestring, &mode)) {
        cJSON_Delete(root);
        send_json_error(req, "400 Bad Request", "mode must be \"sta\" or \"hotspot\"");
        return ESP_OK;
    }

    wifi_op_mode_t current = config_manager_get_wifi_op_mode();
    if (mode == current) {
        cJSON_Delete(root);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"status\":\"success\",\"restart\":false}");
        return ESP_OK;
    }

    if (mode == WIFI_OP_MODE_STA) {
        const cJSON *ssid = cJSON_GetObjectItem(root, "ssid");
        const cJSON *password = cJSON_GetObjectItem(root, "password");
        const char *pass = NULL;
        if (cJSON_IsString(ssid)) {
            pass = wifi_mode_sta_password(
                ssid->valuestring, cJSON_IsString(password) ? password->valuestring : NULL,
                config_manager_get_wifi_ssid(), config_manager_get_wifi_password());
        }
        if (!pass || ssid->valuestring[0] == '\0' ||
            strlen(ssid->valuestring) >= WIFI_SSID_MAX_LEN || strlen(pass) >= WIFI_PASS_MAX_LEN) {
            cJSON_Delete(root);
            send_json_error(req, "400 Bad Request", "A WiFi network name is required");
            return ESP_OK;
        }
        // pass may be the saved one, which saving overwrites
        char pass_copy[WIFI_PASS_MAX_LEN];
        strlcpy(pass_copy, pass, sizeof(pass_copy));
        pass = pass_copy;
        if (!wifi_provisioning_test_sta(ssid->valuestring, pass)) {
            cJSON_Delete(root);
            send_json_error(req, "400 Bad Request",
                            "Could not join that network. Check the name and password. "
                            "Use a " WIFI_STATION_BANDS " network.");
            return ESP_OK;
        }
        esp_err_t err = wifi_manager_save_credentials(ssid->valuestring, pass);
        cJSON_Delete(root);
        if (err != ESP_OK) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
    } else {
        cJSON_Delete(root);
    }

    wifi_mode_reply_t reply = {.req = req};
    if (mode == WIFI_OP_MODE_HOTSPOT) {
        // A fresh password (a kept one may be known to another phone); drawn
        // now, as esp_random() is truly random only with the radio on. Returned
        // for the UI to show, and shown as a join QR on the first hotspot start.
        wifi_mode_make_password(reply.hotspot_pass, SETUP_AP_PASSWORD_LEN, esp_random);
    }
    if (wifi_store_switch_mode(mode, reply.hotspot_pass, send_wifi_mode_reply, &reply)) {
        xTaskCreate(restart_task, "restart_task", 2048, NULL, 5, NULL);
    }
    return ESP_OK;
}

static esp_err_t factory_reset_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "Factory reset requested");

    ESP_LOGI(TAG, "Erasing NVS flash...");
    esp_err_t ret = nvs_flash_erase();
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to erase NVS: %s", esp_err_to_name(ret));
        httpd_resp_set_type(req, "application/json");
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_sendstr(req, "{\"status\":\"error\",\"message\":\"Failed to erase NVS\"}");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "NVS erased successfully");
    // The panel is hardware, not a setting
    panel_store_keep_after_erase();

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req,
                       "{\"status\":\"success\",\"message\":\"Factory reset initiated. Device "
                       "will restart.\"}");

    xTaskCreate(restart_task, "restart_task", 2048, NULL, 5, NULL);

    return ESP_OK;
}

static esp_err_t display_calibration_handler(httpd_req_t *req)
{
    if (refuse_while_busy(req, false)) {
        return ESP_OK;
    }

    ESP_LOGI(TAG, "Displaying calibration pattern on e-paper");

    esp_err_t ret = display_manager_show_calibration();

    if (ret == ESP_OK) {
        config_manager_clear_image_etag();
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(
            req, "{\"status\":\"success\",\"message\":\"Calibration pattern displayed\"}");
        return ESP_OK;
    } else {
        httpd_resp_set_status(req, "500 Internal Server Error");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(
            req, "{\"status\":\"error\",\"message\":\"Failed to display calibration pattern\"}");
        return ESP_FAIL;
    }
}

// Read a small JSON settings body, capped (a large Content-Length could exhaust
// the heap) and read until complete, as it may span several TCP segments.
// Returns it for heap_caps_free(), or NULL after sending the error response.
#define SETTINGS_BODY_MAX_LEN 8192

static char *recv_settings_body(httpd_req_t *req)
{
    size_t len = req->content_len;
    if (len == 0 || len > SETTINGS_BODY_MAX_LEN) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Request body missing or too large");
        return NULL;
    }
    // PSRAM when the board has it; internal RAM otherwise (8 KB at most)
    char *buf = heap_caps_malloc_prefer(len + 1, 2, MALLOC_CAP_SPIRAM, MALLOC_CAP_DEFAULT);
    if (!buf) {
        httpd_resp_send_500(req);
        return NULL;
    }
    size_t received = 0;
    while (received < len) {
        int ret = httpd_req_recv(req, buf + received, len - received);
        if (ret <= 0) {
            heap_caps_free(buf);
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Failed to receive data");
            return NULL;
        }
        received += (size_t) ret;
    }
    buf[received] = '\0';
    return buf;
}

#if FRAME_TAILSCALE
static esp_err_t tailscale_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    if (req->method == HTTP_GET) {
        tailscale_status_t status = tailscale_status();
        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "state", status.state);
        cJSON_AddBoolToObject(root, "can_forget", status.can_forget);
        if (status.ip[0]) {
            cJSON_AddStringToObject(root, "ip", status.ip);
        }
        if (status.login_url[0]) {
            cJSON_AddStringToObject(root, "login_url", status.login_url);
        }
        char *json = cJSON_PrintUnformatted(root);
        cJSON_Delete(root);
        if (!json) {
            return httpd_resp_send_500(req);
        }
        esp_err_t err = httpd_resp_sendstr(req, json);
        free(json);
        return err;
    }

    char *body = recv_settings_body(req);
    if (!body) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    const char *action = cJSON_GetStringValue(cJSON_GetObjectItem(root, "action"));
    ota_status_t ota;
    ota_get_status(&ota);
    if (ota.state == OTA_STATE_DOWNLOADING || ota.state == OTA_STATE_INSTALLING ||
        ota.state == OTA_STATE_SUCCESS) {
        cJSON_Delete(root);
        send_json_error(req, "409 Conflict", "Firmware install in progress");
        return ESP_OK;
    }
    esp_err_t err = action ? tailscale_change(action) : ESP_ERR_INVALID_ARG;
    cJSON_Delete(root);
    if (err == ESP_ERR_INVALID_ARG) {
        send_json_error(req, "400 Bad Request", "Expected enable, disable or forget");
    } else if (err == ESP_ERR_INVALID_STATE) {
        send_json_error(req, "409 Conflict", "Check the WiFi mode and identity");
    } else if (err != ESP_OK) {
        send_json_error(req, "500 Internal Server Error", "Could not save Tailscale settings");
    } else {
        httpd_resp_sendstr(req, "{\"restart\":true}");
        // Serialize the reboot with HTTP writes, especially a pending identity erase.
        restart_task(NULL);
    }
    return ESP_OK;
}
#endif

// Keep firmware channel changes out of remote photo configuration payloads.
static esp_err_t ota_channel_handler(httpd_req_t *req)
{
    char *body = recv_settings_body(req);
    if (!body) {
        return ESP_FAIL;
    }
    bool dev;
    bool valid = ota_parse_channel(body, req->content_len, &dev);
    free(body);
    if (!valid) {
        send_json_error(req, "400 Bad Request", "channel must be stable or dev");
        return ESP_OK;
    }
    esp_err_t err = ota_set_channel(dev);
    if (err == ESP_ERR_INVALID_STATE) {
        send_json_error(req, "409 Conflict", "Firmware check or install in progress");
    } else if (err != ESP_OK) {
        send_json_error(req, "500 Internal Server Error", "Could not save release channel");
    } else {
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"status\":\"success\"}");
    }
    return ESP_OK;
}

static esp_err_t processing_settings_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        processing_settings_t settings;
        if (processing_settings_load(&settings) != ESP_OK) {
            processing_settings_get_defaults(&settings);
        }

        char *json_str = processing_settings_to_json(&settings);
        if (!json_str) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);
        free(json_str);
        return ESP_OK;

    } else if (req->method == HTTP_POST) {
        char *buf = recv_settings_body(req);
        if (!buf) {
            return ESP_FAIL;
        }

        cJSON *json = cJSON_Parse(buf);
        heap_caps_free(buf);

        if (!json) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
            return ESP_FAIL;
        }

        processing_settings_t settings;
        processing_settings_get_defaults(&settings);
        processing_settings_from_json(json, &settings);
        cJSON_Delete(json);

        // Stamped under the write lock: a server payload asked for before then
        // sees the stamp moved and is dropped
        config_manager_lock_writes();
        esp_err_t err = processing_settings_save(&settings);
        if (err == ESP_OK) {
            config_manager_touch_config();
        }
        config_manager_unlock_writes();
        if (err != ESP_OK) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"success\":true}");
        return ESP_OK;

    } else if (req->method == HTTP_DELETE) {
        processing_settings_t settings;
        processing_settings_get_defaults(&settings);

        // Stamped under the write lock: a server payload asked for before then
        // sees the stamp moved and is dropped
        config_manager_lock_writes();
        esp_err_t err = processing_settings_save(&settings);
        if (err == ESP_OK) {
            config_manager_touch_config();
        }
        config_manager_unlock_writes();
        if (err != ESP_OK) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        // The shared serializer, so the response can't drift from the saved fields
        char *json_str = processing_settings_to_json(&settings);
        if (!json_str) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);
        free(json_str);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

static esp_err_t time_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        time_t now;
        struct tm timeinfo;
        time(&now);
        localtime_r(&now, &timeinfo);

        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &timeinfo);

        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "time", time_str);
        cJSON_AddNumberToObject(response, "timestamp", (double) now);
        cJSON_AddStringToObject(response, "timezone", config_manager_get_timezone());

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

static esp_err_t time_sync_handler(httpd_req_t *req)
{
    if (req->method == HTTP_POST) {
        ESP_LOGI(TAG, "Manual NTP sync requested");

        esp_err_t err = periodic_tasks_force_run(SNTP_TASK_NAME);
        if (err != ESP_OK) {
            cJSON *response = cJSON_CreateObject();
            cJSON_AddStringToObject(response, "status", "error");
            cJSON_AddStringToObject(response, "message", "Failed to trigger NTP sync");

            char *json_str = cJSON_Print(response);
            httpd_resp_set_type(req, "application/json");
            httpd_resp_sendstr(req, json_str);

            free(json_str);
            cJSON_Delete(response);
            return ESP_OK;
        }

        periodic_tasks_check_and_run();

        time_t now;
        struct tm timeinfo;
        time(&now);
        localtime_r(&now, &timeinfo);

        char time_str[64];
        strftime(time_str, sizeof(time_str), "%Y-%m-%d %H:%M:%S", &timeinfo);

        cJSON *response = cJSON_CreateObject();
        cJSON_AddStringToObject(response, "status", "success");
        cJSON_AddStringToObject(response, "time", time_str);
        cJSON_AddNumberToObject(response, "timestamp", (double) now);
        cJSON_AddStringToObject(response, "timezone", config_manager_get_timezone());

        char *json_str = cJSON_Print(response);
        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);

        free(json_str);
        cJSON_Delete(response);
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

// Set the clock from the browser: {"timestamp": seconds since the epoch}. Only
// a hotspot frame takes it; one on a network keeps its time server (#90).
static esp_err_t time_set_handler(httpd_req_t *req)
{
    char *body = recv_settings_body(req);
    if (!body) {
        return ESP_FAIL;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    const cJSON *item = root ? cJSON_GetObjectItem(root, "timestamp") : NULL;
    time_t timestamp = cJSON_IsNumber(item) ? (time_t) item->valuedouble : 0;
    cJSON_Delete(root);

    if (!wifi_mode_clock_settable(config_manager_get_wifi_op_mode(), timestamp)) {
        send_json_error(req, "409 Conflict",
                        "The clock is set from the browser only in hotspot mode, to a time after "
                        "2024");
        return ESP_OK;
    }

    struct timeval tv = {.tv_sec = timestamp, .tv_usec = 0};
    settimeofday(&tv, NULL);
    // An always-on frame's next rotation was timed by the old clock
    power_manager_reset_rotate_timer();
    ESP_LOGI(TAG, "Clock set from the browser: epoch %lld", (long long) timestamp);
    if (board_hal_rtc_is_available() && board_hal_rtc_set_time(timestamp) == ESP_OK) {
        nvs_handle_t nvs_handle;
        if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
            nvs_set_u8(nvs_handle, NVS_RTC_UTC_KEY, 1);
            nvs_commit(nvs_handle);
            nvs_close(nvs_handle);
        }
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, "{\"status\":\"success\"}");
    return ESP_OK;
}

static esp_err_t color_palette_handler(httpd_req_t *req)
{
    if (req->method == HTTP_GET) {
        color_palette_t palette;
        if (color_palette_load(&palette) != ESP_OK) {
            color_palette_get_defaults(&palette);
        }

        char *json_str = color_palette_to_json(&palette);
        if (!json_str) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, json_str);
        free(json_str);
        return ESP_OK;

    } else if (req->method == HTTP_POST) {
        char *buf = recv_settings_body(req);
        if (!buf) {
            return ESP_FAIL;
        }

        cJSON *json = cJSON_Parse(buf);
        heap_caps_free(buf);

        if (!json) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid JSON");
            return ESP_FAIL;
        }

        color_palette_t palette;
        color_palette_get_defaults(&palette);
        color_palette_from_json(json, &palette);
        cJSON_Delete(json);

        // Stamped under the write lock: a server payload asked for before then
        // sees the stamp moved and is dropped
        config_manager_lock_writes();
        esp_err_t err = color_palette_save(&palette);
        if (err == ESP_OK) {
            config_manager_touch_config();
        }
        config_manager_unlock_writes();
        if (err != ESP_OK) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        image_processor_reload_palette();

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"success\":true}");
        return ESP_OK;
    } else if (req->method == HTTP_DELETE) {
        color_palette_t palette;
        color_palette_get_defaults(&palette);

        // Stamped under the write lock: a server payload asked for before then
        // sees the stamp moved and is dropped
        config_manager_lock_writes();
        esp_err_t err = color_palette_save(&palette);
        if (err == ESP_OK) {
            config_manager_touch_config();
        }
        config_manager_unlock_writes();
        if (err != ESP_OK) {
            httpd_resp_send_500(req);
            return ESP_FAIL;
        }

        image_processor_reload_palette();

        httpd_resp_set_type(req, "application/json");
        httpd_resp_sendstr(req, "{\"success\":true}");
        return ESP_OK;
    }

    httpd_resp_send_err(req, HTTPD_405_METHOD_NOT_ALLOWED, "Method not allowed");
    return ESP_FAIL;
}

esp_err_t http_server_init(void)
{
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    // Up to 54 registered (57 with the captive portal); one past the limit fails at
    // boot with only a log line, so leave room
    config.max_uri_handlers = 64;
    config.stack_size = 12288;
    config.max_open_sockets = 10;  // bounds memory use
    config.lru_purge_enable = true;

    if (httpd_start(&server, &config) == ESP_OK) {
        register_uri("/", HTTP_GET, index_handler);

        register_uri("/assets/index.css", HTTP_GET, index_css_handler);

        register_uri("/assets/index.js", HTTP_GET, index_js_handler);

        register_uri("/assets/index2.js", HTTP_GET, index2_js_handler);

        register_uri("/assets/exif-reader.js", HTTP_GET, exif_reader_js_handler);

        register_uri("/assets/browser.js", HTTP_GET, browser_js_handler);

        register_uri("/assets/__vite-browser-external.js", HTTP_GET,
                     vite_browser_external_js_handler);

        register_uri("/icon.svg", HTTP_GET, icon_handler);

        register_uri("/measurement_sample.jpg", HTTP_GET, measurement_sample_handler);

        register_uri("/api/rotate", HTTP_POST, rotate_handler);

        register_uri("/api/current_image", HTTP_GET, current_image_handler);

        register_uri("/api/config", HTTP_GET, config_handler);

        register_uri("/api/config", HTTP_POST, config_handler);

        register_uri("/api/trust-certificate", HTTP_POST, trust_certificate_handler);

        register_uri("/api/config", HTTP_PATCH, config_handler);

        register_uri("/api/debug/log", HTTP_GET, debug_log_download_handler);

        register_uri("/api/debug/log", HTTP_DELETE, debug_log_clear_handler);

        register_uri("/api/crash/clear", HTTP_POST, crash_clear_handler);

        register_uri("/api/battery", HTTP_GET, battery_handler);

        register_uri("/api/sensor", HTTP_GET, sensor_handler);

        register_uri("/api/sleep", HTTP_POST, sleep_handler);

        register_uri("/api/system-info", HTTP_GET, system_info_handler);

        register_uri("/api/time", HTTP_GET, time_handler);
        register_uri("/api/time", HTTP_POST, time_set_handler);

        register_uri("/api/wifi/scan", HTTP_GET, wifi_provisioning_scan_handler);
        register_uri("/api/wifi/mode", HTTP_POST, wifi_mode_handler);

        register_uri("/api/time/sync", HTTP_POST, time_sync_handler);

        register_uri("/api/ota/status", HTTP_GET, ota_status_handler);
#if FRAME_TAILSCALE
        register_uri("/api/tailscale", HTTP_GET, tailscale_handler);
        register_uri("/api/tailscale", HTTP_PUT, tailscale_handler);
#endif
        register_uri("/api/ota/channel", HTTP_PUT, ota_channel_handler);

        register_uri("/api/ota/check", HTTP_POST, ota_check_handler);

        register_uri("/api/ota/update", HTTP_POST, ota_update_handler);

        register_uri("/api/ota/upload", HTTP_POST, ota_upload_handler);

        register_uri("/api/keep_alive", HTTP_POST, keep_alive_handler);

        register_uri("/api/format-storage", HTTP_POST, format_storage_handler);

        register_uri("/api/display-image", HTTP_POST, display_image_direct_handler);

        register_uri("/api/albums", HTTP_GET, albums_handler);

        register_uri("/api/albums", HTTP_POST, albums_handler);

        register_uri("/api/albums", HTTP_DELETE, album_delete_handler);

        register_uri("/api/albums/enabled", HTTP_PUT, album_enabled_handler);

        register_uri("/api/images", HTTP_GET, album_images_handler);

        register_uri("/api/upload", HTTP_POST, upload_image_handler);

        register_uri("/api/display", HTTP_POST, display_image_handler);

        register_uri("/api/delete", HTTP_POST, delete_image_handler);
        register_uri("/api/move", HTTP_POST, move_image_handler);

        register_uri("/api/image", HTTP_GET, serve_image_handler);

        register_uri("/api/settings/processing", HTTP_GET, processing_settings_handler);

        register_uri("/api/settings/processing", HTTP_POST, processing_settings_handler);

        register_uri("/api/settings/processing", HTTP_DELETE, processing_settings_handler);

        register_uri("/api/settings/palette", HTTP_GET, color_palette_handler);

        register_uri("/api/settings/palette", HTTP_POST, color_palette_handler);

        register_uri("/api/settings/palette", HTTP_DELETE, color_palette_handler);

        register_uri("/api/factory-reset", HTTP_POST, factory_reset_handler);
        register_uri("/api/panel", HTTP_POST, panel_handler);

        register_uri("/api/calibration/display", HTTP_POST, display_calibration_handler);

        // Outside the auth gate and Host check: the OS probes name the phone
        // maker's host, and the answer only points at this page.
        if (config_manager_get_wifi_op_mode() == WIFI_OP_MODE_HOTSPOT) {
            wifi_provisioning_register_captive_portal(server, "/");
        }

        ESP_LOGI(TAG, "HTTP server started");
        return ESP_OK;
    }

    ESP_LOGE(TAG, "Failed to start HTTP server");
    return ESP_FAIL;
}

esp_err_t http_server_stop(void)
{
    if (server) {
        httpd_stop(server);
        server = NULL;
        ESP_LOGI(TAG, "HTTP server stopped");
    }
    return ESP_OK;
}

void http_server_set_ready(void)
{
    system_ready = true;
    ESP_LOGI(TAG, "System marked as ready for HTTP requests");
}
