#include "wifi_manager.h"

#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "config_manager.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lwip/err.h"
#include "lwip/sys.h"
#include "nvs.h"
#include "nvs_flash.h"
#include "soc/soc_caps.h"
#include "storage.h"
#include "utils.h"
#include "wifi_mode.h"
#include "wifi_retry_policy.h"

static const char *TAG = "wifi_manager";

#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT BIT1

// Cap on one wifi_manager_connect(); association plus DHCP normally takes a few
// seconds, and waiting longer on an unreachable AP just burns battery (#121)
#define WIFI_CONNECT_TIMEOUT_MS 30000

static EventGroupHandle_t s_wifi_event_group;
static bool s_is_connected = false;
// Shared with the event handler. A mutex, not a spinlock: the handler stops
// retrying and sets WIFI_FAIL_BIT as one step, and event-group calls aren't
// allowed inside a critical section.
static SemaphoreHandle_t s_policy_lock = NULL;
static wifi_retry_state_t s_retry;
static esp_netif_t *s_sta_netif = NULL;

// Wait before a frame that stays up retries rejected credentials. Never dropped:
// an impostor AP can reject them on purpose, and the real one may come back.
#define WIFI_REJECTED_RETRY_MS (60 * 1000)
static esp_timer_handle_t s_rejected_retry_timer = NULL;

// Under s_policy_lock
static void arm_rejected_retry(void)
{
    if (s_rejected_retry_timer && !esp_timer_is_active(s_rejected_retry_timer)) {
        esp_timer_start_once(s_rejected_retry_timer, (uint64_t) WIFI_REJECTED_RETRY_MS * 1000);
    }
}

static void rejected_retry_cb(void *arg)
{
    xSemaphoreTake(s_policy_lock, portMAX_DELAY);
    if (wifi_retry_resume(&s_retry)) {
        ESP_LOGI(TAG, "Trying the saved network again after it rejected the credentials");
        xEventGroupClearBits(s_wifi_event_group, WIFI_FAIL_BIT);
        esp_wifi_connect();
    }
    xSemaphoreGive(s_policy_lock);
}

static const char *verdict_name(wifi_retry_verdict_t verdict)
{
    switch (verdict) {
    case WIFI_RETRY_RECONNECT:
        return "retrying";
    case WIFI_RETRY_UNREACHABLE:
        return "out of attempts";
    case WIFI_RETRY_REJECTED:
        return "credentials rejected";
    default:
        return "stopped";
    }
}

static void apply_dns_override(void);

// Set while wifi_manager_scan() runs the station only to scan from AP mode
static volatile bool s_station_for_scan = false;

static void event_handler(void *arg, esp_event_base_t event_base, int32_t event_id,
                          void *event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (!s_station_for_scan) {
            esp_wifi_connect();
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_CONNECTED) {
        // Without IPv6 mDNS ignores AAAA queries and clients stall ~5 s per
        // lookup before falling back to A
        esp_netif_create_ip6_linklocal(s_sta_netif);
        xSemaphoreTake(s_policy_lock, portMAX_DELAY);
        wifi_retry_on_connected(&s_retry);
        xSemaphoreGive(s_policy_lock);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        const wifi_event_sta_disconnected_t *disc =
            (const wifi_event_sta_disconnected_t *) event_data;
        uint8_t reason = disc ? disc->reason : 0;
        int8_t rssi = disc ? disc->rssi : 0;
        xSemaphoreTake(s_policy_lock, portMAX_DELAY);
        wifi_retry_verdict_t verdict = wifi_retry_on_disconnect(&s_retry, reason, rssi);
        if (verdict == WIFI_RETRY_RECONNECT) {
            esp_wifi_connect();
        } else if (verdict != WIFI_RETRY_STOPPED) {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
            // A frame that stays up retries later; a scheduled wake leaves the
            // retry to its next wake
            if (verdict == WIFI_RETRY_REJECTED && s_retry.unbounded) {
                arm_rejected_retry();
            }
        }
        xSemaphoreGive(s_policy_lock);
        ESP_LOGI(TAG, "disconnected from the AP (reason %u, RSSI %d dBm): %s", reason, rssi,
                 verdict_name(verdict));
        s_is_connected = false;
        // So waiters don't see a stale bit from an earlier IP
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *) event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        // After the address is up, so it overrides DHCP's DNS too (#43)
        apply_dns_override();
        s_is_connected = true;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_GOT_IP6) {
        ip_event_got_ip6_t *event = (ip_event_got_ip6_t *) event_data;
        ESP_LOGI(TAG, "got ip6:" IPV6STR, IPV62STR(event->ip6_info.ip));
    }
}

esp_err_t wifi_manager_set_performance_mode(bool enable)
{
    // Power save adds ~100 ms per round trip (~45 KB/s transfers); full RX costs
    // ~60-70 mA, so it's only on while someone may be using the UI (policy in
    // power_manager's sleep_timer_task).
    static bool applied = false;
    static bool current = false;
    if (applied && current == enable) {
        return ESP_OK;
    }

    esp_err_t err = esp_wifi_set_ps(enable ? WIFI_PS_NONE : WIFI_PS_MIN_MODEM);
    if (err == ESP_OK) {
        applied = true;
        current = enable;
        ESP_LOGI(TAG, "WiFi power save %s (%s mode)", enable ? "disabled" : "enabled",
                 enable ? "performance" : "power-save");
    }
    return err;
}

esp_err_t wifi_manager_update_hostname(void)
{
    if (!s_sta_netif) {
        return ESP_ERR_INVALID_STATE;
    }

    // Shown in router device lists from the next DHCP negotiation
    char hostname[64];
    sanitize_dhcp_hostname(config_manager_get_device_name(), hostname, sizeof(hostname));
    esp_err_t err = esp_netif_set_hostname(s_sta_netif, hostname);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to set DHCP hostname: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "DHCP hostname set to: %s", hostname);
    return ESP_OK;
}

esp_err_t wifi_manager_init(void)
{
    s_wifi_event_group = xEventGroupCreate();
    s_policy_lock = xSemaphoreCreateMutex();
    if (!s_wifi_event_group || !s_policy_lock) {
        return ESP_ERR_NO_MEM;
    }
    const esp_timer_create_args_t retry_timer_args = {.callback = rejected_retry_cb,
                                                      .name = "wifi_rejected_retry"};
    ESP_ERROR_CHECK(esp_timer_create(&retry_timer_args, &s_rejected_retry_timer));

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    s_sta_netif = esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_manager_update_hostname();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    esp_event_handler_instance_t instance_got_ip6;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
                                                        &event_handler, NULL, &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
                                                        &event_handler, NULL, &instance_got_ip));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT, IP_EVENT_GOT_IP6, &event_handler,
                                                        NULL, &instance_got_ip6));

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    // Started by wifi_manager_connect() or wifi_provisioning_start_ap()

    ESP_LOGI(TAG, "wifi_manager_init finished.");

    return ESP_OK;
}

void wifi_manager_begin_attempt(void)
{
    xSemaphoreTake(s_policy_lock, portMAX_DELAY);
    wifi_retry_reset(&s_retry);
    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    xSemaphoreGive(s_policy_lock);
}

esp_err_t wifi_manager_apply_ip_config(void)
{
    if (!s_sta_netif) {
        return ESP_ERR_INVALID_STATE;
    }

    if (config_manager_get_ip_mode() == IP_MODE_STATIC) {
        esp_netif_ip_info_t ip_info = {0};
        if (esp_netif_str_to_ip4(config_manager_get_static_ip(), &ip_info.ip) != ESP_OK ||
            esp_netif_str_to_ip4(config_manager_get_static_netmask(), &ip_info.netmask) != ESP_OK ||
            esp_netif_str_to_ip4(config_manager_get_static_gateway(), &ip_info.gw) != ESP_OK) {
            // Fall back to DHCP so the frame stays reachable
            ESP_LOGE(TAG, "Invalid static IP config, falling back to DHCP");
            esp_netif_dhcpc_start(s_sta_netif);
            return ESP_ERR_INVALID_ARG;
        }

        esp_netif_dhcpc_stop(s_sta_netif);
        esp_netif_set_ip_info(s_sta_netif, &ip_info);
        ESP_LOGI(TAG, "Static IP applied: %s/%s gw %s", config_manager_get_static_ip(),
                 config_manager_get_static_netmask(), config_manager_get_static_gateway());
    } else {
        // In case we're switching back from static; normally returns
        // ESP_ERR_ESP_NETIF_DHCP_ALREADY_STARTED
        esp_netif_dhcpc_start(s_sta_netif);
    }
    return ESP_OK;
}

// In static mode this is the only DNS source, defaulting to the gateway
static void apply_dns_override(void)
{
    const char *dns = config_manager_get_dns_server();
    if ((dns == NULL || dns[0] == '\0') && config_manager_get_ip_mode() == IP_MODE_STATIC) {
        dns = config_manager_get_static_gateway();
    }
    if (dns == NULL || dns[0] == '\0') {
        return;
    }

    esp_netif_dns_info_t dns_info = {0};
    if (esp_netif_str_to_ip4(dns, &dns_info.ip.u_addr.ip4) != ESP_OK) {
        ESP_LOGE(TAG, "Invalid DNS server: %s", dns);
        return;
    }
    dns_info.ip.type = ESP_IPADDR_TYPE_V4;
    esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &dns_info);
    ESP_LOGI(TAG, "DNS server set to: %s", dns);
}

esp_err_t wifi_manager_connect(const char *ssid, const char *password)
{
    if (!ssid || strlen(ssid) == 0) {
        ESP_LOGE(TAG, "SSID is empty");
        return ESP_ERR_INVALID_ARG;
    }

    wifi_manager_apply_ip_config();

    wifi_config_t wifi_config = {0};
    strncpy((char *) wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
    if (password) {
        strncpy((char *) wifi_config.sta.password, password, sizeof(wifi_config.sta.password) - 1);
    }
    wifi_config.sta.threshold.authmode = WIFI_AUTH_WPA2_PSK;
    wifi_config.sta.pmf_cfg.capable = true;
    wifi_config.sta.pmf_cfg.required = false;

    // Before the radio starts: attempts that end in between must not be wiped
    // out, or nothing reconnects (specs/wifi/WifiLink.tla)
    wifi_manager_begin_attempt();

    esp_wifi_stop();

    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_MIN_MODEM));

    const int64_t deadline = esp_timer_get_time() + (int64_t) WIFI_CONNECT_TIMEOUT_MS * 1000;
    EventBits_t bits;
    wifi_ap_record_t ap;
    for (;;) {
        int64_t left_ms = (deadline - esp_timer_get_time()) / 1000;
        bits = xEventGroupWaitBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT, pdFALSE,
                                   pdFALSE, pdMS_TO_TICKS(left_ms > 0 ? left_ms : 0));
        if (!(bits & WIFI_CONNECTED_BIT)) {
            break;
        }
        bool associated = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
        if (wifi_retry_joined(associated, ap.ssid, ssid)) {
            break;
        }
        // A GOT_IP of the link before this connect: wait for this one's. Checked
        // again after the clear, in case it came up in between.
        xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
        associated = esp_wifi_sta_get_ap_info(&ap) == ESP_OK;
        if (wifi_retry_joined(associated, ap.ssid, ssid)) {
            xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
            break;
        }
        if (left_ms <= 0) {
            bits = 0;
            break;
        }
    }

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected to ap SSID:%s (RSSI %d dBm, channel %d)", ssid, ap.rssi,
                 ap.primary);
        return ESP_OK;
    }

    xSemaphoreTake(s_policy_lock, portMAX_DELAY);
    wifi_retry_verdict_t verdict = s_retry.verdict;
    int attempts = s_retry.attempts + 1;
    int rejects = s_retry.auth_rejects;
    xSemaphoreGive(s_policy_lock);

    if (bits & WIFI_FAIL_BIT) {
        if (verdict == WIFI_RETRY_REJECTED) {
            ESP_LOGW(TAG, "SSID:%s rejected the credentials %d times in a row", ssid, rejects);
            return ESP_FAIL;
        }
        // The AP never answered (absent, booting, out of range); nothing is in
        // progress now
        ESP_LOGW(TAG, "SSID:%s unreachable after %d attempts", ssid, attempts);
        return ESP_ERR_TIMEOUT;
    }

    // Out of time (e.g. DHCP not answering) but not rejected; the attempt is
    // still running and the caller decides whether to stop it
    ESP_LOGW(TAG, "Timed out connecting to SSID:%s after %d ms (%d attempts)", ssid,
             WIFI_CONNECT_TIMEOUT_MS, attempts);
    return ESP_ERR_TIMEOUT;
}

void wifi_manager_stop_connecting(void)
{
    // Power the radio down so it isn't left churning (#121). Stop rather than
    // disconnect: the handler may be about to call esp_wifi_connect(), which
    // then simply fails.
    xSemaphoreTake(s_policy_lock, portMAX_DELAY);
    wifi_retry_stop(&s_retry);
    esp_timer_stop(s_rejected_retry_timer);
    xSemaphoreGive(s_policy_lock);
    esp_wifi_stop();
    s_is_connected = false;
}

void wifi_manager_keep_reconnecting(void)
{
    // Locked so the handler can't publish WIFI_FAIL_BIT for the old attempt
    xSemaphoreTake(s_policy_lock, portMAX_DELAY);
    if (wifi_retry_set_unbounded(&s_retry)) {
        xEventGroupClearBits(s_wifi_event_group, WIFI_FAIL_BIT);
        esp_wifi_connect();
    } else if (s_retry.verdict == WIFI_RETRY_REJECTED) {
        // The boot connect ended rejected: try again in a while
        arm_rejected_retry();
    }
    xSemaphoreGive(s_policy_lock);
}

esp_err_t wifi_manager_disconnect(void)
{
    s_is_connected = false;
    return esp_wifi_disconnect();
}

bool wifi_manager_is_connected(void)
{
    return s_is_connected;
}

esp_err_t wifi_manager_get_ip(char *ip_str, size_t len)
{
    if (!ip_str || len == 0) {
        return ESP_ERR_INVALID_ARG;
    }

    esp_netif_t *netif = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    if (!netif) {
        return ESP_FAIL;
    }

    esp_netif_ip_info_t ip_info;
    esp_err_t ret = esp_netif_get_ip_info(netif, &ip_info);
    if (ret != ESP_OK) {
        return ret;
    }

    snprintf(ip_str, len, IPSTR, IP2STR(&ip_info.ip));
    return ESP_OK;
}

esp_err_t wifi_manager_save_credentials(const char *ssid, const char *password)
{
    return config_manager_set_wifi_credentials(ssid, password);
}

esp_err_t wifi_manager_load_credentials(char *ssid, char *password)
{
    nvs_handle_t nvs_handle;
    esp_err_t err;

    err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle);
    if (err != ESP_OK) {
        return err;
    }

    size_t ssid_len = WIFI_SSID_MAX_LEN;
    err = nvs_get_str(nvs_handle, NVS_WIFI_SSID_KEY, ssid, &ssid_len);
    if (err != ESP_OK) {
        nvs_close(nvs_handle);
        return err;
    }

    size_t pass_len = WIFI_PASS_MAX_LEN;
    err = nvs_get_str(nvs_handle, NVS_WIFI_PASS_KEY, password, &pass_len);
    nvs_close(nvs_handle);

    return err;
}

EventGroupHandle_t wifi_manager_get_event_group(void)
{
    return s_wifi_event_group;
}

#if SOC_WIFI_SUPPORT_5G
// Both bands in one go keep the radio away for up to 20 s, and a phone on the
// setup hotspot or Bluetooth leaves. So one channel at a time, and back.
#define SCAN_PASSIVE_MS 110  // just over the usual 102.4 ms beacon interval
#define SCAN_HOME_MS 100

static int scan_by_channel(wifi_ap_record_t *results, int max_results)
{
    static const uint8_t channels[] = {1,   2,   3,   4,   5,   6,   7,   8,   9,   10,
                                       11,  12,  13,  36,  40,  44,  48,  52,  56,  60,
                                       64,  100, 104, 108, 112, 116, 120, 124, 128, 132,
                                       136, 140, 144, 149, 153, 157, 161, 165};
    wifi_scan_entry_t *seen = calloc(max_results, sizeof(*seen));
    wifi_ap_record_t *found = calloc(max_results, sizeof(*found));
    int count = 0;
    for (size_t c = 0; seen && found && c < sizeof(channels); c++) {
        // Active time left at the default 120 ms: with Bluetooth on, the driver
        // logs an error for any other
        wifi_scan_config_t config = {
            .channel = channels[c],
            .scan_time = {.passive = SCAN_PASSIVE_MS},
        };
        if (esp_wifi_scan_start(&config, true) != ESP_OK) {
            continue;  // not allowed in this country
        }
        uint16_t n = max_results;
        if (esp_wifi_scan_get_ap_records(&n, found) != ESP_OK) {
            esp_wifi_clear_ap_list();
            n = 0;
        }
        for (int i = 0; i < n; i++) {
            int slot = wifi_mode_scan_slot(seen, count, max_results, found[i].ssid, found[i].rssi);
            if (slot < 0) {
                continue;
            }
            results[slot] = found[i];
            memcpy(seen[slot].ssid, found[i].ssid, sizeof(seen[slot].ssid));
            seen[slot].rssi = found[i].rssi;
            count += slot == count;
        }
        vTaskDelay(pdMS_TO_TICKS(SCAN_HOME_MS));
    }
    free(seen);
    free(found);
    ESP_LOGI(TAG, "WiFi scan found %d networks", count);
    return count;
}
#endif

int wifi_manager_scan(wifi_ap_record_t *results, int max_results)
{
    if (!results || max_results <= 0) {
        return 0;
    }

    wifi_mode_t original_mode;
    esp_err_t err = esp_wifi_get_mode(&original_mode);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get WiFi mode: %s", esp_err_to_name(err));
        return 0;
    }

    if (original_mode == WIFI_MODE_AP) {
        // STA_START would connect to the driver's stale config (kept in flash:
        // an old network or a failed password), and a connecting station can't
        // scan, so it starts idle
        s_station_for_scan = true;
        err = esp_wifi_set_mode(WIFI_MODE_APSTA);
        if (err != ESP_OK) {
            ESP_LOGE(TAG, "Failed to set APSTA mode: %s", esp_err_to_name(err));
            s_station_for_scan = false;
            return 0;
        }
    }

#if SOC_WIFI_SUPPORT_5G
    if (original_mode == WIFI_MODE_AP) {
        int count = scan_by_channel(results, max_results);
        esp_wifi_set_mode(original_mode);
        s_station_for_scan = false;
        return count;
    }
#endif

    wifi_scan_config_t scan_config = {0};
    err = esp_wifi_scan_start(&scan_config, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "WiFi scan failed: %s", esp_err_to_name(err));
        if (original_mode == WIFI_MODE_AP) {
            esp_wifi_set_mode(original_mode);
            s_station_for_scan = false;
        }
        return 0;
    }

    uint16_t ap_count = 0;
    esp_wifi_scan_get_ap_num(&ap_count);

    if (ap_count == 0) {
        ESP_LOGI(TAG, "No APs found");
        if (original_mode == WIFI_MODE_AP) {
            esp_wifi_set_mode(original_mode);
            s_station_for_scan = false;
        }
        return 0;
    }

    uint16_t fetch_count = (ap_count > (uint16_t) max_results) ? (uint16_t) max_results : ap_count;
    err = esp_wifi_scan_get_ap_records(&fetch_count, results);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Failed to get scan results: %s", esp_err_to_name(err));
        if (original_mode == WIFI_MODE_AP) {
            esp_wifi_set_mode(original_mode);
            s_station_for_scan = false;
        }
        return 0;
    }

    if (original_mode == WIFI_MODE_AP) {
        esp_wifi_set_mode(original_mode);
        s_station_for_scan = false;
    }

    ESP_LOGI(TAG, "WiFi scan found %d APs (returning %d)", ap_count, fetch_count);
    return (int) fetch_count;
}
