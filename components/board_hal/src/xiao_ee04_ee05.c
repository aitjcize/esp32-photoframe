#include "battery_adc_guard.h"
#include "battery_percent.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "epaper.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_hal_xiao";

// Battery voltage on GPIO1 via an equal-resistor divider (EE04 100k, EE05 10k)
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

    // Release the pad hold latched for the previous deep sleep
    gpio_hold_dis(BOARD_HAL_VBAT_ADC_ENABLE_PIN);

    ESP_LOGI(TAG, "Initializing SPI bus...");
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 800 * 480 / 2 + 100,  // Sufficient for 7.3" EPD
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = -1,
        .pin_enable = BOARD_HAL_EPD_ENABLE_PIN,
    };
    epaper_init(&ep_cfg);

    battery_adc_config_t vbat_cfg = {
        .unit = ADC_UNIT_1,
        .channel = VBAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .enable_pin = BOARD_HAL_VBAT_ADC_ENABLE_PIN,
        .settle_ms = 10,
        .samples = 8,
        .divider = VBAT_VOLTAGE_DIVIDER,
        .cal_scale = VBAT_CAL_SCALE,
    };
    vbat.mutex = xSemaphoreCreateMutex();
    if (!vbat.mutex) {
        return ESP_ERR_NO_MEM;
    }

    // The TPS22916 gates the divider; the ADC reads 0V unless ADC_EN is HIGH.
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << BOARD_HAL_VBAT_ADC_ENABLE_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);
    gpio_set_level(BOARD_HAL_VBAT_ADC_ENABLE_PIN, 0);  // Keep LOW by default to save power
    battery_adc_create(&vbat_cfg, &vbat.adc);

    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    ESP_LOGI(TAG, "Preparing %s for sleep", BOARD_HAL_NAME);

    epaper_enter_deepsleep();
    battery_adc_guard_close(&vbat);

    // Latch the load switch off; a floating pin can re-enable it and drain the
    // battery divider.
    gpio_set_direction(BOARD_HAL_VBAT_ADC_ENABLE_PIN, GPIO_MODE_OUTPUT);
    gpio_set_level(BOARD_HAL_VBAT_ADC_ENABLE_PIN, 0);
    gpio_hold_en(BOARD_HAL_VBAT_ADC_ENABLE_PIN);
    gpio_deep_sleep_hold_en();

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
    // On EE04 <= v1.1 the BQ24070's STAT outputs only drive LEDs. USB
    // presence is the proxy. Stays true after charging completes and reads
    // false on data-less wall adapters.
    // TODO: EE04 schematic v1.2 has an SY6974B on I2C that could report the real
    // charge state, as on the reTerminal e1003/e1004.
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
    // No external RTC on this board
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
    // No onboard LED on this board
    (void) led;
    (void) on;
}
