#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#include "album_manager.h"
#include "board_hal.h"
#include "cJSON.h"
#include "clock_sync.h"
#include "color_palette.h"
#include "config.h"
#include "config_manager.h"
#include "crash_log.h"
#include "debug_log.h"
#include "display_flow.h"
#include "display_manager.h"
#include "driver/gpio.h"
#include "esp_app_desc.h"
#include "esp_bt.h"
#include "esp_heap_caps.h"
#include "esp_littlefs.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_vfs_dev.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "reset_reason.h"
#include "tailscale.h"

#ifdef CONFIG_EXT_RTC_ENABLED
#include "ext_rtc.h"
#endif

#include "ha_integration.h"
#include "heap_watch.h"
#include "http_server.h"
#include "image_processor.h"
#include "key_policy.h"
#include "mdns_service.h"
#include "memfs.h"
#include "nvs_flash.h"
#include "ota_manager.h"
#include "panel_store.h"
#include "periodic_tasks.h"
#include "power_manager.h"
#include "processing_settings.h"
#include "psram.h"
#include "rtc_clock.h"
#include "splash_screen.h"
#include "status_report.h"
#include "storage.h"
#include "utils.h"
#include "wake_policy.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"
#include "wifi_store.h"

static const char *TAG = "main";

static void log_wall_clock(const char *label);

// Set (from the lwIP task) when SNTP applies a fresh time. Waited on instead of "is the clock set",
// since after a timer wake the clock is already valid but drifted.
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

static esp_err_t sntp_sync_periodic_callback(void)
{
    ESP_LOGI(TAG, "Periodic SNTP sync triggered");

    s_sntp_time_applied = false;

    // Timezone is already set by config_manager
    esp_sntp_stop();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, config_manager_get_ntp_server());
    esp_sntp_setservername(1, "time.google.com");
    sntp_set_sync_mode(SNTP_SYNC_MODE_IMMED);
    sntp_set_time_sync_notification_cb(sntp_time_sync_notification);
    esp_sntp_init();

    // The early-wake re-check needs the corrected time in place
    const int retry_count = 10;  // ~10 seconds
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
    clock_sync_done();

    if (board_hal_rtc_is_available()) {
        esp_err_t ret = board_hal_rtc_set_time(now);
        if (ret == ESP_OK) {
            ESP_LOGI(TAG, "Updated external RTC with SNTP time");
            rtc_mark_written_as_utc();
        } else {
            ESP_LOGW(TAG, "Failed to update external RTC: %s", esp_err_to_name(ret));
        }
    }

    power_manager_reset_rotate_timer();

    return ESP_OK;
}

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

// Clears the ETag too, so the next fetch redraws the picture instead of getting
// a 304 that leaves this screen up. Returns whether the screen was drawn.
static bool display_wifi_rejected_screen(void)
{
    // From late_wifi_task, a rotation may run concurrently
    if (display_manager_lock() != ESP_OK) {
        ESP_LOGW(TAG, "Panel busy; the Wi-Fi rejected screen waits for the next try");
        return false;
    }
    splash_screen_display_wifi_rejected();
    display_manager_unlock();
    set_wifi_rejected_screen_shown(true);
    config_manager_clear_image_etag();
    return true;
}

// Bounded by attempts / WIFI_CONNECT_TIMEOUT_MS. ESP_FAIL: the AP kept rejecting the
// credentials. ESP_ERR_TIMEOUT: unreachable; follow up with keep_reconnecting() or
// stop_connecting().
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

// Drops only the credentials and hotspot mode and restarts into provisioning (also how a
// hotspot frame lets in another phone). Only on the owner's request: an AP posing as the
// network could reject the password on purpose. Does not return.
static void forget_wifi_and_reprovision(void)
{
    ESP_LOGW(TAG, "Wake key held - clearing WiFi credentials");
    wifi_store_forget();
    ESP_LOGI(TAG, "Restarting to enter provisioning mode...");
    vTaskDelay(pdMS_TO_TICKS(2000));
    esp_restart();
}

// A scheduled wake's update restarted the frame, which sleeps again at once:
// joins WiFi first, so that the status update URL gets the new version now (from
// power_manager_enter_sleep) and not at the next rotation
static void join_wifi_to_report_update(void)
{
    wifi_wake_needs_t needs = {.status_report = status_report_wanted()};
    if (wifi_mode_wake_reason(config_manager_get_wifi_op_mode(), wifi_provisioning_is_provisioned(),
                              needs) == WIFI_WAKE_OFF) {
        return;
    }
    if (wifi_manager_init() != ESP_OK) {
        return;
    }
    if (connect_to_wifi() != ESP_OK) {
        wifi_manager_stop_connecting();
        return;
    }
    if (status_report_needs_tailscale()) {
        tailscale_prepare();
        tailscale_start(true);
        status_report_wait_tailscale();
    }
}

// Whether this is the first boot after setup (NVS_SETUP_COMPLETE_KEY); clears it
static bool take_setup_complete(void)
{
    nvs_handle_t nvs_handle;
    uint8_t setup_complete = 0;
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &nvs_handle) != ESP_OK) {
        return false;
    }
    if (nvs_get_u8(nvs_handle, NVS_SETUP_COMPLETE_KEY, &setup_complete) == ESP_OK) {
        nvs_erase_key(nvs_handle, NVS_SETUP_COMPLETE_KEY);
        nvs_commit(nvs_handle);
    }
    nvs_close(nvs_handle);
    return setup_complete == 1;
}

// Network part of an interactive boot, run once WiFi has an IP: from app_main,
// or from late_wifi_task when the connect timed out. Never runs offline, so the HA
// online notification isn't sent twice.
static void startup_online_work(void)
{
    char ip_str[16];
    wifi_manager_get_ip(ip_str, sizeof(ip_str));

    const char *device_name = config_manager_get_device_name();
    char hostname[64];
    sanitize_hostname(device_name, hostname, sizeof(hostname));

    ESP_LOGI(TAG, "===========================================");
    ESP_LOGI(TAG, "Web interface available at: http://%s", ip_str);
    ESP_LOGI(TAG, "Or use: http://%s.local", hostname);
    ESP_LOGI(TAG, "===========================================");

    if (take_setup_complete()) {
        ESP_LOGI(TAG, "First boot after provisioning — showing setup complete screen");
        splash_screen_display_setup_complete(hostname);
        // The photo is off the panel: a 304 for its ETag must not keep this up
        config_manager_clear_image_etag();
    }

    // No rotation gate on this path; an install queued in HA is honored
    ESP_LOGI(TAG, "Sending online notification to Home Assistant");
    ota_request_t request = {0};
    status_report_awake();
    ha_notify_online(NULL, &request);

    // Delay OTA check to avoid competing with boot-time network activity
    vTaskDelay(pdMS_TO_TICKS(10000));
    if (request.channel.generation) {
        ota_install_requested(&request);
    } else {
        ota_check_for_update_automatic();
    }
}

// Once a boot; the credentials stay and wifi_manager retries them every minute
static void show_wifi_rejected(void)
{
    static bool shown = false;
    ESP_LOGW(TAG,
             "WiFi password rejected; keeping it and retrying. Hold the %s to set up WiFi again",
             BOARD_HAL_WAKEUP_KEY_NAME);
    if (!shown) {
        shown = display_wifi_rejected_screen();
    }
}

static void late_wifi_task(void *arg)
{
    // A link that dropped again before this task ran can still have woken it
    do {
        EventBits_t bits =
            xEventGroupWaitBits(wifi_manager_get_event_group(), WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
                                pdFALSE, pdFALSE, portMAX_DELAY);
        if ((bits & WIFI_FAIL_BIT) && !wifi_manager_is_connected()) {
            // Retries only pause on a rejected password; wifi_manager resumes them a
            // minute later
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
    tailscale_start(false);
    startup_online_work();
    vTaskDelete(NULL);
}

static void blink_led(board_hal_led_t led, int times)
{
    for (int i = 0; i < times; i++) {
        board_hal_led_set(led, true);
        vTaskDelay(pdMS_TO_TICKS(150));
        board_hal_led_set(led, false);
        vTaskDelay(pdMS_TO_TICKS(150));
    }
}

// A long press of KEY: Home Assistant's KEY event fires (heart back). Green
// blinks twice once HA has it, red once if it couldn't be reached.
static void send_key_long_press(void)
{
    esp_err_t err = ha_notify_key_long_press();
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "KEY long press sent to Home Assistant");
        blink_led(BOARD_HAL_LED_ACTIVITY, 2);
    } else {
        ESP_LOGW(TAG, "KEY long press not sent: %s", esp_err_to_name(err));
        blink_led(BOARD_HAL_LED_POWER, 1);
    }
}

// Woken by KEY and it's still down: a long hold only tells Home Assistant and
// goes back to sleep without a redraw; a short one returns to rotate as ever.
static void handle_key_wake(void)
{
    if (BOARD_HAL_ROTATE_KEY == GPIO_NUM_NC || !ha_is_configured()) {
        return;
    }
    key_wake_kind_t kind;
    while ((kind = key_wake_kind(gpio_get_level(BOARD_HAL_ROTATE_KEY) == 0,
                                 (uint32_t) (esp_timer_get_time() / 1000))) == KEY_WAKE_PENDING) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    if (kind != KEY_WAKE_LONG) {
        return;
    }
    ESP_LOGI(TAG, "KEY held at wake: long press");
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, true);  // "got it, let go"
    ESP_ERROR_CHECK(wifi_manager_init());
    bool connected = connect_to_wifi() == ESP_OK;
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);
    if (connected) {
        send_key_long_press();
    } else {
        wifi_manager_stop_connecting();
        ESP_LOGW(TAG, "No WiFi for the KEY long press");
        blink_led(BOARD_HAL_LED_POWER, 1);
    }
    // A key still held would wake the frame again at once
    for (int i = 0; i < 100 && gpio_get_level(BOARD_HAL_ROTATE_KEY) == 0; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    power_manager_enter_sleep();
}

static void button_task(void *arg)
{
    bool last_boot_state = 1;  // released, so an NC key never triggers
    uint32_t boot_press_time = 0;
    if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
        last_boot_state = gpio_get_level(BOARD_HAL_WAKEUP_KEY);
        // Count a hold from now, or a press spanning this task's start would
        // open WiFi setup
        boot_press_time = xTaskGetTickCount();
    }

    // A BLE pulse may still be holding the button when this task starts.
    // Require a new press for WiFi setup, even if the sender disconnected.
    bt_wake_config_t bt = config_manager_get_bt_wake();
    bool wait_release = wake_policy_bt_route(bt.enabled, bt.gpio, BOARD_HAL_WAKEUP_KEY,
                                             !last_boot_state) == BT_WAKE_WAIT_RELEASE;

    bool last_key_state = 1;
    if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
        last_key_state = gpio_get_level(BOARD_HAL_ROTATE_KEY);
    }

    bool current_boot_state, current_key_state;
    uint32_t key_press_time = 0;
    bool key_long_lit = false;  // the green LED says a long press is reached

    while (1) {
#ifdef BOARD_HAL_COMPANION_POWER
        switch (board_hal_take_request()) {
        case BOARD_HAL_REQUEST_SLEEP:
            // The power goes, so let an install finish
            ota_wait_for_install(OTA_WAKE_INSTALL_MAX_SEC);
            power_manager_enter_sleep();
            break;
        case BOARD_HAL_REQUEST_WIFI_SETUP:
            forget_wifi_and_reprovision();
            break;
        case BOARD_HAL_REQUEST_NONE:
            break;
        }
#endif

        if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
            current_boot_state = gpio_get_level(BOARD_HAL_WAKEUP_KEY);

            if (wait_release) {
                wait_release = !current_boot_state;
            } else if (current_boot_state == 0 && last_boot_state == 1) {
                boot_press_time = xTaskGetTickCount();
            } else if (current_boot_state == 0 && last_boot_state == 0 &&
                       (xTaskGetTickCount() - boot_press_time) * portTICK_PERIOD_MS >=
                           WIFI_SETUP_HOLD_MS) {
                // Held: open setup now, without waiting for the release
                forget_wifi_and_reprovision();
            } else if (current_boot_state == 1 && last_boot_state == 0) {
                uint32_t duration = (xTaskGetTickCount() - boot_press_time) * portTICK_PERIOD_MS;

                if (duration > 50 && duration < 3000) {
                    ESP_LOGI(TAG, "%s pressed, resetting sleep timer", BOARD_HAL_WAKEUP_KEY_NAME);
                    power_manager_reset_sleep_timer();
                }
            }
            last_boot_state = current_boot_state;
        }

        if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
            current_key_state = gpio_get_level(BOARD_HAL_ROTATE_KEY);

            uint32_t held = (xTaskGetTickCount() - key_press_time) * portTICK_PERIOD_MS;
            if (current_key_state == 0 && last_key_state == 1) {
                key_press_time = xTaskGetTickCount();
            } else if (current_key_state == 0 && last_key_state == 0) {
                // Light green while the hold counts as a long press
                bool lit = ha_is_configured() && key_press_kind(held) == KEY_PRESS_LONG;
                if (lit != key_long_lit) {
                    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, lit);
                    key_long_lit = lit;
                }
            } else if (current_key_state == 1 && last_key_state == 0) {
                if (key_long_lit) {
                    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);
                    key_long_lit = false;
                }
                key_press_kind_t kind = key_press_kind(held);
                // Without Home Assistant a long press rotates, as it always did
                if (kind == KEY_PRESS_LONG && !ha_is_configured()) {
                    kind = held < 3000 ? KEY_PRESS_SHORT : KEY_PRESS_IGNORED;
                }
                if (kind == KEY_PRESS_SHORT) {
                    ESP_LOGI(TAG, "Key button pressed, triggering rotation");
                    power_manager_reset_sleep_timer();
                    trigger_image_rotation(ROTATION_TRIGGER_ROTATE_BUTTON);
                    ha_notify_update();
                } else if (kind == KEY_PRESS_LONG) {
                    ESP_LOGI(TAG, "Key button held, telling Home Assistant");
                    power_manager_reset_sleep_timer();
                    send_key_long_press();
                }
            }
            last_key_state = current_key_state;
        }

        if (BOARD_HAL_CLEAR_KEY != GPIO_NUM_NC) {
            bool current_clear_state = gpio_get_level(BOARD_HAL_CLEAR_KEY);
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
                    config_manager_clear_image_etag();
                    ha_notify_update();
                }
            }
            last_clear_state = current_clear_state;
        }

        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

// Idempotent, so both the pre-rotation HA path and the config window can call it.
// Deep sleep reboots the app, so the guard resets each wake.
static void ensure_http_server_running(void)
{
    static bool started = false;
    if (started) {
        return;
    }
    ESP_ERROR_CHECK(mdns_service_init());
    ESP_ERROR_CHECK(http_server_init());
    http_server_set_ready();
    started = true;
    ESP_LOGI(TAG, "HTTP server started");
}

// ESP_LOG timestamps reset every boot; this is a real-time anchor to correlate
// each wake's logs with server / HA logs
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

// A hotspot session ends in sleep: put the photo back if the join QR is still up
static void restore_photo_before_sleep(void)
{
    if (display_manager_is_overdrawn() && display_manager_show_last() != ESP_OK) {
        // The join QR was up either way, not the URL's picture
        display_manager_rotate_from_storage(
            config_manager_get_schedule_sequential(config_manager_get_schedule_at(time(NULL))));
        config_manager_clear_image_etag();
    }
    config_manager_set_hotspot_qr_pending(false);
}

// A QR that failed to draw stays pending for the next start
static void show_hotspot_qr(void)
{
    // A frame that stays awake may rotate meanwhile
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

// Before the frame can sleep: the app finds and wakes it by this name
static void name_wake_radio(bool setup)
{
#ifdef BOARD_HAL_COMPANION_POWER
    char name[12];
    wake_policy_radio_name(name, get_setup_ap_ssid(), setup);
    board_hal_set_bt_wake_name(name);
#endif
}

// Standalone hotspot mode (#90), on a wake-key wake or power-on: the full web UI on the
// frame's own WPA2 hotspot, the picture left up so phones that joined before rejoin. A
// password not shown yet goes up as a join QR until the session ends. No time sync, Home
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
    bool would_lose_picture = wifi_mode_would_lose_picture(storage_has_persistent_storage());
    ESP_LOGI(TAG, "Hotspot join QR: new password %d, pending %d, would lose the picture %d",
             new_password, pending, would_lose_picture);
    bool still_pending =
        wifi_mode_show_hotspot_qr(new_password, pending, would_lose_picture, show_hotspot_qr);
    if (still_pending != pending) {
        config_manager_set_hotspot_qr_pending(still_pending);
    }
    if (wifi_mode_show_hotspot_setup_complete(take_setup_complete(), still_pending) &&
        display_manager_lock() == ESP_OK) {
        splash_screen_display_hotspot_complete();
        display_manager_unlock();
        config_manager_clear_image_etag();
    }

    xTaskCreate(button_task, "button_task", 8192, NULL, 5, NULL);
    ESP_ERROR_CHECK(http_server_init());
    http_server_set_ready();
    ESP_LOGI(TAG, "Hotspot %s up: web UI on http://192.168.4.1", get_setup_ap_ssid());
}

void deep_sleep_wake_main(wakeup_source_t wakeup_src)
{
    bool is_button_wake = (wakeup_src == WAKEUP_SOURCE_ROTATE_BUTTON);
    if (is_button_wake) {
        handle_key_wake();  // doesn't return after a long press
    }
    // An automatic update waits until after the rotation; one installed during this
    // wake takes effect with its deep sleep
    ota_defer_to_wake();
    // The schedule slot's own source (#180): a storage slot needs no WiFi
    // Decided once, so WiFi and the rotation agree across a slot boundary
    // A timer wake's slot, which a drifting clock may read past
    const time_t wake_time = power_manager_get_rotation_time();
    rotation_mode_t rotation_mode = config_manager_get_rotation_mode_at(wake_time, NULL);
    bool ha_configured = ha_is_configured();
    bool wifi_connected = false;

    // Before spending power on WiFi; boards without an external RTC only catch
    // an early wake in the re-check after NTP sync below.
    int early_seconds = power_manager_get_seconds_until_wake_target();
    if (!is_button_wake && early_seconds > EARLY_WAKE_TOLERANCE_SEC) {
        ESP_LOGI(TAG, "Woke %d seconds before scheduled rotation, going back to sleep",
                 early_seconds);
        power_manager_enter_sleep();
    }
    if (rotation_mode == ROTATION_MODE_URL && power_manager_url_slot_held(wake_time)) {
        ESP_LOGI(TAG, "URL slot still held by the network backoff, going back to sleep");
        power_manager_enter_sleep();
    }

    // The daily update check needs the network even when nothing else does
    bool update_check_due = config_manager_get_auto_update() && ota_should_check_daily();

    wifi_wake_needs_t needs = {
        .url_rotation = rotation_mode == ROTATION_MODE_URL,
        .home_assistant = ha_configured,
        .status_report = status_report_wanted(),
        .update_check = update_check_due,
        .clock_sync = clock_sync_due(),
    };
    wifi_wake_reason_t wifi_reason = wifi_mode_wake_reason(
        config_manager_get_wifi_op_mode(), wifi_provisioning_is_provisioned(), needs);

    if (wifi_reason != WIFI_WAKE_OFF) {
        if (needs.clock_sync) {
            clock_sync_begin();
        }
        ESP_LOGI(TAG, "Initializing WiFi for %s", wifi_mode_wake_reason_name(wifi_reason));
        ESP_ERROR_CHECK(wifi_manager_init());

        esp_err_t wifi_err = connect_to_wifi();
        if (wifi_err == ESP_OK) {
            wifi_connected = true;
            ESP_LOGI(TAG, "WiFi connected");
        } else {
            // Don't leave the radio retrying until sleep (#121)
            wifi_manager_stop_connecting();
            ESP_LOGW(TAG, "WiFi unavailable");
            // Shown once, so a frame that stopped updating explains why; later wakes
            // keep trying without redrawing it until WiFi connects again
            if (wifi_mode_wake_shows_rejected(wifi_reason, wifi_err == ESP_FAIL,
                                              wifi_rejected_screen_shown())) {
                ESP_LOGW(TAG, "WiFi password rejected; showing it on the panel");
                display_wifi_rejected_screen();
            }
        }
    }

    if (wifi_connected) {
        power_manager_reset_sleep_timer();

        ESP_LOGI(TAG, "Checking periodic tasks...");
        periodic_tasks_check_and_run();
    }

    // Re-check now that NTP may have corrected the clock
    early_seconds = power_manager_get_seconds_until_wake_target();
    if (!is_button_wake && early_seconds > EARLY_WAKE_TOLERANCE_SEC) {
        ESP_LOGI(TAG, "Woke %d seconds before scheduled rotation, going back to sleep",
                 early_seconds);
        power_manager_enter_sleep();
    }

    bool status_by_tailscale = wifi_connected && status_report_needs_tailscale();
    if (status_by_tailscale ||
        tailscale_wake_needed(wifi_connected, rotation_mode, wake_time, ha_configured)) {
        tailscale_prepare();
        tailscale_start(true);
    }

    // Home Assistant can veto a scheduled rotation via the notify response
    bool should_rotate = true;
    bool ha_unreachable = false;
    // An install queued in HA while the frame slept
    ota_request_t request = {0};

    // URL mode without a network has nothing to do; it counts against the backoff so a
    // frame out of WiFi range stops paying for a connect every slot (#121). A ROTATE
    // press isn't counted.
    if (!wifi_connected && rotation_mode == ROTATION_MODE_URL) {
        ESP_LOGW(TAG, "No network for URL rotation; keeping the current picture");
        utils_set_last_fetch_error("WiFi unavailable");
        power_manager_record_network_wake(false);
        power_manager_enter_sleep();
    }

    // Up before rotating so HA can reach us
    if (wifi_connected && ha_configured) {
        power_manager_reset_sleep_timer();
        ensure_http_server_running();

        // A ROTATE press always rotates. Otherwise fail closed: WiFi is up but HA
        // couldn't be asked, so don't rotate. (No WiFi at all rotates as normal.)
        esp_err_t notify_err = ha_notify_online(is_button_wake ? NULL : &should_rotate, &request);
        if (!is_button_wake && notify_err != ESP_OK) {
            ESP_LOGW(TAG, "Could not reach Home Assistant to check rotation; skipping");
            utils_set_last_fetch_error("Could not reach Home Assistant to check rotation");
            should_rotate = false;
            ha_unreachable = true;
        }
    }

    // A veto is a valid answer and clears the backoff; not reaching HA arms it.
    // Only for a URL slot: storage slots aren't held back by it (#180)
    if (!is_button_wake && !should_rotate) {
        ESP_LOGI(TAG, "Rotation skipped by Home Assistant, going back to sleep");
        if (rotation_mode == ROTATION_MODE_URL) {
            power_manager_record_network_wake(!ha_unreachable);
        }
        if (!ha_unreachable) {
            // Everything but the picture got done: proof enough, or a frame HA keeps
            // vetoing would stay on trial, which refuses every install
            ota_mark_healthy();
        }
        // Still install what the daily check found (or a check always landing in a
        // vetoed slot would never update) or what HA queued with the veto (#170)
        ota_wake_start_pending_update(&request);
        ota_wait_for_install(OTA_WAKE_INSTALL_MAX_SEC);
        ota_restart_if_installed();
        if (status_by_tailscale) {
            status_report_wait_tailscale();
        }
        power_manager_enter_sleep();
    }

    // In URL mode the result is whether the fetch succeeded (a 304 counts). A storage
    // slot says nothing about the URL and isn't held back by the backoff, so it leaves
    // it alone. A ROTATE press isn't counted.
    power_manager_reset_sleep_timer();
    rotation_trigger_t trigger =
        is_button_wake ? ROTATION_TRIGGER_ROTATE_BUTTON : ROTATION_TRIGGER_SCHEDULE;
    esp_err_t rotated = trigger_image_rotation_at(trigger, wake_time);
    if (rotation_mode == ROTATION_MODE_URL) {
        power_manager_record_network_wake(rotated == ESP_OK);
    }
    // Only crashes count against a firmware on trial, so getting through the rotation
    // proves it
    ota_mark_healthy();

    if (wifi_connected && ha_configured) {
        ha_notify_update();
    }
    // Connected during the rotation, most likely; the report itself won't wait
    if (status_by_tailscale) {
        status_report_wait_tailscale();
    }

    // What HA queued, or with auto_update on, what the daily check found. Runs
    // alongside the config window below and is waited for before sleeping.
    if (wifi_connected) {
        ota_wake_start_pending_update(&request);
    }

    // A short window for late config changes; a server's X-Post-Rotate-Wait-Sec (it
    // wants to pull our config) extends it, and opens one even without HA, as URL-mode
    // frames don't start the server before rotating.
    int hold_sec = (wifi_connected && ha_configured) ? HA_CONFIG_WINDOW_SEC : 0;
    int server_wait = utils_get_post_rotate_wait_sec();
    if (server_wait > hold_sec) {
        hold_sec = server_wait;
    }
    if (wifi_connected && hold_sec > 0) {
        ensure_http_server_running();
        ESP_LOGI(TAG, "HTTP server available for config sync (%d s)", hold_sec);
        vTaskDelay(pdMS_TO_TICKS(hold_sec * 1000));
        ESP_LOGI(TAG, "HTTP server window closed");
    }

    // Let an install started during this wake finish (#170)
    ota_wait_for_install(OTA_WAKE_INSTALL_MAX_SEC);
    ota_restart_if_installed();

    // The HA offline notification is sent inside power_manager_enter_sleep
    ESP_LOGI(TAG, "Auto-rotate complete, going back to sleep");
    power_manager_enter_sleep();
}

void app_main(void)
{
    esp_reset_reason_t reset_reason = esp_reset_reason();
    heap_watch_start(reset_reason == ESP_RST_PANIC);
    const char *reset_reason_str = reset_reason_name(reset_reason);
    ESP_LOGI(TAG, "PhotoFrame starting...");
    cJSON_InitHooks(&(cJSON_Hooks){.malloc_fn = psram_malloc, .free_fn = free});

    ESP_LOGI(TAG, "Free heap: %lu bytes, Largest free block: %lu bytes", esp_get_free_heap_size(),
             heap_caps_get_largest_free_block(MALLOC_CAP_8BIT));

    // NVS first (internal flash, no board dependency), so firmware on trial can roll
    // back after a crash before the initialization below can crash again
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);
    ota_trial_on_boot();

    ESP_LOGI(TAG, "Initializing Board HAL...");
    // Selects the panel board_hal_init brings up
    panel_store_select();
    ESP_ERROR_CHECK(board_hal_init());

    ESP_LOGI(TAG, "Initializing storage subsystem...");
    ESP_ERROR_CHECK(storage_init());
    display_flow_clean_at_boot();

    // Debug-log capture starts before the RTC init so the log covers the RTC
    // path and the wake decision (#105). None of this needs the RTC or rail delay.
    ESP_ERROR_CHECK(config_manager_init());
    // Reopening setup always reboots. Give the controller RAM back to WiFi
    // on configured boots, including scheduled wakes and standalone hotspot.
    bool provisioned = wifi_provisioning_is_provisioned();
    if (provisioned) {
        ESP_ERROR_CHECK_WITHOUT_ABORT(esp_bt_mem_release(ESP_BT_MODE_BTDM));
    }
    tailscale_boot();

    debug_log_init();

    const esp_app_desc_t *app_desc = esp_app_get_description();
    ESP_LOGI(TAG, "Firmware: %s (board %s)", app_desc->version, BOARD_HAL_NAME);
    // A scheduled wake that isn't a clean deep-sleep wake lands in normal init
    ESP_LOGI(TAG, "Reset reason: %s", reset_reason_str);

    // The previous boot's core dump becomes the last-crash record. Before the RTC
    // init (the suspected #105 crash site), so a crash there can't loop unrecorded.
    crash_log_capture();

    ESP_LOGI(TAG, "Initializing RTC...");
    esp_err_t rtc_ret = board_hal_rtc_init();
    if (rtc_ret == ESP_OK) {
        ESP_LOGI(TAG, "RTC initialized successfully");
    } else if (rtc_ret == ESP_ERR_NOT_SUPPORTED) {
        ESP_LOGI(TAG, "External RTC not supported on this board");
    } else {
        ESP_LOGW(TAG, "RTC initialization failed: %s", esp_err_to_name(rtc_ret));
    }

    // The AXP2101's DC1/ALDO3/ALDO4 3.3V rails powering the SD card need time to
    // stabilize; 200 ms wasn't enough
    ESP_LOGI(TAG, "Waiting for power rails to stabilize...");
    vTaskDelay(pdMS_TO_TICKS(500));

    // The internal RTC is inaccurate
    ESP_LOGI(TAG, "Checking external RTC for time restoration...");
    bool time_restored = false;

    if (board_hal_rtc_is_available()) {
        time_t external_time;
        esp_err_t ret = board_hal_rtc_get_time(&external_time);
        if (ret == ESP_OK) {
            if (!rtc_written_as_utc()) {
                // Older firmware stored local time (see rtc_clock.h); have SNTP
                // rewrite it in UTC
                external_time = rtc_clock_from_legacy_local(external_time);
                ESP_LOGW(TAG,
                         "External RTC holds local time from older firmware; "
                         "syncing SNTP to rewrite it in UTC");
                periodic_tasks_force_run(SNTP_TASK_NAME);
            }
            struct tm external_timeinfo;
            localtime_r(&external_time, &external_timeinfo);

            if (external_timeinfo.tm_year >= (2025 - 1900)) {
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

    const bool time_estimated = power_manager_restore_clock();

    if (!time_restored) {
        ESP_LOGW(TAG,
                 "External RTC unavailable/invalid, will force SNTP sync after WiFi connection");
        periodic_tasks_force_run(SNTP_TASK_NAME);
    }

    // Untrusted on RTC-less boards until the "SNTP sync" line
    log_wall_clock(time_restored    ? "external RTC"
                   : time_estimated ? "companion alarm, pre-sync"
                                    : "internal, pre-sync");

    ESP_LOGI(TAG, "Initializing periodic tasks...");
    ESP_ERROR_CHECK(periodic_tasks_init());

    // A hotspot frame has no network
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
        join_wifi_to_report_update();
        power_manager_enter_sleep();
    }

    if (power_manager_woke_on_low_battery()) {
        ESP_LOGW(TAG, "Woken for a low battery, going back to sleep");
        power_manager_enter_sleep();
    }

    wakeup_source_t wakeup_src = power_manager_get_wakeup_source();
    ESP_LOGI(TAG, "Wake-up source: %d", wakeup_src);
    // Older firmware may have run since a reset, never since a deep sleep
    if (wakeup_src == WAKEUP_SOURCE_NONE) {
        config_manager_note_reset_boot();
    }

    switch (wakeup_src) {
    case WAKEUP_SOURCE_CLEAR_BUTTON:
        ESP_LOGI(TAG, "CLEAR button wakeup detected - clearing display and sleeping");
        display_manager_clear();
        config_manager_clear_image_etag();
        power_manager_enter_sleep();
        break;

    case WAKEUP_SOURCE_TIMER:
    case WAKEUP_SOURCE_ROTATE_BUTTON:
        ESP_LOGI(TAG, "Entering deep sleep wake path (timer or rotate button)");
        deep_sleep_wake_main(wakeup_src);
        break;

    case WAKEUP_SOURCE_BOOT_BUTTON:
        ESP_LOGI(TAG, "%s wakeup detected - starting WiFi and HTTP server",
                 BOARD_HAL_WAKEUP_KEY_NAME);
        break;

    default:
        break;
    }

    ESP_ERROR_CHECK(wifi_manager_init());
    ESP_ERROR_CHECK(wifi_provisioning_init());

    if (!provisioned) {
        bool creds_loaded = false;

        char sd_ssid[WIFI_SSID_MAX_LEN] = {0};
        char sd_password[WIFI_PASS_MAX_LEN] = {0};

        // Not after the wake-key hold: the owner asked for setup
        if (wifi_store_sd_import_allowed() &&
            storage_read_wifi_credentials(sd_ssid, sd_password) == ESP_OK) {
            ESP_LOGI(TAG, "===========================================");
            ESP_LOGI(TAG, "WiFi credentials found on storage!");
            ESP_LOGI(TAG, "Saving to NVS and connecting...");
            ESP_LOGI(TAG, "===========================================");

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

        if (!creds_loaded) {
            ESP_LOGI(TAG, "===========================================");
            ESP_LOGI(TAG, "No WiFi credentials found - Starting AP mode");
            ESP_LOGI(TAG, "===========================================");

            // More time to scan the QR code and provision before auto-sleep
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
            name_wake_radio(true);

            // After the AP is up, since the QR carries the password it draws
            splash_screen_display();

            while (!wifi_provisioning_is_provisioned()) {
                vTaskDelay(pdMS_TO_TICKS(1000));
            }

            // Setup-complete screen after the restart, in either mode
            wifi_store_setup_done();
            ESP_LOGI(TAG, "Setup saved! Restarting...");
            vTaskDelay(pdMS_TO_TICKS(3000));
            esp_restart();
        }
    }

    name_wake_radio(false);

    if (config_manager_get_wifi_op_mode() == WIFI_OP_MODE_HOTSPOT) {
        start_standalone_hotspot();
        return;
    }

    esp_err_t wifi_err = connect_to_wifi();
    if (wifi_err != ESP_OK && wifi_err != ESP_ERR_TIMEOUT) {
        // Only an AP that kept rejecting the credentials gets here
        show_wifi_rejected();
    }

    // An interactive boot may stay up indefinitely (USB power), so the link must come
    // back whenever the AP does: a router reboot, or a power cut where the frame came
    // up first. A battery frame's auto-sleep timer still ends this wake.
    wifi_manager_keep_reconnecting();
    tailscale_prepare();

    if (wifi_err == ESP_OK) {
        ESP_LOGI(TAG, "Checking periodic tasks...");
        periodic_tasks_check_and_run();

        ESP_ERROR_CHECK(mdns_service_init());
    } else {
        // mDNS starts now so it announces as soon as an address arrives; the rest
        // of the online work runs from late_wifi_task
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
        tailscale_start(false);
        startup_online_work();
    } else {
        xTaskCreate(late_wifi_task, "late_wifi", 8192, NULL, 5, NULL);
    }
}
