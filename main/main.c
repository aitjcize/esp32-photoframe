#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "album_manager.h"
#include "board_hal.h"
#include "color_palette.h"
#include "config.h"
#include "config_manager.h"
#include "crash_log.h"
#include "debug_log.h"
#include "display_manager.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_dev.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

// External RTC support
#ifdef CONFIG_EXT_RTC_ENABLED
#include "ext_rtc.h"
#endif

#include "ha_integration.h"
#include "http_server.h"
#include "image_processor.h"
#include "mdns_service.h"
#include "memfs.h"
#include "nvs_flash.h"
#include "ota_manager.h"
#include "panel_store.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "processing_settings.h"
#include "rtc_clock.h"
#include "splash_screen.h"
#include "storage.h"
#include "utils.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"

static const char *TAG = "main";

// Log the current wall-clock (defined below; forward-declared so the SNTP
// callback above the definition can use it too).
static void log_wall_clock(const char *label);

// Set (from the lwIP task) when SNTP actually applies a fresh time. The
// periodic sync below waits on this rather than on "is the clock already set",
// because on a timer wake the retained RTC clock is already a valid (but
// drifted) time — so it would otherwise return before the correction lands.
static volatile bool s_sntp_time_applied = false;

static void sntp_time_sync_notification(struct timeval *tv)
{
    s_sntp_time_applied = true;
}

// Whether the external RTC was last written by this firmware, as UTC. Unset on
// a frame updated from firmware that wrote local time (see rtc_clock.h).
static bool rtc_written_as_utc(void)
{
    nvs_handle_t nvs_handle;
    uint8_t flag = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle) != ESP_OK) {
        return false;
    }
    nvs_get_u8(nvs_handle, NVS_RTC_UTC_KEY, &flag);
    nvs_close(nvs_handle);
    return flag == 1;
}

static void rtc_mark_written_as_utc(void)
{
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return;
    }
    if (nvs_set_u8(nvs_handle, NVS_RTC_UTC_KEY, 1) == ESP_OK) {
        nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
}

// Periodic callback for SNTP sync
static esp_err_t sntp_sync_periodic_callback(void)
{
    ESP_LOGI(TAG, "Periodic SNTP sync triggered");

    s_sntp_time_applied = false;

    // Force SNTP to sync again (timezone is already set by config_manager)
    esp_sntp_stop();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, config_manager_get_ntp_server());
    esp_sntp_setservername(1, "time.google.com");
    sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    sntp_set_time_sync_notification_cb(sntp_time_sync_notification);
    esp_sntp_init();

    // Wait for the server response to actually be APPLIED (settimeofday from the
    // lwIP task), not merely for the clock to read a valid year. Downstream, the
    // early-wake re-check re-reads the clock and depends on the corrected time
    // being in place before it decides whether the timer fired early.
    const int retry_count = 10;  // up to ~10 seconds
    for (int i = 0; i < retry_count && !s_sntp_time_applied; i++) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }

    if (!s_sntp_time_applied) {
        ESP_LOGW(TAG, "SNTP sync timeout, will retry next period");
        return ESP_ERR_TIMEOUT;
    }

    time_t now = 0;
    time(&now);
    log_wall_clock("SNTP sync");

    // Update external RTC with synced time
    if (board_hal_rtc_is_available()) {
        esp_err_t ret = board_hal_rtc_set_time(now);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "Updated external RTC with SNTP time");
            rtc_mark_written_as_utc();
        } else {
            ESP_LOGW(TAG, "Failed to update external RTC: %s", esp_err_to_name(ret));
        }
    }

    // Reset rotate timer now that the clock is corrected
    power_manager_reset_rotate_timer();

    return ESP_OK;
}

// Connect to the saved network. wifi_manager_connect() itself is bounded (it
// runs out of attempts or WIFI_CONNECT_TIMEOUT_MS), so there is nothing left to
// wait for once it returns. ESP_FAIL means the AP kept rejecting the
// credentials; ESP_ERR_TIMEOUT that it could not be reached, and the caller
// must follow up with wifi_manager_keep_reconnecting() or
// wifi_manager_stop_connecting().
// Whether the "Wi-Fi password rejected" screen is still on the panel (see
// NVS_WIFI_REJECTED_SHOWN_KEY)
static bool wifi_rejected_screen_shown(void)
{
    nvs_handle_t nvs_handle;
    uint8_t shown = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READONLY, &nvs_handle) == ESP_OK) {
        nvs_get_u8(nvs_handle, NVS_WIFI_REJECTED_SHOWN_KEY, &shown);
        nvs_close(nvs_handle);
    }
    return shown == 1;
}

static void set_wifi_rejected_screen_shown(bool shown)
{
    if (wifi_rejected_screen_shown() == shown) {
        return;  // no flash write on every wake
    }
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (shown) {
            nvs_set_u8(nvs_handle, NVS_WIFI_REJECTED_SHOWN_KEY, 1);
        } else {
            nvs_erase_key(nvs_handle, NVS_WIFI_REJECTED_SHOWN_KEY);
        }
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
}

// Put the "Wi-Fi password rejected" screen on the panel. It replaces the
// picture, so the stored ETag goes too: the next fetch once WiFi is back must
// redraw the picture, not get a 304 that leaves this screen up.
// Returns whether the screen was drawn
static bool display_wifi_rejected_screen(void)
{
    // From late_wifi_task the rotation and button tasks are running: hold the
    // panel so a rotation can't drive it at the same time
    if (display_manager_lock() != ESP_OK) {
        ESP_LOGW(TAG, "Panel busy; the Wi-Fi rejected screen waits for the next try");
        return false;
    }
    splash_screen_display_wifi_rejected();
    display_manager_unlock();
    set_wifi_rejected_screen_shown(true);
    config_manager_set_image_etag("");
    return true;
}

static esp_err_t connect_to_wifi(void)
{
    char wifi_ssid[WIFI_SSID_MAX_LEN] = {0};
    char wifi_password[WIFI_PASS_MAX_LEN] = {0};

    ESP_ERROR_CHECK(wifi_manager_load_credentials(wifi_ssid, wifi_password));
    ESP_LOGI(TAG, "Connecting to WiFi SSID: %s", wifi_ssid);
    int64_t start_us = esp_timer_get_time();
    esp_err_t err = wifi_manager_connect(wifi_ssid, wifi_password);
    int elapsed_ms = (int) ((esp_timer_get_time() - start_us) / 1000);

    if (err == ESP_OK) {
        ESP_LOGI(TAG, "WiFi connected after %d ms", elapsed_ms);
        set_wifi_rejected_screen_shown(false);
    } else {
        ESP_LOGE(TAG, "WiFi connection failed after %d ms (%s)", elapsed_ms, esp_err_to_name(err));
    }
    return err;
}

// How long the wake key is held to open Wi-Fi setup
#define WIFI_SETUP_HOLD_MS 5000

// The owner held the wake key: drop the Wi-Fi credentials and hotspot mode
// (nothing else) and restart into captive-portal provisioning, where a phone
// joins from the new QR (also a hotspot frame's way to let in another phone).
// Never done on the frame's own: an access point posing under the network's
// name can reject the password on purpose. Does not return.
static void forget_wifi_and_reprovision(void)
{
    ESP_LOGW(TAG, "Wake key held - clearing WiFi credentials");
    config_manager_set_wifi_op_mode(WIFI_OP_MODE_STA);
    // Setup draws a new password, shutting out phones that knew the old one
    config_manager_set_setup_password("");
    nvs_handle_t nvs_handle;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        nvs_erase_key(nvs_handle, NVS_WIFI_SSID_KEY);
        nvs_erase_key(nvs_handle, NVS_WIFI_PASS_KEY);
        nvs_commit(nvs_handle);
        nvs_close(nvs_handle);
    }
    ESP_LOGI(TAG, "Restarting to enter provisioning mode...");
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
}

// Network-dependent part of an interactive boot, run once WiFi has an IP:
// inline from app_main when the connect succeeded on time, or from
// late_wifi_task when it only came up after the connect timed out. Never runs
// while offline, so it neither spends the radio on requests that cannot
// succeed nor sends the HA online notification twice.
static void startup_online_work(void)
{
    char ip_str[16];
    wifi_manager_get_ip(ip_str, sizeof(ip_str));

    // Get sanitized hostname for mDNS
    const char *device_name = config_manager_get_device_name();
    char hostname[64];
    sanitize_hostname(device_name, hostname, sizeof(hostname));

    ESP_LOGI(TAG, "===========================================");
    ESP_LOGI(TAG, "Web interface available at: http://%s", ip_str);
    ESP_LOGI(TAG, "Or use: http://%s.local", hostname);
    ESP_LOGI(TAG, "===========================================");

    // Show setup-complete screen if just provisioned
    nvs_handle_t nvs_handle;
    uint8_t setup_complete = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
        if (nvs_get_u8(nvs_handle, NVS_SETUP_COMPLETE_KEY, &setup_complete) == ESP_OK &&
            setup_complete == 1) {
            nvs_erase_key(nvs_handle, NVS_SETUP_COMPLETE_KEY);
            nvs_commit(nvs_handle);
            ESP_LOGI(TAG, "First boot after provisioning — showing setup complete screen");
            splash_screen_display_setup_complete(hostname);
        }
        nvs_close(nvs_handle);
    }

    // Notify HA that device is online (HA will poll for all data via REST API).
    // This is the always-on / cold-boot path, so the rotation-gate response
    // isn't used here; an install queued in HA is.
    ESP_LOGI(TAG, "Sending online notification to Home Assistant");
    bool install_requested = false;
    ha_notify_online(NULL, &install_requested);

    // Delay OTA check to avoid competing with boot-time network activity
    vTaskDelay(pdMS_TO_TICKS(10000));
    if (install_requested) {
        ota_install_latest();
    } else {
        ota_check_for_update_automatic();
    }
}

// The network keeps rejecting the saved password: say so on the panel, once a
// boot. The credentials stay, and wifi_manager tries them again every minute.
static void show_wifi_rejected(void)
{
    static bool shown = false;
    ESP_LOGW(TAG,
             "WiFi password rejected; keeping it and retrying. Hold the %s for %d s to set "
             "up WiFi again",
             BOARD_HAL_WAKEUP_KEY_NAME, WIFI_SETUP_HOLD_MS / 1000);
    if (!shown) {
        shown = display_wifi_rejected_screen();
    }
}

// Interactive boot whose connect timed out (see app_main): wait for the
// network, then run the startup work the on-time path runs inline.
static void late_wifi_task(void *arg)
{
    // The disconnect handler clears WIFI_CONNECTED_BIT, but a link that
    // dropped again before this task got to run can still have woken it, so
    // confirm the link is up and otherwise wait for the next IP.
    do {
        EventBits_t bits =
            xEventGroupWaitBits(wifi_manager_get_event_group(), WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                pdFALSE, pdFALSE, portMAX_DELAY);
        if ((bits & WIFI_FAIL_BIT) && !wifi_manager_is_connected()) {
            // The background retries only pause when the AP keeps refusing
            // the password; wifi_manager resumes them a minute later
            xEventGroupClearBits(wifi_manager_get_event_group(), WIFI_FAIL_BIT);
            show_wifi_rejected();
        }
        if (!wifi_manager_is_connected()) {
            vTaskDelay(pdMS_TO_TICKS(100));
        }
    } while (!wifi_manager_is_connected());
    ESP_LOGI(TAG, "WiFi came up late - running startup network tasks");
    set_wifi_rejected_screen_shown(false);
    periodic_tasks_check_and_run();
    startup_online_work();
    vTaskDelete(NULL);
}

static void button_task(void *arg)
{
    bool last_boot_state = 1;  // Default distinct from current to avoid triggers if NC
    uint32_t boot_press_time = 0;
    if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
        last_boot_state = gpio_get_level(BOARD_HAL_WAKEUP_KEY);
        // Down already: count the hold from now, not from boot, or a press
        // that happens to span this task's start would open WiFi setup
        boot_press_time = xTaskGetTickCount();
    }

    bool last_key_state = 1;
    if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
        last_key_state = gpio_get_level(BOARD_HAL_ROTATE_KEY);
    }

    bool current_boot_state, current_key_state;
    uint32_t key_press_time = 0;

    while (1) {
        if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
            current_boot_state = gpio_get_level(BOARD_HAL_WAKEUP_KEY);

            // Handle BOOT button
            if (current_boot_state == 0 && last_boot_state == 1) {
                boot_press_time = xTaskGetTickCount();
            } else if (current_boot_state == 0 && last_boot_state == 0 &&
                       (xTaskGetTickCount() - boot_press_time) * portTICK_PERIOD_MS >=
                           WIFI_SETUP_HOLD_MS) {
                // Held: open Wi-Fi setup now, without waiting for the release
                forget_wifi_and_reprovision();
            } else if (current_boot_state == 1 && last_boot_state == 0) {
                uint32_t duration = (xTaskGetTickCount() - boot_press_time) * portTICK_PERIOD_MS;

                if (duration > 50 && duration < 3000) {
                    ESP_LOGI(TAG, "Boot button pressed, resetting sleep timer");
                    power_manager_reset_sleep_timer();
                }
            }
            last_boot_state = current_boot_state;
        }

        if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
            current_key_state = gpio_get_level(BOARD_HAL_ROTATE_KEY);

            // Handle KEY button - trigger rotation
            if (current_key_state == 0 && last_key_state == 1) {
                key_press_time = xTaskGetTickCount();
            } else if (current_key_state == 1 && last_key_state == 0) {
                uint32_t duration = (xTaskGetTickCount() - key_press_time) * portTICK_PERIOD_MS;

                if (duration > 50 && duration < 3000) {
                    ESP_LOGI(TAG, "Key button pressed, triggering rotation");
                    power_manager_reset_sleep_timer();
                    trigger_image_rotation(ROTATION_TRIGGER_ROTATE_BUTTON);
                    ha_notify_update();
                }
            }
            last_key_state = current_key_state;
        }

        if (BOARD_HAL_CLEAR_KEY != GPIO_NUM_NC) {
            bool current_clear_state = gpio_get_level(BOARD_HAL_CLEAR_KEY);
            // Handle CLEAR button (active low assumed, similar to others?)
            // Assuming standard button behavior: press = 0, release = 1
            // But verify if it's the same. Usually buttons are pulled up.

            // Static state for clear button
            static bool last_clear_state = 1;
            static uint32_t clear_press_time = 0;

            if (current_clear_state == 0 && last_clear_state == 1) {
                clear_press_time = xTaskGetTickCount();
            } else if (current_clear_state == 1 && last_clear_state == 0) {
                uint32_t duration = (xTaskGetTickCount() - clear_press_time) * portTICK_PERIOD_MS;

                if (duration > 50 && duration < 3000) {
                    ESP_LOGI(TAG, "Clear button pressed, clearing display");
                    power_manager_reset_sleep_timer();
                    display_manager_clear();
                    ha_notify_update();
                }
            }
            last_clear_state = current_clear_state;
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// Bring up mDNS + the HTTP config server exactly once per wake. Idempotent so
// both the pre-rotation HA path and the post-rotation config-sync window can
// call it freely without tracking who started it. (Deep sleep reboots the app,
// so the guard resets each wake.)
static void ensure_http_server_running(void)
{
    static bool started = false;
    if (started) {
        return;
    }
    // Start mDNS so HA / the LAN can resolve photoframe.local.
    ESP_ERROR_CHECK(mdns_service_init());
    ESP_ERROR_CHECK(http_server_init());
    http_server_set_ready();
    started = true;
    ESP_LOGI(TAG, "HTTP server started");
}

// Log the current wall-clock in a uniform, greppable format:
//   Wall-clock (<label>): <YYYY-MM-DD HH:MM:SS> (epoch <n>)
// The ESP_LOG "I (ms)" prefixes reset every boot, so each wake needs a real-time
// anchor to correlate against the server / HA logs. Logged at boot (from the
// external RTC, or the internal clock when there's no RTC) and again from the
// SNTP callback — the "SNTP sync" line is the trustworthy time on RTC-less boards.
static void log_wall_clock(const char *label)
{
    time_t now;
    time(&now);
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &timeinfo);
    ESP_LOGI(TAG, "Wall-clock (%s): %s (epoch %ld)", label, buf, (long) now);
}

// A hotspot session ends with the frame going to sleep: put the photo back if
// the join QR is still on the panel
static void restore_photo_before_sleep(void)
{
    if (display_manager_is_overdrawn() && display_manager_show_last() != ESP_OK) {
        display_manager_rotate_from_storage();
    }
    config_manager_set_hotspot_qr_pending(false);
}

// The join QR on the panel, with the picture put back when the frame sleeps.
// One that failed to draw stays pending, for the next start.
static void show_hotspot_qr(void)
{
    // A frame that stays awake may rotate meanwhile: hold the panel
    if (display_manager_lock() != ESP_OK) {
        ESP_LOGW(TAG, "Panel busy; the hotspot's QR code waits for the next start");
        return;
    }
    esp_err_t err = splash_screen_display_hotspot();
    if (err == ESP_OK) {
        display_manager_note_overdrawn();
    }
    display_manager_unlock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Could not show the hotspot's QR code - trying again next start");
        return;
    }
    power_manager_set_before_sleep(restore_photo_before_sleep);
}

// Standalone hotspot mode (#90), on a wake-key wake or power-on: the WPA2
// hotspot with the full web UI, the picture left on the panel (phones that
// joined before rejoin). A password not shown on the panel yet is, as a join
// QR, until the session ends. No home network, so no time sync, Home
// Assistant or update check; the web UI sets the clock.
static void start_standalone_hotspot(void)
{
    // Long enough to join and use the web UI before the frame sleeps
    power_manager_set_auto_sleep_timeout(OOBE_AUTO_SLEEP_TIMEOUT_SEC);
    bool new_password = false;
    if (wifi_provisioning_start_hotspot(&new_password) != ESP_OK) {
        ESP_LOGE(TAG, "Failed to start the hotspot - going to sleep");
        power_manager_enter_sleep();
    }
    bool pending = config_manager_get_hotspot_qr_pending();
    // The picture comes back only from a file that outlives the restart
    bool can_restore = storage_has_persistent_storage() && display_manager_last_restorable();
    bool still_pending =
        wifi_mode_show_hotspot_qr(new_password, pending, can_restore, show_hotspot_qr);
    if (still_pending != pending) {
        config_manager_set_hotspot_qr_pending(still_pending);
    }

    xTaskCreate(button_task, "button_task", 8192, NULL, 5, NULL);
    ESP_ERROR_CHECK(http_server_init());
    http_server_set_ready();
    ESP_LOGI(TAG, "Standalone hotspot %s up: web UI on http://192.168.4.1", get_setup_ap_ssid());
}

void deep_sleep_wake_main(wakeup_source_t wakeup_src)
{
    bool is_button_wake = (wakeup_src == WAKEUP_SOURCE_ROTATE_BUTTON);
    // An automatic update waits until after the rotation, and an install
    // finished during this wake takes effect with its deep sleep
    ota_defer_to_wake();
    // Check rotation mode and HA configuration
    rotation_mode_t rotation_mode = config_manager_get_rotation_mode();
    bool ha_configured = ha_is_configured();
    bool wifi_connected = false;

    // Early-wake check before spending power on WiFi: on boards with an
    // external RTC the corrected time is already restored at this point, so
    // a wake that fired early due to RTC drift can go back to sleep for the
    // remainder without a WiFi connection. Boards without an external RTC
    // still believe they're on time here; for them the check repeats after
    // NTP sync below.
    // Exception: ROTATE button press always rotates immediately.
    int early_seconds = power_manager_get_seconds_until_wake_target();
    if (!is_button_wake && early_seconds > EARLY_WAKE_TOLERANCE_SEC) {
        ESP_LOGI(TAG, "Woke %d seconds before scheduled rotation, going back to sleep",
                 early_seconds);
        power_manager_enter_sleep();
        // Won't reach here after sleep
    }

    // A frame that updates itself needs the network for its daily check, even
    // when nothing else on this wake does
    bool update_check_due = config_manager_get_auto_update() && ota_should_check_daily();

    // Initialize WiFi if needed (URL mode always needs it, SD card mode only if
    // HA is configured or the daily update check is due; never in hotspot mode)
    if (wifi_mode_wake_needs_wifi(config_manager_get_wifi_op_mode(), rotation_mode, ha_configured,
                                  update_check_due)) {
        ESP_LOGI(TAG, "Initializing WiFi for %s",
                 rotation_mode == ROTATION_MODE_URL ? "URL rotation"
                 : ha_configured                    ? "HA battery post"
                                                    : "firmware update check");
        ESP_ERROR_CHECK(wifi_manager_init());

        esp_err_t wifi_err = connect_to_wifi();
        if (wifi_err == ESP_OK) {
            wifi_connected = true;
            ESP_LOGI(TAG, "WiFi connected");
        } else {
            // This wake only needs the network up front; don't leave the radio
            // retrying through the rotation and until sleep (#121).
            wifi_manager_stop_connecting();
            ESP_LOGW(TAG, "WiFi unavailable");
            // The password was rejected: say so on the panel, once, so a frame
            // that stopped updating explains why. Later wakes keep trying
            // without redrawing it, until WiFi connects again.
            if (wifi_err == ESP_FAIL && !wifi_rejected_screen_shown()) {
                ESP_LOGW(TAG, "WiFi password rejected; showing it on the panel");
                display_wifi_rejected_screen();
            }
        }
    }

    if (wifi_connected) {
        power_manager_reset_sleep_timer();

        // Check and run periodic tasks (OTA check, SNTP sync if due). When SNTP
        // actually corrects the clock it logs a "Wall-clock (SNTP sync)" line —
        // the trustworthy anchor on RTC-less boards.
        ESP_LOGI(TAG, "Checking periodic tasks...");
        periodic_tasks_check_and_run();
    }

    // Re-check now that the clock is as corrected as it will get (NTP sync
    // above may have pulled it backward on boards without an external RTC).
    early_seconds = power_manager_get_seconds_until_wake_target();
    if (!is_button_wake && early_seconds > EARLY_WAKE_TOLERANCE_SEC) {
        ESP_LOGI(TAG, "Woke %d seconds before scheduled rotation, going back to sleep",
                 early_seconds);
        power_manager_enter_sleep();
        // Won't reach here after sleep
    }

    // Whether this wake should actually rotate. Home Assistant can veto a
    // scheduled rotation (e.g. nobody home / night) via the notify response.
    bool should_rotate = true;
    bool ha_unreachable = false;
    // An install someone queued in HA while the frame slept
    bool install_requested = false;

    // URL mode without a network has nothing to do: the fetch would only
    // fail three times in a row, and the panel keeps its picture either way.
    // A scheduled wake counts it against the backoff so a frame out of WiFi
    // range stops paying for a connect attempt on every slot (#121); a
    // ROTATE press just goes back to sleep, its outcome not counted.
    if (!wifi_connected && rotation_mode == ROTATION_MODE_URL) {
        ESP_LOGW(TAG, "No network for URL rotation; keeping the current picture");
        utils_set_last_fetch_error("WiFi unavailable");
        power_manager_record_network_wake(false);
        power_manager_enter_sleep();
        // Won't reach here after sleep
    }

    // Bring the config server up before rotating so HA can reach us and the
    // notify response can carry the rotation decision.
    if (wifi_connected && ha_configured) {
        power_manager_reset_sleep_timer();
        ensure_http_server_running();

        // Piggyback the rotation decision on the online notification. The gate
        // is moot for a ROTATE button press (that always rotates), so don't ask
        // for or act on the decision there. Strictly fail-closed otherwise: WiFi
        // is up but we couldn't ask HA, so don't rotate. (A total WiFi failure
        // never reaches here, so it rotates as normal.)
        esp_err_t notify_err =
            ha_notify_online(is_button_wake ? NULL : &should_rotate, &install_requested);
        if (install_requested) {
            // Started after the rotation, or before sleeping if HA vetoed it
            ota_request_install();
        }
        if (!is_button_wake && notify_err != ESP_OK) {
            ESP_LOGW(TAG, "Could not reach Home Assistant to check rotation; skipping");
            utils_set_last_fetch_error("Could not reach Home Assistant to check rotation");
            should_rotate = false;
            ha_unreachable = true;
        }
    }

    // Honor an HA veto (timer wakes only — a ROTATE button press always rotates).
    // A veto is a valid answer from HA and clears the backoff; not reaching HA
    // at all is a network failure and arms it.
    if (!is_button_wake && !should_rotate) {
        ESP_LOGI(TAG, "Rotation skipped by Home Assistant, going back to sleep");
        power_manager_record_network_wake(!ha_unreachable);
        // A vetoed wake still installs what its daily check found -- otherwise
        // a check that always lands in a vetoed slot would never update -- or
        // what HA queued, and HA may have started an install along with the
        // veto (#170)
        ota_wake_start_pending_update();
        ota_wait_for_install(OTA_WAKE_INSTALL_MAX_SEC);
        ota_restart_if_installed();
        power_manager_enter_sleep();
        // Won't reach here after sleep
    }

    // Trigger rotation. In URL mode the result says whether the fetch
    // succeeded (a 304 counts). Local rotation always succeeds, and that is
    // deliberate even when this storage-mode wake needed WiFi for HA and
    // didn't get it: the backoff skips whole wakes, and skipping these would
    // skip pictures the frame can show from its own storage to save one
    // bounded connect attempt. The backoff only takes note on a timer wake,
    // never on a ROTATE button press.
    power_manager_reset_sleep_timer();
    rotation_trigger_t trigger =
        is_button_wake ? ROTATION_TRIGGER_ROTATE_BUTTON : ROTATION_TRIGGER_SCHEDULE;
    power_manager_record_network_wake(trigger_image_rotation(trigger) == ESP_OK);
    // Only crashes count against a firmware on trial, so getting through the
    // rotation -- picture shown, unchanged or not fetched -- is what proves it
    ota_mark_healthy();

    // Notify HA that data has been updated (after both OTA check and rotation)
    if (wifi_connected && ha_configured) {
        ha_notify_update();
    }

    // Install what HA queued, or with auto_update on, what this wake's daily
    // check found. It runs alongside the config window below and is waited for
    // before sleeping.
    if (wifi_connected) {
        ota_wake_start_pending_update();
    }

    // Keep the HTTP server up briefly so a late config change — or a server-side
    // config pull — can reach us. HA frames always get a short window; a server
    // that asked us to wait (X-Post-Rotate-Wait-Sec, meaning it wants to pull our
    // config) extends it, and gets a window even without HA — URL-mode frames
    // don't start the server before rotating, so we start it on demand here.
    int hold_sec = (wifi_connected && ha_configured) ? HA_CONFIG_WINDOW_SEC : 0;
    int server_wait = utils_get_post_rotate_wait_sec();
    if (server_wait > hold_sec) {
        hold_sec = server_wait;
    }
    if (wifi_connected && hold_sec > 0) {
        ensure_http_server_running();  // no-op if the HA path already started it
        ESP_LOGI(TAG, "HTTP server available for config sync (%d s)", hold_sec);
        vTaskDelay(pdMS_TO_TICKS(hold_sec * 1000));
        ESP_LOGI(TAG, "HTTP server window closed");
    }

    // Let a firmware install started during this wake finish: an automatic
    // one, or one HA asked for (#170)
    ota_wait_for_install(OTA_WAKE_INSTALL_MAX_SEC);
    ota_restart_if_installed();

    // Go back to sleep (offline notification sent inside power_manager_enter_sleep)
    ESP_LOGI(TAG, "Auto-rotate complete, going back to sleep");
    power_manager_enter_sleep();
    // Won't reach here after sleep
}

void app_main(void)
{
    // Check reset reason to detect crashes
    esp_reset_reason_t reset_reason = esp_reset_reason();
    const char *reset_reason_str;
    switch (reset_reason) {
    case ESP_RST_POWERON:
        reset_reason_str = "Power-on reset";
        break;
    case ESP_RST_SW:
        reset_reason_str = "Software reset";
        break;
    case ESP_RST_PANIC:
        reset_reason_str = "Exception/panic";
        break;
    case ESP_RST_INT_WDT:
        reset_reason_str = "Interrupt watchdog";
        break;
    case ESP_RST_TASK_WDT:
        reset_reason_str = "Task watchdog";
        break;
    case ESP_RST_WDT:
        reset_reason_str = "Other watchdog";
        break;
    case ESP_RST_DEEPSLEEP:
        reset_reason_str = "Deep sleep wake";
        break;
    case ESP_RST_BROWNOUT:
        reset_reason_str = "Brownout reset";
        break;
    default:
        reset_reason_str = "Unknown";
        break;
    }
    ESP_LOGI(TAG, "PhotoFrame starting...");

    // Log initial memory state
    ESP_LOGI(TAG, "Free heap: %lu bytes, Largest free block: %lu bytes", esp_get_free_heap_size(),
             heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    // NVS first (internal flash, no board dependency): firmware on trial after
    // an update counts this boot if it follows a crash, and goes back to the
    // previous firmware before any of the initialization below can crash again
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ota_trial_on_boot();

    // Initialize Board HAL
    ESP_LOGI(TAG, "Initializing Board HAL...");
    // The panel board_hal_init brings up
    panel_store_select();
    ESP_ERROR_CHECK(board_hal_init());

    // Initialize the storage subsystem (handles SD, LittleFS, MemFS fallbacks)
    ESP_LOGI(TAG, "Initializing storage subsystem...");
    ESP_ERROR_CHECK(storage_init());

    // Config and debug-log capture come up as early as possible — before the
    // external-RTC / I2C init below — so the persistent log covers the RTC path
    // and the wake decision, where a crash-then-reset is suspected (#105).
    // None of these depend on the RTC or the AXP2101 power-rail delay.
    ESP_ERROR_CHECK(config_manager_init());

    // Start mirroring console logs to storage if debug logging is enabled.
    debug_log_init();

    // Record the running build up front so every captured boot log is
    // self-identifying (which firmware/board produced these wakes).
    const esp_app_desc_t *app_desc = esp_app_get_description();
    ESP_LOGI(TAG, "Firmware: %s (board %s)", app_desc->version, BOARD_HAL_NAME);
    // Capture the reset reason in the persistent log: a scheduled wake that
    // comes up as anything other than a clean deep-sleep wake (brownout, panic,
    // watchdog, power-on) lands in normal-init instead of the rotation path.
    ESP_LOGI(TAG, "Reset reason: %s", reset_reason_str);

    // A core dump from the previous boot becomes the last-crash record. Done
    // before the RTC init below, so a crash there can't loop unrecorded.
    crash_log_capture();

    // Initialize external RTC (via HAL). Kept after debug_log_init so this — the
    // suspected #105 crash site — is captured in the persistent log.
    ESP_LOGI(TAG, "Initializing RTC...");
    esp_err_t rtc_ret = board_hal_rtc_init();
    if (rtc_ret == ESP_OK) {
        ESP_LOGI(TAG, "RTC initialized successfully");
    } else if (rtc_ret == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGI(TAG, "External RTC not supported on this board");
    } else {
        ESP_LOGW(TAG, "RTC initialization failed: %s", esp_err_to_name(rtc_ret));
    }

    // Wait for power rails to stabilize after AXP2101 initialization
    // The AXP2101 enables DC1, ALDO3, ALDO4 at 3.3V which power the SD card (if present)
    // Increase delay to ensure power is fully stable
    ESP_LOGI(TAG, "Waiting for power rails to stabilize...");
    vTaskDelay(pdMS_TO_TICKS(500));  // Increased from 200ms to 500ms

    // Always restore time from external RTC (internal RTC is inaccurate)
    ESP_LOGI(TAG, "Checking external RTC for time restoration...");
    bool time_restored = false;

    if (board_hal_rtc_is_available()) {
        time_t external_time;
        esp_err_t ret = board_hal_rtc_get_time(&external_time);
        if (ret == ESP_OK) {
            if (!rtc_written_as_utc()) {
                // First boot after updating from firmware that stored local
                // time (see rtc_clock.h): read the old contents as such, and
                // have SNTP rewrite the RTC in UTC as soon as there is a
                // network.
                external_time = rtc_clock_from_legacy_local(external_time);
                ESP_LOGW(TAG,
                         "External RTC holds local time from older firmware; "
                         "syncing SNTP to rewrite it in UTC");
                periodic_tasks_force_run(SNTP_TASK_NAME);
            }
            struct tm external_timeinfo;
            localtime_r(&external_time, &external_timeinfo);

            if (external_timeinfo.tm_year >= (2025 - 1900)) {
                // External RTC has valid time, restore it
                struct timeval tv = {.tv_sec = external_time, .tv_usec = 0};
                settimeofday(&tv, NULL);
                time_restored = true;
            } else {
                ESP_LOGW(TAG, "External RTC time invalid (year %d)",
                         external_timeinfo.tm_year + 1900);
            }
        } else {
            ESP_LOGW(TAG, "Failed to read external RTC: %s", esp_err_to_name(ret));
        }
    } else {
        ESP_LOGI(TAG, "External RTC not available, skipping time restoration");
    }

    // If external RTC failed or invalid, force SNTP sync (don't trust internal RTC)
    if (!time_restored) {
        ESP_LOGW(TAG,
                 "External RTC unavailable/invalid, will force SNTP sync after WiFi connection");
        // Force SNTP sync to run on next periodic_tasks_check_and_run()
        periodic_tasks_force_run(SNTP_TASK_NAME);
    }

    // One boot-time anchor for log correlation, whatever the source. On
    // external-RTC boards this is the true wake time; on RTC-less boards it's the
    // internal clock's (untrusted) estimate — corrected by the "SNTP sync" line
    // once NTP runs.
    log_wall_clock(time_restored ? "external RTC" : "internal, pre-sync");

    // Initialize periodic tasks system
    ESP_LOGI(TAG, "Initializing periodic tasks...");
    ESP_ERROR_CHECK(periodic_tasks_init());

    // Register SNTP sync as a daily task; a hotspot frame has no network
    if (wifi_mode_has_network(config_manager_get_wifi_op_mode())) {
        ESP_ERROR_CHECK(
            periodic_tasks_register(SNTP_TASK_NAME, sntp_sync_periodic_callback, 24 * 60 * 60));
        ESP_LOGI(TAG, "Registered SNTP sync as daily task");
    }

    ESP_ERROR_CHECK(image_processor_init());

    ESP_ERROR_CHECK(display_manager_init());

    ESP_ERROR_CHECK(processing_settings_init());

    ESP_ERROR_CHECK(color_palette_init());

    ESP_ERROR_CHECK(power_manager_init());

    ESP_ERROR_CHECK(ota_manager_init());

    ESP_ERROR_CHECK(album_manager_init());

    // A scheduled wake that installed an update restarted into it; finish that
    // wake by sleeping until the next scheduled one
    if (ota_take_sleep_after_update()) {
        ESP_LOGI(TAG, "Restarted after a firmware update during a scheduled wake, sleeping");
        power_manager_enter_sleep();
        // Won't reach here
    }

    // Check wake-up source
    wakeup_source_t wakeup_src = power_manager_get_wakeup_source();
    ESP_LOGI(TAG, "Wake-up source: %d", wakeup_src);

    switch (wakeup_src) {
    case WAKEUP_SOURCE_CLEAR_BUTTON:
        ESP_LOGI(TAG, "CLEAR button wakeup detected - clearing display and sleeping");
        display_manager_clear();      // Clear screen
        power_manager_enter_sleep();  // Go back to sleep
        // Won't reach here
        break;

    case WAKEUP_SOURCE_TIMER:
    case WAKEUP_SOURCE_ROTATE_BUTTON:
        ESP_LOGI(TAG, "Entering deep sleep wake path (timer or rotate button)");
        deep_sleep_wake_main(wakeup_src);
        // Won't reach here after sleep
        break;

    case WAKEUP_SOURCE_BOOT_BUTTON:
        ESP_LOGI(TAG, "BOOT button wakeup detected - starting WiFi and HTTP server");
        // Continue with normal initialization
        break;

    default:
        // Cold boot or other wakeup - continue with normal initialization
        break;
    }

    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(wifi_provisioning_init());

    if (!wifi_provisioning_is_provisioned()) {
        bool creds_loaded = false;

        // Try to load WiFi credentials from storage
        char sd_ssid[WIFI_SSID_MAX_LEN] = {0};
        char sd_password[WIFI_PASS_MAX_LEN] = {0};

        if (storage_read_wifi_credentials(sd_ssid, sd_password) == ESP_OK) {
            ESP_LOGI(TAG, "===========================================");
            ESP_LOGI(TAG, "WiFi credentials found on storage!");
            ESP_LOGI(TAG, "Saving to NVS and connecting...");
            ESP_LOGI(TAG, "===========================================");

            // Save credentials to NVS
            if (wifi_manager_save_credentials(sd_ssid, sd_password) == ESP_OK) {
                ESP_LOGI(TAG, "WiFi credentials saved to NVS");
                ESP_LOGI(TAG, "Restarting to connect with new credentials...");
                vTaskDelay(pdMS_TO_TICKS(2000));
                esp_restart();
                creds_loaded = true;
            } else {
                ESP_LOGE(TAG, "Failed to save WiFi credentials to NVS");
            }
        }

        // No credentials found, start captive portal provisioning
        if (!creds_loaded) {
            ESP_LOGI(TAG, "===========================================");
            ESP_LOGI(TAG, "No WiFi credentials found - Starting AP mode");
            ESP_LOGI(TAG, "===========================================");

            // Out-of-box setup: give the user more time to scan the QR code
            // and provision via the app before the device auto-sleeps.
            power_manager_set_auto_sleep_timeout(OOBE_AUTO_SLEEP_TIMEOUT_SEC);

            if (storage_has_persistent_storage()) {
                ESP_LOGI(TAG, "Option 1: Place wifi.txt on root of storage with:");
                ESP_LOGI(TAG, "  Line 1: WiFi SSID");
                ESP_LOGI(TAG, "  Line 2: WiFi Password");
                ESP_LOGI(TAG, "  Line 3: Device Name (optional, default: PhotoFrame)");
                ESP_LOGI(TAG, "  Then restart the device");
                ESP_LOGI(TAG, "===========================================");
            }
            ESP_LOGI(TAG, "Option 2: Use captive portal:");
            ESP_LOGI(TAG, "1. Scan the WiFi QR code on the screen (joins %s)", get_setup_ap_ssid());
            ESP_LOGI(TAG, "2. Open browser to: http://192.168.4.1");
            ESP_LOGI(TAG, "3. Enter your WiFi credentials");
            ESP_LOGI(TAG, "===========================================");

            ESP_ERROR_CHECK(wifi_provisioning_start_ap());

            // Show the OOBE splash screen with the WiFi QR code. After the AP
            // is up: the QR carries the hotspot password, drawn only then.
            splash_screen_display();

            while (!wifi_provisioning_is_provisioned()) {
                vTaskDelay(pdMS_TO_TICKS(1000));
            }

            // Set flag to show setup-complete screen after restart. Not for
            // the standalone hotspot: its own screen carries the join QR.
            if (config_manager_get_wifi_op_mode() == WIFI_OP_MODE_STA) {
                nvs_handle_t nvs_handle;
                if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) == ESP_OK) {
                    nvs_set_u8(nvs_handle, NVS_SETUP_COMPLETE_KEY, 1);
                    nvs_commit(nvs_handle);
                    nvs_close(nvs_handle);
                }
            }

            config_manager_set_setup_password("");
            ESP_LOGI(TAG, "Setup saved! Restarting...");
            vTaskDelay(pdMS_TO_TICKS(3000));
            esp_restart();
        }
    }

    if (config_manager_get_wifi_op_mode() == WIFI_OP_MODE_HOTSPOT) {
        start_standalone_hotspot();
        return;
    }

    esp_err_t wifi_err = connect_to_wifi();
    if (wifi_err != ESP_OK && wifi_err != ESP_ERR_TIMEOUT) {
        // Only an AP that kept rejecting the credentials gets here
        show_wifi_rejected();
    }

    // An interactive boot stays up -- a USB-powered frame indefinitely -- so
    // the link must come back by itself whenever the AP does: after a router
    // reboot, or minutes after a power cut took both down and the frame came
    // up first. A battery frame's auto-sleep timer still ends this wake.
    wifi_manager_keep_reconnecting();

    if (wifi_err == ESP_OK) {
        // Check and run periodic tasks (OTA check, SNTP sync if due)
        // Note: If RTC was invalid at boot, sntp_sync was already forced via
        // periodic_tasks_force_run()
        ESP_LOGI(TAG, "Checking periodic tasks...");
        periodic_tasks_check_and_run();

        // Start mDNS service
        ESP_ERROR_CHECK(mdns_service_init());
    } else {
        // Not reachable yet: the credentials stay, and mDNS is started now so
        // it announces as soon as an address arrives. The rest of the online
        // work runs from late_wifi_task.
        ESP_LOGW(TAG, "WiFi not reachable yet - keeping credentials, still trying");
        if (mdns_service_init() != ESP_OK) {
            ESP_LOGW(TAG, "mDNS not started; the frame is reachable by IP only");
        }
    }

    xTaskCreate(button_task, "button_task", 8192, NULL, 5, NULL);

    ESP_ERROR_CHECK(http_server_init());
    http_server_set_ready();

    ESP_LOGI(TAG, "PhotoFrame started successfully");

    if (wifi_err == ESP_OK) {
        startup_online_work();
    } else {
        // Not connected yet (timed out, or the password was rejected and is
        // retried): late_wifi_task takes over once the network is up.
        xTaskCreate(late_wifi_task, "late_wifi", 8192, NULL, 5, NULL);
    }
}
