#include "board_hal.h"
#include "esp_attr.h"
#include "esp_sleep.h"
#include "sdkconfig.h"
#include "wake_scheduler.h"

#if CONFIG_SOC_USB_SERIAL_JTAG_SUPPORTED
#include "hal/usb_serial_jtag_ll.h"
#endif

#ifdef BOARD_HAL_CONSOLE_USB_BRIDGE
#include "driver/gpio.h"
#include "esp_rom_serial_output.h"
#include "soc/uart_pins.h"

// ESP-IDF isolates the loose pads for deep sleep except the console UART's.
// TX would idle high all night, feeding the unpowered USB-serial chip through
// its RXD pin.
static void release_console_pins(void)
{
    esp_rom_output_tx_wait_idle(0);
    gpio_config_t cfg = {
        .mode = GPIO_MODE_DISABLE,
        .pin_bit_mask = (1ULL << U0TXD_GPIO_NUM) | (1ULL << U0RXD_GPIO_NUM),
    };
    gpio_config(&cfg);
}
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
        // The ESP32-C3 has no EXT1; its GPIO wake takes the same pin mask
        .ext1 = causes & ((1 << ESP_SLEEP_WAKEUP_EXT1) | (1 << ESP_SLEEP_WAKEUP_GPIO)),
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
#ifdef BOARD_HAL_CONSOLE_USB_BRIDGE
    release_console_pins();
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
