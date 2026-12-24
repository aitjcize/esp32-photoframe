#include "battery_adc_guard.h"
#include "battery_percent.h"
#include "bloomin8_power.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "epaper.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_hal_bloomin8_133_gen1";

// ADC1 channel 0 on GPIO1. Do not assume GPIO6 gates the divider.
#define VBAT_ADC_CHANNEL ADC_CHANNEL_0
#define VBAT_VOLTAGE_DIVIDER 2.0f

// Optional per-unit correction for resistor-divider tolerance, measured with a
// multimeter: set to (multimeter_mV / firmware_reported_mV). 1.0 = none.
#ifndef VBAT_CAL_SCALE
#define VBAT_CAL_SCALE 1.0f
#endif

static battery_adc_guard_t vbat;

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing %s Board HAL", BOARD_HAL_NAME);

    ESP_ERROR_CHECK(bloomin8_retain_power_pins());

    // Stock switches GPIO6 on at boot and off after GPIO7 before sleep.
    ESP_ERROR_CHECK(gpio_hold_dis(BOARD_HAL_AUX_ENABLE_PIN));
    ESP_ERROR_CHECK(gpio_set_level(BOARD_HAL_AUX_ENABLE_PIN, 1));
    ESP_ERROR_CHECK(gpio_set_direction(BOARD_HAL_AUX_ENABLE_PIN, GPIO_MODE_OUTPUT));

    ESP_LOGI(TAG, "Initializing SPI bus...");
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4092,  // The largest transfer is one 300-byte half-row
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = BOARD_HAL_EPD_CS1_PIN,
        .nca_bloomin8 = true,
        .pin_enable = BOARD_HAL_EPD_ENABLE_PIN,
    };
    epaper_init(&ep_cfg);

    battery_adc_config_t vbat_cfg = {
        .unit = ADC_UNIT_1,
        .channel = VBAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .enable_pin = GPIO_NUM_NC,
        .samples = 8,
        .divider = VBAT_VOLTAGE_DIVIDER,
        .cal_scale = VBAT_CAL_SCALE,
    };
    vbat.mutex = xSemaphoreCreateMutex();
    if (!vbat.mutex) {
        return ESP_ERR_NO_MEM;
    }

    if (battery_adc_create(&vbat_cfg, &vbat.adc) != ESP_OK) {
        ESP_LOGW(TAG, "Battery voltage unavailable");
    }
    return ESP_OK;
}

void board_hal_set_bt_power(bool enabled)
{
    // Set up the output before releasing the previous sleep hold. Leave
    // the radio's UART and saved advertising settings alone.
    gpio_set_level(BOARD_HAL_BT_ENABLE_PIN, enabled);
    gpio_set_direction(BOARD_HAL_BT_ENABLE_PIN, GPIO_MODE_OUTPUT);
    gpio_hold_dis(BOARD_HAL_BT_ENABLE_PIN);
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    gpio_hold_en(BOARD_HAL_BT_ENABLE_PIN);
    epaper_enter_deepsleep();
    battery_adc_guard_close(&vbat);
    gpio_set_level(BOARD_HAL_AUX_ENABLE_PIN, 0);
    gpio_hold_en(BOARD_HAL_AUX_ENABLE_PIN);
    return ESP_OK;
}

bool board_hal_is_battery_connected(void)
{
    int voltage = board_hal_get_battery_voltage();
    return voltage > 2500;
}

int board_hal_get_battery_voltage(void)
{
    return battery_adc_guard_read_mv(&vbat);
}

int board_hal_get_battery_percent(void)
{
    int voltage = board_hal_get_battery_voltage();
    if (voltage < 0)
        return -1;

    return battery_percent_from_mv(voltage);
}

bool board_hal_is_charging(void)
{
    // A USB data connection is only a proxy for charger presence.
    return usb_serial_jtag_is_connected();
}

bool board_hal_is_usb_connected(void)
{
    return usb_serial_jtag_is_connected();
}

void board_hal_shutdown(void)
{
    ESP_LOGI(TAG, "Shutdown not supported on this board, entering deep sleep instead");
    board_hal_prepare_for_sleep();
    esp_deep_sleep_start();
}

esp_err_t board_hal_rtc_init(void)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_hal_rtc_get_time(time_t *t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_hal_rtc_set_time(time_t t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

bool board_hal_rtc_is_available(void)
{
    return false;
}

esp_err_t board_hal_get_temperature(float *t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_hal_get_humidity(float *h)
{
    return ESP_ERR_NOT_SUPPORTED;
}

void board_hal_led_set(board_hal_led_t led, bool on)
{
    (void) led;
    (void) on;
}

static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_13in3_spectra6,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
