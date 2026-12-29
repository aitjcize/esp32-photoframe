#include "power_manager.h"

#include <driver/gpio.h>
#include <driver/rtc_io.h>
#include <esp_log.h>
#include <esp_pm.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <esp_wifi.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <nvs.h>
#include <nvs_flash.h>
#include <stdatomic.h>
#include <sys/time.h>
#include <time.h>

#include "board_hal.h"
#include "config.h"
#include "config_manager.h"
#include "debug_log.h"
#include "display_guard.h"
#include "ha_integration.h"
#include "heap_log.h"
#include "heap_watch.h"
#include "network_backoff.h"
#include "periodic_tasks.h"
#include "status_report.h"
#include "storage.h"
#include "utils.h"
#include "wake_policy.h"
#include "wake_scheduler.h"
#include "wifi_manager.h"

#ifdef BOARD_HAL_COMPANION_POWER
static const wake_scheduler_t *const scheduler = &wake_scheduler_companion;
#else
static const wake_scheduler_t *const scheduler = &wake_scheduler_rtc;
#endif

// Its network backoff (#121) counts failed unattended wakes and holds the next
// try, anchored at the failure, not recomputed at each sleep, so an early-wake
// re-sleep can't push the schedule out again.

// Boundary this timer wake targeted, to detect a wake that RTC drift made early:
// if a clock correction shows it is still ahead, the caller re-sleeps until then.
static time_t wake_target_boundary = 0;

static const char *TAG = "power_manager";

#define CPU_MAX_MHZ 160
#define CPU_MIN_MHZ 40
#ifdef CONFIG_IDF_TARGET_ESP32C5
// Otherwise its radio falls silent, see sdkconfig.defaults.esp32c5
_Static_assert(CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ == CPU_MAX_MHZ, "one CPU clock source only");
#endif

// Button wake routing: on the ESP32-S3 every button is an EXT1 "any low" source.
// The original ESP32's EXT1 only does "all low" or "any high", so its boards
// (M5Paper) put the wake key on EXT0 and the rotate key alone on EXT1; the clear
// key can't wake (no third wake unit).
#ifdef BOARD_HAL_WAKEUP_KEY_USE_EXT0
#define WAKEUP_KEY_ON_EXT0 1
#else
#define WAKEUP_KEY_ON_EXT0 0
#endif

#ifdef BOARD_HAL_EXT1_KEYS_ARE_ALL_LOW
// Single-pin mask, so "all low" equals "any low"
#define EXT1_WAKEUP_MODE ESP_EXT1_WAKEUP_ALL_LOW
#define CLEAR_KEY_CAN_WAKE 0
#else
#define EXT1_WAKEUP_MODE ESP_EXT1_WAKEUP_ANY_LOW
#define CLEAR_KEY_CAN_WAKE 1
#endif

static bool pin_can_wake(int gpio)
{
    return esp_sleep_is_valid_wakeup_gpio((gpio_num_t) gpio);
}

static uint64_t ext1_button_mask(void)
{
    uint64_t mask =
        wake_policy_ext1_mask(BOARD_HAL_WAKEUP_KEY, BOARD_HAL_ROTATE_KEY, BOARD_HAL_CLEAR_KEY,
                              WAKEUP_KEY_ON_EXT0, CLEAR_KEY_CAN_WAKE);
    return wake_policy_wakeable_pins(mask, pin_can_wake);
}

static TaskHandle_t sleep_timer_task_handle = NULL;
static TaskHandle_t rotation_timer_task_handle = NULL;
static int64_t next_sleep_time = 0;  // esp_timer time, us
static uint32_t auto_sleep_timeout_sec = AUTO_SLEEP_TIMEOUT_SEC;
static wakeup_source_t wakeup_source = WAKEUP_SOURCE_NONE;
static int64_t next_rotation_time = 0;  // esp_timer time, us
static uint64_t ext1_wakeup_pin_mask = 0;

static void rotation_timer_task(void *arg)
{
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
        status_report_tick();

        // Rotate actively only while the device stays awake
        bool should_use_active_rotation =
            board_hal_is_usb_connected() || !config_manager_get_deep_sleep_enabled();

        if (!should_use_active_rotation) {
            continue;
        }

        if (config_manager_get_auto_rotate()) {
            int64_t now = esp_timer_get_time();

            if (next_rotation_time == 0) {
                int seconds_until_next = get_seconds_until_next_wakeup();

                next_rotation_time = now + (seconds_until_next * 1000000LL);
                const char *reason =
                    board_hal_is_usb_connected() ? "USB powered" : "deep sleep disabled";
                ESP_LOGI(TAG, "Active rotation scheduled in %d seconds (%s, %s)",
                         seconds_until_next, "cron", reason);
            } else if (now >= next_rotation_time) {
                const char *reason =
                    board_hal_is_usb_connected() ? "USB powered" : "deep sleep disabled";
                ESP_LOGI(TAG, "Active rotation triggered (%s)", reason);

                trigger_image_rotation(ROTATION_TRIGGER_SCHEDULE);
                ha_notify_update();

                int seconds_until_next = get_seconds_until_next_wakeup();

                next_rotation_time = esp_timer_get_time() + (seconds_until_next * 1000000LL);
                ESP_LOGI(TAG, "Next rotation scheduled in %d seconds (%s)", seconds_until_next,
                         "cron");
            }
        } else {
            next_rotation_time = 0;
        }
    }
}

static void sleep_timer_task(void *arg)
{
    int64_t last_blink_time = 0;
    int64_t last_log_time = 0;

    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));

        // Disable modem power save only when someone may be looking (BOOT/cold-boot
        // wake on a deep-sleep frame, or external power); full RX costs ~60-70mA.
        bool usb_powered = board_hal_is_usb_connected();
        wifi_manager_set_performance_mode(wake_policy_wifi_performance(
            config_manager_get_deep_sleep_enabled(), wakeup_source, usb_powered));

#ifndef DEBUG_DEEP_SLEEP_WAKE
        if (usb_powered) {
            // So the countdown starts fresh, not expired, when USB is unplugged
            next_sleep_time = 0;
            continue;
        }
#endif

        if (config_manager_get_deep_sleep_enabled()) {
            int64_t now = esp_timer_get_time();

            if (next_sleep_time == 0) {
                next_sleep_time = now + ((int64_t) auto_sleep_timeout_sec * 1000000LL);
                last_blink_time = now;
                last_log_time = now;
                ESP_LOGI(TAG, "Auto-sleep timer started, will sleep in %lu seconds",
                         (unsigned long) auto_sleep_timeout_sec);
            }

            int64_t remaining_us = next_sleep_time - now;
            int32_t remaining_sec = (int32_t) (remaining_us / 1000000LL);

            if (remaining_sec > 0) {
                if ((now - last_blink_time) >= 10000000LL) {
                    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, true);
                    vTaskDelay(pdMS_TO_TICKS(200));
                    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);
                    last_blink_time = now;
                }

                if ((now - last_log_time) >= 30000000LL) {
                    ESP_LOGI(TAG, "Auto-sleep countdown: %ld seconds remaining", remaining_sec);
                    last_log_time = now;
                }
            } else {
                ESP_LOGI(TAG, "Sleep timeout reached, entering deep sleep");
                power_manager_enter_sleep();
            }
        } else {
            next_sleep_time = 0;
        }
    }
}

static void power_manager_enable_auto_light_sleep(void)
{
    esp_pm_config_t pm_config = {
        .max_freq_mhz = CPU_MAX_MHZ,
        .min_freq_mhz = CPU_MIN_MHZ,
#ifdef BOARD_HAL_DISABLE_AUTO_LIGHT_SLEEP
        // Light sleep disturbs this board's shared panel/SD SPI bus mid-transaction
        // and corrupts SD reads; keep only frequency scaling.
        .light_sleep_enable = false,
#else
        .light_sleep_enable = true,
#endif
    };

    esp_err_t pm_ret = esp_pm_configure(&pm_config);
    if (pm_ret == ESP_OK) {
        ESP_LOGI(TAG, "Power management configured (CPU: %dMHz -> %dMHz, light sleep %s)",
                 pm_config.max_freq_mhz, pm_config.min_freq_mhz,
                 pm_config.light_sleep_enable ? "enabled" : "disabled");
    } else {
        ESP_LOGW(TAG, "Failed to configure power management: %s", esp_err_to_name(pm_ret));
    }
}

static void power_manager_disable_auto_light_sleep(void)
{
    esp_pm_config_t pm_config = {
        .max_freq_mhz = CPU_MAX_MHZ,
        .min_freq_mhz = CPU_MIN_MHZ,
        .light_sleep_enable = false,
    };

    esp_err_t pm_ret = esp_pm_configure(&pm_config);
    if (pm_ret == ESP_OK) {
        ESP_LOGI(TAG, "Automatic light sleep disabled");
    } else {
        ESP_LOGW(TAG, "Failed to configure power management: %s", esp_err_to_name(pm_ret));
    }

    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
}

#ifdef BOARD_HAL_BT_WAKE_PINS
// EXT1 stays active-low for the buttons. EXT0 watches the dedicated
// input or the release of an already asserted shared button.
static void arm_bt_wake(uint64_t *button_mask)
{
    bt_wake_config_t bt = config_manager_get_bt_wake();
#ifdef BOARD_HAL_BT_WAKE_BUILTIN
    const bool active_low = true;
#else
    const bool active_low = false;
#endif
    int pin = bt.gpio;
    bt_wake_route_t route = wake_policy_bt_route(bt.enabled, pin, BOARD_HAL_WAKEUP_KEY,
                                                 !gpio_get_level(BOARD_HAL_WAKEUP_KEY));
    if (route == BT_WAKE_BUTTONS_ONLY) {
        return;
    }
    bool shared = route == BT_WAKE_WAIT_RELEASE;
    bool pull_up = shared || active_low;
    if (shared) {
        gpio_hold_dis(pin);
    }
    esp_err_t err = rtc_gpio_init(pin);
    if (err == ESP_OK) {
        err = rtc_gpio_set_direction(pin, RTC_GPIO_MODE_INPUT_ONLY);
    }
    if (err == ESP_OK) {
        err = pull_up ? rtc_gpio_pullup_en(pin) : rtc_gpio_pullup_dis(pin);
    }
    if (err == ESP_OK) {
        err = pull_up ? rtc_gpio_pulldown_dis(pin) : rtc_gpio_pulldown_en(pin);
    }
    if (err == ESP_OK) {
        bt_wake_plan_t plan =
            wake_policy_bt_plan(route, pin, rtc_gpio_get_level(pin), active_low, *button_mask);
        if (!plan.arm_ext0) {
            ESP_LOGW(TAG, "Bluetooth wake GPIO %d already asserted, leaving BLE unarmed", pin);
            rtc_gpio_deinit(pin);
            return;
        }
        err = esp_sleep_enable_ext0_wakeup(pin, plan.ext0_level);
        if (err == ESP_OK) {
            *button_mask = plan.ext1_mask;
        }
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Cannot arm Bluetooth wake GPIO %d: %s", pin, esp_err_to_name(err));
        rtc_gpio_deinit(pin);
    } else if (shared) {
        ESP_LOGW(TAG, "Shared wake GPIO %d held, waking on release", pin);
    }
}
#endif

bool power_manager_restore_clock(void)
{
    time_t now = scheduler->begin();
    if (now == 0) {
        return false;
    }
    struct timeval tv = {.tv_sec = now};
    settimeofday(&tv, NULL);
    return true;
}

bool power_manager_woke_on_low_battery(void)
{
    return scheduler->cause().low_battery;
}

esp_err_t power_manager_init(void)
{
    bool deep_sleep_enabled = config_manager_get_deep_sleep_enabled();
    ESP_LOGI(TAG, "Deep sleep %s", deep_sleep_enabled ? "enabled" : "disabled");

#ifdef BOARD_HAL_BT_WAKE_PINS
    bt_wake_config_t bt = config_manager_get_bt_wake();
#ifdef BOARD_HAL_BT_WAKE_BUILTIN
    board_hal_set_bt_power(bt.enabled);
#endif
    if (bt.enabled) {
        // EXT0 leaves the pin muxed to the RTC even after a timer wake.
        rtc_gpio_deinit(bt.gpio);
    }
#endif

    const wake_cause_t cause = scheduler->cause();
    wake_state_t *state = scheduler->state();
    ext1_wakeup_pin_mask = 0;
    if (!cause.timer && !cause.key && cause.ext1) {
#if SOC_PM_SUPPORT_EXT1_WAKEUP
        ext1_wakeup_pin_mask = esp_sleep_get_ext1_wakeup_status();
#else
        ext1_wakeup_pin_mask = esp_sleep_get_gpio_wakeup_status();
#endif
    }
    wakeup_source =
        wake_policy_source(cause.timer, cause.key, cause.ext1, ext1_wakeup_pin_mask,
                           BOARD_HAL_WAKEUP_KEY, BOARD_HAL_ROTATE_KEY, BOARD_HAL_CLEAR_KEY);

    switch (wakeup_source) {
    case WAKEUP_SOURCE_TIMER:
        ESP_LOGI(TAG, "Wakeup caused by timer (auto-rotate)");

        if (state->target > 0) {
            wake_target_boundary = state->target;

            time_t now;
            time(&now);
            int drift = (int) (now - state->target);
            ESP_LOGI(TAG, "Wakeup time drift: %d seconds (expected: %ld, actual: %ld)", drift,
                     (long) state->target, (long) now);

            // Drift over 30 s forces an NTP sync
            if (wake_policy_drift_needs_sync(state->target, now)) {
                ESP_LOGW(TAG, "Time drift exceeds 30s, will force NTP sync");
                periodic_tasks_force_run(SNTP_TASK_NAME);
            }
            state->target = 0;
        }
        break;
    case WAKEUP_SOURCE_BOOT_BUTTON:
        if (cause.key) {
#ifdef BOARD_HAL_BT_WAKE_PINS
            ESP_LOGI(TAG, "Bluetooth wake (EXT0, GPIO %d)", bt.gpio);
#elif defined(BOARD_HAL_COMPANION_POWER)
            ESP_LOGI(TAG, "Wakeup caused by the companion's key or radio");
#else
            ESP_LOGI(TAG, "Wakeup caused by wake button (EXT0, GPIO %d)", BOARD_HAL_WAKEUP_KEY);
#endif
        } else {
            ESP_LOGI(TAG, "Wakeup caused by %s (GPIO %d)", BOARD_HAL_WAKEUP_KEY_NAME,
                     BOARD_HAL_WAKEUP_KEY);
        }
        break;
    case WAKEUP_SOURCE_ROTATE_BUTTON:
        ESP_LOGI(TAG, "Wakeup caused by ROTATE button (GPIO %d)", BOARD_HAL_ROTATE_KEY);
        break;
    case WAKEUP_SOURCE_CLEAR_BUTTON:
        ESP_LOGI(TAG, "Wakeup caused by CLEAR button (GPIO %d)", BOARD_HAL_CLEAR_KEY);
        break;
    case WAKEUP_SOURCE_EXT1_UNKNOWN:
        ESP_LOGI(TAG, "Wakeup caused by EXT1 (unknown GPIO: 0x%llx)", ext1_wakeup_pin_mask);
        break;
    case WAKEUP_SOURCE_NONE:
        ESP_LOGI(TAG, "Not a deep sleep wakeup");
        break;
    }

    // Any non-timer wake means the owner is around and may have fixed the
    // network, so drop the backoff left by earlier failed timer wakes. If it's
    // still down, the next timer wake fails once and re-arms it from 5 min.
    if (wake_policy_clears_backoff(wakeup_source, power_manager_woke_on_low_battery(),
                                   state->network_failures)) {
        ESP_LOGI(TAG, "Interactive wake; clearing network backoff (%lu failed wakes)",
                 (unsigned long) state->network_failures);
        state->network_failures = 0;
        state->network_retry_after = 0;
    }

    uint64_t pin_mask = 0;
    if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
        pin_mask |= (1ULL << (BOARD_HAL_WAKEUP_KEY < 0 ? 0 : BOARD_HAL_WAKEUP_KEY));
    }
    if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
        pin_mask |= (1ULL << (BOARD_HAL_ROTATE_KEY < 0 ? 0 : BOARD_HAL_ROTATE_KEY));
    }
    if (BOARD_HAL_CLEAR_KEY != GPIO_NUM_NC) {
        pin_mask |= (1ULL << (BOARD_HAL_CLEAR_KEY < 0 ? 0 : BOARD_HAL_CLEAR_KEY));
    }

    if (pin_mask != 0) {
#ifdef BOARD_HAL_BUTTONS_NO_INTERNAL_PULL
        // Input-only pads (ESP32 GPIO34-39) have no internal pulls or hold; the
        // board's external pull-ups also keep them from floating in deep sleep.
        gpio_config_t io_conf = {.intr_type = GPIO_INTR_DISABLE,
                                 .mode = GPIO_MODE_INPUT,
                                 .pin_bit_mask = pin_mask,
                                 .pull_down_en = GPIO_PULLDOWN_DISABLE,
                                 .pull_up_en = GPIO_PULLUP_DISABLE};
        gpio_config(&io_conf);
#else
        gpio_config_t io_conf = {.intr_type = GPIO_INTR_DISABLE,
                                 .mode = GPIO_MODE_INPUT,
                                 .pin_bit_mask = pin_mask,
                                 .pull_down_en = GPIO_PULLDOWN_DISABLE,
                                 .pull_up_en = GPIO_PULLUP_ENABLE};
        gpio_config(&io_conf);

        // Keep the pins from floating in deep sleep, which causes false EXT1 wakes
#ifndef BOARD_HAL_WAKEUP_KEY_ON_BATTERY_ADC
        if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
            gpio_hold_en(BOARD_HAL_WAKEUP_KEY);
        }
#endif
        if (BOARD_HAL_ROTATE_KEY != GPIO_NUM_NC) {
            gpio_hold_en(BOARD_HAL_ROTATE_KEY);
        }
        if (BOARD_HAL_CLEAR_KEY != GPIO_NUM_NC) {
            gpio_hold_en(BOARD_HAL_CLEAR_KEY);
        }
// On chips that hold single pads through deep sleep (ESP32-C5/C6),
// gpio_hold_en() alone does it and this call does not exist
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
        gpio_deep_sleep_hold_en();
#endif
#endif
    }

    // The power LED marks battery (deep sleep) mode
    board_hal_led_set(BOARD_HAL_LED_POWER, deep_sleep_enabled);
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);

    // Image generation after a ROTATE or timer wake can take >120s
    if (!wake_policy_starts_sleep_timer(wakeup_source)) {
        ESP_LOGI(TAG, "Woken by ROTATE button, KEY button or timer, disabling auto-sleep timer");
    } else {
        xTaskCreate(sleep_timer_task, "sleep_timer", POWER_MANAGER_SLEEP_TASK_STACK, NULL, 5,
                    &sleep_timer_task_handle);
    }
    esp_err_t report_err = status_report_init();
    if (report_err != ESP_OK) {
        return report_err;
    }
    xTaskCreate(rotation_timer_task, "rotation_timer", 8192, NULL, 5, &rotation_timer_task_handle);

    power_manager_enable_auto_light_sleep();

    ESP_LOGI(TAG, "Power manager initialized");
    return ESP_OK;
}

static void (*s_before_sleep)(void) = NULL;

void power_manager_set_before_sleep(void (*fn)(void))
{
    s_before_sleep = fn;
}

#ifdef BOARD_HAL_BATTERY_CUTOFF_MV
#define EMPTY_BATTERY_SLEEP_SEC (24 * 60 * 60)

void power_manager_protect_battery(void)
{
    int mv = board_hal_get_battery_voltage();
    if (!wake_policy_battery_empty(mv, BOARD_HAL_BATTERY_CUTOFF_MV, board_hal_is_usb_connected())) {
        return;
    }
    ESP_LOGW(TAG, "Battery empty (%d mV), sleeping for a day", mv);
    board_hal_prepare_for_sleep();
    scheduler->arm(EMPTY_BATTERY_SLEEP_SEC);
    scheduler->sleep();
}
#endif

static void arm_wake_sources(void)
{
    if (config_manager_get_auto_rotate()) {
        int wake_seconds = get_seconds_until_next_wakeup();
        time_t now;
        time(&now);
        wake_state_t *state = scheduler->state();

        // Network backoff (#121) only ever lengthens the wait, and only for the
        // slots that fetch from the URL
        cron_rule_t url_rules[MAX_CRON_RULES];
        cron_rule_t storage_rules[MAX_CRON_RULES];
        int n_url, n_storage;
        config_manager_get_rules_by_source(url_rules, &n_url, storage_rules, &n_storage);
        wake_seconds = wake_policy_sleep_seconds(now, wake_seconds, state->network_failures,
                                                 &state->network_retry_after, url_rules, n_url,
                                                 storage_rules, n_storage);

        ESP_LOGI(TAG, "Auto-rotate enabled, setting timer wake-up for %d seconds (%s)",
                 wake_seconds, "cron");
        scheduler->arm(wake_seconds);

        // For drift detection on the next wake
        state->target = now + wake_seconds;
    }

    // See the button routing notes at the top of this file
#if WAKEUP_KEY_ON_EXT0
    if (BOARD_HAL_WAKEUP_KEY != GPIO_NUM_NC) {
        esp_sleep_enable_ext0_wakeup(BOARD_HAL_WAKEUP_KEY, 0);
    }
#endif

    uint64_t wakeup_mask = ext1_button_mask();
#ifdef BOARD_HAL_BT_WAKE_PINS
    arm_bt_wake(&wakeup_mask);
#endif
    if (wakeup_mask != 0) {
#if SOC_PM_SUPPORT_EXT1_WAKEUP
        esp_sleep_enable_ext1_wakeup(wakeup_mask, EXT1_WAKEUP_MODE);
#else
        // The ESP32-C3's stand-in for EXT1, for GPIO0-5
        esp_sleep_enable_gpio_wakeup_on_hp_periph_powerdown(wakeup_mask, ESP_GPIO_WAKEUP_GPIO_LOW);
#endif
    }
}

static void teardown_for_sleep(void)
{
    // A clean teardown rather than letting deep-sleep entry yank the modem; a
    // no-op if WiFi never started
    esp_wifi_stop();

    // Must precede the board teardown, which cuts the SD card's power on
    // SD-backed boards; later writes are silently lost. Nothing after this logs
    // anything that must survive.
    debug_log_flush();

    ESP_LOGI(TAG, "Configuring Board HAL for deep sleep");
    board_hal_prepare_for_sleep();

    // So the flash power domain goes off; VDD_SPI otherwise drains ~1-2mA (#74)
#ifdef CONFIG_USE_INTERNAL_FLASH_STORAGE
    storage_unmount();
#endif
}

void power_manager_enter_sleep(void)
{
    // The power key, the countdown and the API can all ask; it never returns
    static atomic_flag entered = ATOMIC_FLAG_INIT;
    if (atomic_flag_test_and_set(&entered)) {
        vTaskSuspend(NULL);
    }

    power_manager_disable_auto_light_sleep();

    if (s_before_sleep) {
        s_before_sleep();
    }

    // Awake time is what battery life depends on (#121)
    ESP_LOGI(TAG, "Awake for %lld ms this wake", (long long) (esp_timer_get_time() / 1000));

    ESP_LOGI(TAG, "Preparing to enter deep sleep mode");

    // The early-wake re-sleep gets here before WiFi init, where the HTTP notify
    // would crash (#105); wifi_manager_is_connected() is safe before init.
    if (wifi_manager_is_connected()) {
        ha_notify_offline();
        status_report_offline();
    }

    // Measured after the HTTPS notify, usually the deepest call (#121, #179)
    heap_log(TAG, "at sleep");
    heap_failure_t last = heap_watch_last();
    ESP_LOGI(TAG, "Failed allocations this boot: %u", (unsigned) last.failures);
    if (last.failures) {
        ESP_LOGW(TAG, "Last failed allocation: %u bytes caps=0x%x", (unsigned) last.bytes,
                 (unsigned) last.caps);
    }
    ESP_LOGI(TAG, "Stack headroom at sleep: task '%s' had %u bytes free (min)", pcTaskGetName(NULL),
             (unsigned) (uxTaskGetStackHighWaterMark(NULL) * sizeof(StackType_t)));

    board_hal_led_set(BOARD_HAL_LED_POWER, false);
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);

    display_prepare_for_sleep(arm_wake_sources, teardown_for_sleep);

    ESP_LOGI(TAG, "Entering deep sleep now");
    vTaskDelay(pdMS_TO_TICKS(100));

    scheduler->sleep();
}

void power_manager_reset_sleep_timer(void)
{
    next_sleep_time = esp_timer_get_time() + ((int64_t) auto_sleep_timeout_sec * 1000000LL);
}

void power_manager_set_auto_sleep_timeout(uint32_t seconds)
{
    auto_sleep_timeout_sec = seconds;
    next_sleep_time = 0;  // re-init on the next tick
    ESP_LOGI(TAG, "Auto-sleep timeout set to %lu seconds", (unsigned long) seconds);
}

void power_manager_reset_rotate_timer(void)
{
    int seconds_until_next = get_seconds_until_next_wakeup();

    next_rotation_time = esp_timer_get_time() + (seconds_until_next * 1000000LL);
    ESP_LOGI(TAG, "Rotation timer reset, next rotation in %d seconds (%s)", seconds_until_next,
             "cron");
}

void power_manager_record_network_wake(bool succeeded)
{
    // Only scheduled wakes feed the backoff: a button press shortly before a
    // slot must not make that slot get skipped.
    if (wakeup_source != WAKEUP_SOURCE_TIMER) {
        return;
    }

    time_t now;
    time(&now);
    wake_state_t *state = scheduler->state();
    wake_policy_record_network(succeeded, now, &state->network_failures,
                               &state->network_retry_after);
}

int power_manager_get_seconds_until_wake_target(void)
{
    time_t now;
    time(&now);
    return wake_policy_seconds_until_target(wakeup_source, wake_target_boundary, now);
}

bool power_manager_url_slot_held(time_t at)
{
    return wake_policy_url_slot_held(wakeup_source, scheduler->state()->network_retry_after, at);
}

time_t power_manager_get_rotation_time(void)
{
    return wake_policy_rotation_time(wakeup_source, wake_target_boundary, time(NULL));
}

wakeup_source_t power_manager_get_wakeup_source(void)
{
    return wakeup_source;
}

void power_manager_set_deep_sleep_enabled(bool enabled)
{
    config_manager_set_deep_sleep_enabled(enabled);

    board_hal_led_set(BOARD_HAL_LED_POWER, enabled);
}
