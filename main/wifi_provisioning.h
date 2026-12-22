#ifndef WIFI_PROVISIONING_H
#define WIFI_PROVISIONING_H

#include <stdbool.h>

#include "esp_err.h"
#include "esp_http_server.h"
#include "sdkconfig.h"

#if CONFIG_SOC_WIFI_SUPPORT_5G
#define WIFI_STATION_BANDS "2.4 GHz or 5 GHz"
#else
#define WIFI_STATION_BANDS "2.4 GHz"
#endif

esp_err_t wifi_provisioning_init(void);
esp_err_t wifi_provisioning_start_ap(void);
esp_err_t wifi_provisioning_stop_ap(void);
bool wifi_provisioning_is_provisioned(void);

// The standalone hotspot (#90): the SoftAP with its kept password and the
// catch-all DNS. The caller serves the web UI on it (http_server).
// *new_password is set when the password was just drawn, which no phone knows
// yet (the frame was switched to hotspot mode outside setup).
esp_err_t wifi_provisioning_start_hotspot(bool *new_password);

// Answer phones' connectivity checks on server with a page that opens target
// (a path on 192.168.4.1), so joining the hotspot opens the web UI
void wifi_provisioning_register_captive_portal(httpd_handle_t server, const char *target);

// GET handler: nearby networks, strongest first, one entry per SSID:
// [{"ssid":"...","rssi":-60,"auth":"WPA2"}, ...]. Shared by the setup server
// and the web UI's server at /api/wifi/scan.
esp_err_t wifi_provisioning_scan_handler(httpd_req_t *req);

// Try to join ssid with the hotspot kept up (APSTA), with the saved IP
// settings. On failure the radio is back to AP only.
bool wifi_provisioning_test_sta(const char *ssid, const char *password);

#endif
