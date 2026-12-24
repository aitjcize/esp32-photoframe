#include "esp_attr.h"
#include "esp_sleep.h"
#include "sdkconfig.h"
#include "wake_scheduler.h"

#if CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
#include "hal/usb_serial_jtag_ll.h"
#endif

RTC_DATA_ATTR static wake_state_t s_state;

static time_t rtc_begin(void)
{
    return 0;  // the system clock runs through deep sleep
}

static wake_state_t *rtc_state(void)
{
    return &s_state;
}

static wake_cause_t rtc_cause(void)
{
    // Bitmap API, new in ESP-IDF v6.0
    uint32_t causes = esp_sleep_get_wakeup_causes();
    return (wake_cause_t){
        .timer = causes & (1 << ESP_SLEEP_WAKEUP_TIMER),
        .key = causes & (1 << ESP_SLEEP_WAKEUP_EXT0),
        .ext1 = causes & (1 << ESP_SLEEP_WAKEUP_EXT1),
    };
}

static void rtc_arm(uint32_t seconds)
{
    esp_sleep_enable_timer_wakeup(seconds * 1000000ULL);
}

static void rtc_sleep(void)
{
#if CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
    // The USB-Serial-JTAG PHY draws ~250 µA in deep sleep. The console is dead
    // after this, which is fine since we never return.
    usb_serial_jtag_ll_phy_enable_pad(false);
#endif
    esp_deep_sleep_start();
}

const wake_scheduler_t wake_scheduler_rtc = {
    .begin = rtc_begin,
    .state = rtc_state,
    .cause = rtc_cause,
    .arm = rtc_arm,
    .sleep = rtc_sleep,
};
