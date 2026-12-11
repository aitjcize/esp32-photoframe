#include "wifi_provisioning.h"

#include <string.h>

#include "cJSON.h"
#include "config.h"
#include "config_manager.h"
#include "dns_server.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_random.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/ip4_addr.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "power_manager.h"
#include "request_guard.h"
#include "utils.h"
#include "wifi_manager.h"

static const char *TAG = "wifi_prov";
static httpd_handle_t provisioning_server = NULL;

// Structure to pass credentials to test task
typedef struct {
    char ssid[WIFI_SSID_MAX_LEN];
    char password[WIFI_PASS_MAX_LEN];
} wifi_test_params_t;

// Webapp assets - same as http_server.c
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

static esp_err_t provision_keep_alive_handler(httpd_req_t *req)
{
    power_manager_reset_sleep_timer();
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, "{\"status\":\"ok\"}", HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t provision_index_handler(httpd_req_t *req)
{
    // If accessing root, redirect to /provision
    if (strcmp(req->uri, "/") == 0) {
        httpd_resp_set_status(req, "302 Found");
        httpd_resp_set_hdr(req, "Location", "/provision");
        httpd_resp_send(req, NULL, 0);
        return ESP_OK;
    }

    const size_t index_html_size = (index_html_end - index_html_start);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_html_start, index_html_size);
    return ESP_OK;
}

static esp_err_t provision_css_handler(httpd_req_t *req)
{
    const size_t index_css_size = (index_css_end - index_css_start);
    httpd_resp_set_type(req, "text/css");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_css_start, index_css_size);
    return ESP_OK;
}

static esp_err_t provision_js_handler(httpd_req_t *req)
{
    const size_t index_js_size = (index_js_end - index_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index_js_start, index_js_size);
    return ESP_OK;
}

static esp_err_t provision_js2_handler(httpd_req_t *req)
{
    const size_t index2_js_size = (index2_js_end - index2_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) index2_js_start, index2_js_size);
    return ESP_OK;
}

static esp_err_t provision_exif_js_handler(httpd_req_t *req)
{
    const size_t exif_reader_js_size = (exif_reader_js_end - exif_reader_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) exif_reader_js_start, exif_reader_js_size);
    return ESP_OK;
}

static esp_err_t provision_browser_js_handler(httpd_req_t *req)
{
    const size_t browser_js_size = (browser_js_end - browser_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) browser_js_start, browser_js_size);
    return ESP_OK;
}

static esp_err_t provision_vite_js_handler(httpd_req_t *req)
{
    const size_t vite_js_size = (vite_browser_external_js_end - vite_browser_external_js_start);
    httpd_resp_set_type(req, "application/javascript");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) vite_browser_external_js_start, vite_js_size);
    return ESP_OK;
}

static esp_err_t provision_icon_handler(httpd_req_t *req)
{
    const size_t icon_svg_size = (icon_svg_end - icon_svg_start);
    httpd_resp_set_type(req, "image/svg+xml");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_send(req, (const char *) icon_svg_start, icon_svg_size);
    return ESP_OK;
}

// A phone's connectivity check: answered with a page that sends it to the
// web UI (user_ctx, e.g. "/provision"), so the phone opens it on joining
static esp_err_t captive_portal_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "Captive portal detection request: %s", req->uri);

    char page[192];
    snprintf(page, sizeof(page),
             "<!DOCTYPE html><html><head>"
             "<meta http-equiv='refresh' content='0;url=http://192.168.4.1%s'>"
             "</head><body>Success</body></html>",
             (const char *) req->user_ctx);
    httpd_resp_set_type(req, "text/html");
    httpd_resp_sendstr(req, page);
    return ESP_OK;
}

void wifi_provisioning_register_captive_portal(httpd_handle_t server, const char *target)
{
    // iOS, Android and Windows connectivity checks
    static const char *const uris[] = {"/hotspot-detect.html", "/generate_204", "/connecttest.txt"};
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_uri_t u = {.uri = uris[i],
                         .method = HTTP_GET,
                         .handler = captive_portal_handler,
                         .user_ctx = (void *) target};
        httpd_register_uri_handler(server, &u);
    }
}

// Error handler for 404 - acts as catch-all
static esp_err_t captive_portal_error_handler(httpd_req_t *req, httpd_err_code_t err)
{
    ESP_LOGI(TAG, "404 catch-all request: %s", req->uri);

    // Redirect to /provision route
    const char *success_response =
        "<!DOCTYPE html><html><head>"
        "<meta http-equiv='refresh' content='0;url=http://192.168.4.1/provision'>"
        "</head><body>Redirecting...</body></html>";

    httpd_resp_set_type(req, "text/html");
    httpd_resp_set_status(req, "200 OK");
    httpd_resp_send(req, success_response, strlen(success_response));
    return ESP_OK;
}

static const char *auth_mode_str(wifi_auth_mode_t authmode)
{
    switch (authmode) {
    case WIFI_AUTH_OPEN:
        return "Open";
    case WIFI_AUTH_WEP:
        return "WEP";
    case WIFI_AUTH_WPA_PSK:
        return "WPA";
    case WIFI_AUTH_WPA2_PSK:
        return "WPA2";
    case WIFI_AUTH_WPA_WPA2_PSK:
        return "WPA/WPA2";
    case WIFI_AUTH_WPA3_PSK:
        return "WPA3";
    case WIFI_AUTH_WPA2_WPA3_PSK:
        return "WPA2/WPA3";
    default:
        return "Unknown";
    }
}

esp_err_t wifi_provisioning_scan_handler(httpd_req_t *req)
{
    ESP_LOGI(TAG, "WiFi scan requested");

#define MAX_SCAN_RESULTS 20
    wifi_ap_record_t *ap_records = malloc(sizeof(wifi_ap_record_t) * MAX_SCAN_RESULTS);
    if (!ap_records) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    int count = wifi_manager_scan(ap_records, MAX_SCAN_RESULTS);

    // Deduplicate by SSID, keeping strongest signal for each
    // Use in-place dedup: for each entry, check if SSID already seen earlier
    int unique_count = 0;
    for (int i = 0; i < count; i++) {
        // Skip hidden networks (empty SSID)
        if (ap_records[i].ssid[0] == '\0') {
            continue;
        }

        // Check if this SSID was already added
        bool duplicate = false;
        for (int j = 0; j < unique_count; j++) {
            if (strcmp((char *) ap_records[j].ssid, (char *) ap_records[i].ssid) == 0) {
                // Keep the one with stronger signal
                if (ap_records[i].rssi > ap_records[j].rssi) {
                    ap_records[j] = ap_records[i];
                }
                duplicate = true;
                break;
            }
        }
        if (!duplicate) {
            if (unique_count != i) {
                ap_records[unique_count] = ap_records[i];
            }
            unique_count++;
        }
    }

    // Sort by RSSI (strongest first) - simple bubble sort for small array
    for (int i = 0; i < unique_count - 1; i++) {
        for (int j = 0; j < unique_count - i - 1; j++) {
            if (ap_records[j].rssi < ap_records[j + 1].rssi) {
                wifi_ap_record_t temp = ap_records[j];
                ap_records[j] = ap_records[j + 1];
                ap_records[j + 1] = temp;
            }
        }
    }

    // [{"ssid":"...","rssi":-xx,"auth":"..."}, ...]. Built with cJSON: an SSID
    // is up to 32 arbitrary bytes from any nearby access point, and escaping
    // can double it or more
    cJSON *list = cJSON_CreateArray();
    for (int i = 0; list && i < unique_count; i++) {
        cJSON *ap = cJSON_CreateObject();
        if (!ap) {
            break;
        }
        cJSON_AddStringToObject(ap, "ssid", (const char *) ap_records[i].ssid);
        cJSON_AddNumberToObject(ap, "rssi", ap_records[i].rssi);
        cJSON_AddStringToObject(ap, "auth", auth_mode_str(ap_records[i].authmode));
        cJSON_AddItemToArray(list, ap);
    }
    free(ap_records);
    char *json = list ? cJSON_PrintUnformatted(list) : NULL;
    cJSON_Delete(list);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json);
    free(json);

    ESP_LOGI(TAG, "WiFi scan returned %d unique networks", unique_count);
    return ESP_OK;
}

// Extract one field from a URL-encoded form body ("key=value&..."), decoding
// '+' and %XX escapes. Returns true when the key is present (value may be
// empty). Unlike the positional parsing above, this is order-independent.
static bool get_form_field(const char *buf, const char *key, char *out, size_t out_len)
{
    size_t key_len = strlen(key);
    const char *p = buf;
    while ((p = strstr(p, key)) != NULL) {
        // Must be the start of a field: beginning of buffer or right after '&',
        // and followed by '='.
        if ((p == buf || p[-1] == '&') && p[key_len] == '=') {
            break;
        }
        p += key_len;
    }
    if (p == NULL) {
        return false;
    }

    const char *v = p + key_len + 1;
    size_t o = 0;
    while (*v != '\0' && *v != '&' && o < out_len - 1) {
        if (*v == '+') {
            out[o++] = ' ';
            v++;
        } else if (*v == '%' && v[1] != '\0' && v[2] != '\0') {
            char hex[3] = {v[1], v[2], 0};
            out[o++] = (char) strtol(hex, NULL, 16);
            v += 3;
        } else {
            out[o++] = *v++;
        }
    }
    out[o] = '\0';
    return true;
}

// What setup should start from when it is reopened (the wake key held): the
// frame's name and network settings, kept across it. The Wi-Fi password is
// not included.
static esp_err_t provision_info_handler(httpd_req_t *req)
{
    cJSON *info = cJSON_CreateObject();
    if (!info) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }
    const char *name = config_manager_get_device_name();
    cJSON_AddStringToObject(info, "device_name", name && name[0] ? name : DEFAULT_DEVICE_NAME);
    cJSON_AddStringToObject(info, "ip_mode",
                            config_manager_get_ip_mode() == IP_MODE_STATIC ? "static" : "dhcp");
    cJSON_AddStringToObject(info, "static_ip", config_manager_get_static_ip());
    cJSON_AddStringToObject(info, "static_netmask", config_manager_get_static_netmask());
    cJSON_AddStringToObject(info, "static_gateway", config_manager_get_static_gateway());
    cJSON_AddStringToObject(info, "dns_server", config_manager_get_dns_server());
    cJSON_AddStringToObject(info, "wifi_mode", wifi_mode_name(config_manager_get_wifi_op_mode()));
    char *json = cJSON_PrintUnformatted(info);
    cJSON_Delete(info);
    if (!json) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Out of memory");
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_sendstr(req, json);
    free(json);
    return ESP_OK;
}

bool wifi_provisioning_test_sta(const char *ssid, const char *password)
{
    ESP_LOGI(TAG, "Testing WiFi connection in APSTA mode...");

    // Switch to APSTA mode to test connection while keeping AP running
    esp_wifi_set_mode(WIFI_MODE_APSTA);

    // Configure STA with provided credentials
    wifi_config_t sta_config = {0};
    strncpy((char *) sta_config.sta.ssid, ssid, sizeof(sta_config.sta.ssid));
    strncpy((char *) sta_config.sta.password, password, sizeof(sta_config.sta.password) - 1);
    sta_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    sta_config.sta.pmf_cfg.capable = true;
    sta_config.sta.pmf_cfg.required = false;

    esp_wifi_set_config(WIFI_IF_STA, &sta_config);

    // Apply the just-saved IP configuration (static address or DHCP) so the
    // connection test exercises it (#43).
    wifi_manager_apply_ip_config();

    // Disconnect first if already connected
    esp_wifi_disconnect();

    // Wait a bit for disconnect to complete
    vTaskDelay(pdMS_TO_TICKS(100));

    // Try to connect, a fresh attempt: an earlier failed one would otherwise
    // fail this one at once
    wifi_manager_begin_attempt();
    esp_wifi_connect();

    // Wait for connection result (with timeout)
    EventBits_t bits =
        xEventGroupWaitBits(wifi_manager_get_event_group(), WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                            pdTRUE,               // Clear bits on exit
                            pdFALSE,              // Wait for either bit
                            pdMS_TO_TICKS(15000)  // 15 second timeout
        );

    if (!(bits & WIFI_CONNECTED_BIT)) {
        ESP_LOGW(TAG, "Failed to connect to WiFi network: %s", ssid);

        // Connection failed - switch back to AP-only mode
        esp_wifi_disconnect();
        esp_wifi_set_mode(WIFI_MODE_AP);
        return false;
    }
    return true;
}

// A header's value, false when absent or too long for the buffer
static bool get_header(httpd_req_t *req, const char *name, char *out, size_t size)
{
    size_t len = httpd_req_get_hdr_value_len(req, name);
    return len > 0 && len < size && httpd_req_get_hdr_value_str(req, name, out, size) == ESP_OK;
}

static esp_err_t provision_save_handler(httpd_req_t *req)
{
    // Only the setup page itself (same origin) or a client that isn't a
    // browser page (the app): a page elsewhere in a browser that has joined
    // the setup hotspot must not set the frame's WiFi. Host isn't checked --
    // the captive portal answers every name with this address.
    char origin[256], host[256];
    bool has_origin = get_header(req, "Origin", origin, sizeof(origin));
    bool has_host = get_header(req, "Host", host, sizeof(host));
    if ((has_origin || httpd_req_get_hdr_value_len(req, "Origin") > 0) &&
        !(has_origin && request_guard_origin_allowed(origin, has_host ? host : NULL))) {
        ESP_LOGW(TAG, "Refused a WiFi setup request from another site");
        httpd_resp_send_err(req, HTTPD_403_FORBIDDEN, "Cross-site request refused");
        return ESP_FAIL;
    }

    char buf[512];
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "No data received");
        return ESP_FAIL;
    }
    buf[ret] = '\0';

    char ssid[WIFI_SSID_MAX_LEN] = {0};
    char password[WIFI_PASS_MAX_LEN] = {0};
    char device_name[DEVICE_NAME_MAX_LEN] = {0};

    // Order-independent, URL-decoding field extraction. The previous
    // positional parser sliced deviceName from "&deviceName=" to the END of
    // the body, so any field appended after it (the #43 network settings) got
    // swallowed into the device name — and, via hostname sanitization, into
    // the mDNS name (e.g. "...-ipmode-dhcp.local").
    get_form_field(buf, "deviceName", device_name, sizeof(device_name));

    // Without a name, keep the current one: Wi-Fi setup reopened with the wake
    // key must not rename the frame (and so change its .local name). On a
    // first setup the current name is the default.
    if (strlen(device_name) == 0) {
        const char *current = config_manager_get_device_name();
        strncpy(device_name, current && current[0] ? current : DEFAULT_DEVICE_NAME,
                DEVICE_NAME_MAX_LEN - 1);
        device_name[DEVICE_NAME_MAX_LEN - 1] = '\0';
    }

    // The standalone hotspot (#90) joins no network: nothing to test. The
    // frame restarts into it (app_main's setup loop sees it provisioned).
    char mode_str[16] = {0};
    wifi_op_mode_t mode = WIFI_OP_MODE_STA;
    if (get_form_field(buf, "mode", mode_str, sizeof(mode_str)) &&
        !wifi_mode_parse(mode_str, &mode)) {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Unknown mode");
        return ESP_FAIL;
    }
    if (mode == WIFI_OP_MODE_HOTSPOT) {
        config_manager_set_device_name(device_name);
        // Keep this setup hotspot's password: same name, same password, so
        // the phone that just set the frame up rejoins after the restart
        config_manager_set_hotspot_password(get_setup_ap_password());
        config_manager_set_wifi_op_mode(WIFI_OP_MODE_HOTSPOT);
        ESP_LOGI(TAG, "Standalone hotspot chosen; device name: %s", device_name);
        const char *response =
            "<html><body><h1>Hotspot Mode Set!</h1>"
            "<p>Device will restart in 3 seconds...</p></body></html>";
        httpd_resp_send(req, response, strlen(response));
        return ESP_OK;
    }

    if (!get_form_field(buf, "ssid", ssid, sizeof(ssid)) || ssid[0] == '\0') {
        httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Missing SSID");
        return ESP_FAIL;
    }
    get_form_field(buf, "password", password, sizeof(password));

    // Optional network settings (#43): static IP + DNS override, for networks
    // without DHCP. Validated here and applied below so the connection test
    // runs with the exact configuration that will be saved. A save without
    // ipMode=static always resets to DHCP — re-provisioning is the recovery
    // path for a broken static config.
    char ip_mode_str[8] = {0};
    char field_ip[IP_ADDR_STR_MAX_LEN] = {0};
    char field_mask[IP_ADDR_STR_MAX_LEN] = {0};
    char field_gw[IP_ADDR_STR_MAX_LEN] = {0};
    char field_dns[IP_ADDR_STR_MAX_LEN] = {0};
    get_form_field(buf, "ipMode", ip_mode_str, sizeof(ip_mode_str));
    bool want_static = (strcmp(ip_mode_str, "static") == 0);
    if (want_static) {
        esp_ip4_addr_t parsed;
        if (!get_form_field(buf, "staticIp", field_ip, sizeof(field_ip)) ||
            esp_netif_str_to_ip4(field_ip, &parsed) != ESP_OK ||
            !get_form_field(buf, "staticNetmask", field_mask, sizeof(field_mask)) ||
            esp_netif_str_to_ip4(field_mask, &parsed) != ESP_OK ||
            !get_form_field(buf, "staticGateway", field_gw, sizeof(field_gw)) ||
            esp_netif_str_to_ip4(field_gw, &parsed) != ESP_OK) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST,
                                "Invalid static IP configuration (IP, netmask and gateway must be "
                                "valid IPv4 addresses)");
            return ESP_FAIL;
        }
    }
    if (get_form_field(buf, "dnsServer", field_dns, sizeof(field_dns)) && field_dns[0] != '\0') {
        esp_ip4_addr_t parsed;
        if (esp_netif_str_to_ip4(field_dns, &parsed) != ESP_OK) {
            httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "Invalid DNS server address");
            return ESP_FAIL;
        }
    }

    if (want_static) {
        config_manager_set_static_ip(field_ip);
        config_manager_set_static_netmask(field_mask);
        config_manager_set_static_gateway(field_gw);
        config_manager_set_ip_mode(IP_MODE_STATIC);
    } else {
        config_manager_set_ip_mode(IP_MODE_DHCP);
    }
    config_manager_set_dns_server(field_dns);

    ESP_LOGI(TAG, "Received WiFi credentials - SSID: %s", ssid);
    ESP_LOGI(TAG, "Device name: %s", device_name);

    if (!wifi_provisioning_test_sta(ssid, password)) {
        const char *error_response =
            "<html><body><h1>WiFi Connection Failed</h1>"
            "<p>Could not connect to the WiFi network. Please check your credentials and try "
            "again.</p>"
            "<p>Common issues:</p>"
            "<ul>"
            "<li>Incorrect password</li>"
            "<li>Wrong SSID (network name)</li>"
            "<li>Network is 5GHz (only 2.4GHz supported)</li>"
            "<li>Network is out of range</li>"
            "</ul>"
            "<p><a href='/'>Go Back</a></p></body></html>";
        httpd_resp_set_status(req, "400 Bad Request");
        httpd_resp_send(req, error_response, strlen(error_response));
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "WiFi connection successful! Saving credentials...");

    // Connection successful - save credentials
    esp_err_t err = wifi_manager_save_credentials(ssid, password);
    if (err != ESP_OK) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "Failed to save credentials");
        return ESP_FAIL;
    }

    // Save device name
    config_manager_set_device_name(device_name);
    ESP_LOGI(TAG, "Device name saved: %s", device_name);
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);

    const char *response =
        "<html><body><h1>WiFi Configured!</h1>"
        "<p>Successfully connected to your WiFi network.</p>"
        "<p>Device will restart in 3 seconds...</p></body></html>";
    httpd_resp_send(req, response, strlen(response));

    return ESP_OK;
}

esp_err_t wifi_provisioning_init(void)
{
    ESP_LOGI(TAG, "WiFi provisioning initialized");
    return ESP_OK;
}

typedef const char *(*ap_password_fn)(void);

// Bring up the WPA2 SoftAP on 192.168.4.1, its SSID from get_setup_ap_ssid()
// and its password from get_password(), called once the radio is on
static esp_err_t start_softap(ap_password_fn get_password)
{
    // Stop WiFi first
    esp_wifi_stop();

    // Set WiFi mode to AP
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_AP));

    // Configure WiFi AP with unique SSID
    const char *ap_ssid = get_setup_ap_ssid();

    // Started hidden first: esp_random() needs the radio on before a
    // password is drawn. Nothing can be set up in that moment either -- no
    // server is running yet.
    wifi_config_t wifi_config = {
        .ap = {.channel = 1,
               .password = "",
               .max_connection = 4,
               .authmode = WIFI_AUTH_OPEN,
               .ssid_hidden = 1},
    };
    strncpy((char *) wifi_config.ap.ssid, ap_ssid, sizeof(wifi_config.ap.ssid));
    wifi_config.ap.ssid_len = strlen(ap_ssid);

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    // Then secure it: a password shown only on the frame's screen, so a
    // look-alike hotspot nearby can't be the one that is sent the home WiFi
    // password
    const char *ap_password = get_password();
    strlcpy((char *) wifi_config.ap.password, ap_password, sizeof(wifi_config.ap.password));
    wifi_config.ap.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.ap.ssid_hidden = 0;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config));

    // Wait a bit for netif to be created
    vTaskDelay(pdMS_TO_TICKS(100));

    // Now get the AP network interface
    esp_netif_t *ap_netif = esp_netif_get_handle_from_ifkey("WIFI_AP_DEF");
    if (ap_netif == NULL) {
        ESP_LOGE(TAG, "Failed to get AP netif handle");
        return ESP_FAIL;
    }

    // Stop DHCP server first
    esp_netif_dhcps_stop(ap_netif);

    // Set static IP for the AP
    esp_netif_ip_info_t ip_info;
    IP4_ADDR(&ip_info.ip, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.gw, 192, 168, 4, 1);
    IP4_ADDR(&ip_info.netmask, 255, 255, 255, 0);
    ESP_ERROR_CHECK(esp_netif_set_ip_info(ap_netif, &ip_info));

    // Start DHCP server
    ESP_ERROR_CHECK(esp_netif_dhcps_start(ap_netif));

    ESP_LOGI(TAG, "WiFi AP started - SSID: %s", ap_ssid);
    ESP_LOGI(TAG, "AP IP address set to 192.168.4.1");
    return ESP_OK;
}

esp_err_t wifi_provisioning_start_ap(void)
{
    ESP_LOGI(TAG, "Starting WiFi AP for provisioning");

    esp_err_t err = start_softap(get_setup_ap_password);
    if (err != ESP_OK) {
        return err;
    }

    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.max_uri_handlers = 20;

    if (httpd_start(&provisioning_server, &config) == ESP_OK) {
        // Serve main webapp - Vue router will handle /provision route
        httpd_uri_t index_uri = {
            .uri = "/", .method = HTTP_GET, .handler = provision_index_handler, .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &index_uri);

        httpd_uri_t provision_uri = {.uri = "/provision",
                                     .method = HTTP_GET,
                                     .handler = provision_index_handler,
                                     .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &provision_uri);

        // Webapp assets
        httpd_uri_t css_uri = {.uri = "/assets/index.css",
                               .method = HTTP_GET,
                               .handler = provision_css_handler,
                               .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &css_uri);

        httpd_uri_t js_uri = {.uri = "/assets/index.js",
                              .method = HTTP_GET,
                              .handler = provision_js_handler,
                              .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &js_uri);

        httpd_uri_t js2_uri = {.uri = "/assets/index2.js",
                               .method = HTTP_GET,
                               .handler = provision_js2_handler,
                               .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &js2_uri);

        httpd_uri_t exif_uri = {.uri = "/assets/exif-reader.js",
                                .method = HTTP_GET,
                                .handler = provision_exif_js_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &exif_uri);

        httpd_uri_t browser_uri = {.uri = "/assets/browser.js",
                                   .method = HTTP_GET,
                                   .handler = provision_browser_js_handler,
                                   .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &browser_uri);

        httpd_uri_t vite_uri = {.uri = "/assets/__vite-browser-external.js",
                                .method = HTTP_GET,
                                .handler = provision_vite_js_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &vite_uri);

        httpd_uri_t icon_uri = {.uri = "/icon.svg",
                                .method = HTTP_GET,
                                .handler = provision_icon_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &icon_uri);

        // Save credentials handler
        httpd_uri_t save_uri = {.uri = "/save",
                                .method = HTTP_POST,
                                .handler = provision_save_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &save_uri);

        // WiFi scan handler
        httpd_uri_t scan_uri = {.uri = "/api/wifi/scan",
                                .method = HTTP_GET,
                                .handler = wifi_provisioning_scan_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &scan_uri);

        // Current name and network settings, to prefill the form
        httpd_uri_t info_uri = {.uri = "/api/provision/info",
                                .method = HTTP_GET,
                                .handler = provision_info_handler,
                                .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &info_uri);

        // Keep-alive handler
        httpd_uri_t keep_alive_uri = {.uri = "/api/keep_alive",
                                      .method = HTTP_GET,
                                      .handler = provision_keep_alive_handler,
                                      .user_ctx = NULL};
        httpd_register_uri_handler(provisioning_server, &keep_alive_uri);

        wifi_provisioning_register_captive_portal(provisioning_server, "/provision");

        ESP_LOGI(TAG, "Provisioning web server started on http://192.168.4.1");
        ESP_LOGI(TAG, "Captive portal detection enabled for iOS/Android/Windows");

        // Register error handler for 404 (catch-all for unmatched URLs)
        httpd_register_err_handler(provisioning_server, HTTPD_404_NOT_FOUND,
                                   captive_portal_error_handler);
    }

    // Start DNS server for captive portal
    dns_server_start();

    return ESP_OK;
}

// The standalone hotspot's password: kept from setup, or drawn on first use
// (the radio is on by then) and kept, so phones rejoin it
static bool s_hotspot_password_new;

static const char *hotspot_password(void)
{
    s_hotspot_password_new = config_manager_get_hotspot_password()[0] == '\0';
    if (s_hotspot_password_new) {
        char password[SETUP_AP_PASSWORD_LEN + 1];
        wifi_mode_make_password(password, SETUP_AP_PASSWORD_LEN, esp_random);
        config_manager_set_hotspot_password(password);
    }
    return config_manager_get_hotspot_password();
}

esp_err_t wifi_provisioning_start_hotspot(bool *new_password)
{
    ESP_LOGI(TAG, "Starting the standalone hotspot");
    esp_err_t err = start_softap(hotspot_password);
    *new_password = s_hotspot_password_new;
    if (err != ESP_OK) {
        return err;
    }
    // Every name resolves to the frame, so the phone's connectivity check
    // reaches it and opens the web UI
    dns_server_start();
    return ESP_OK;
}

esp_err_t wifi_provisioning_stop_ap(void)
{
    dns_server_stop();

    if (provisioning_server) {
        httpd_stop(provisioning_server);
        provisioning_server = NULL;
    }

    esp_wifi_stop();
    ESP_LOGI(TAG, "WiFi AP stopped");

    return ESP_OK;
}

bool wifi_provisioning_is_provisioned(void)
{
    // The standalone hotspot needs no network credentials
    if (config_manager_get_wifi_op_mode() == WIFI_OP_MODE_HOTSPOT) {
        return true;
    }

    char ssid[WIFI_SSID_MAX_LEN];
    char password[WIFI_PASS_MAX_LEN];

    esp_err_t ret = wifi_manager_load_credentials(ssid, password);
    return (ret == ESP_OK && strlen(ssid) > 0);
}
