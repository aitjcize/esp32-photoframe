#include "battery_adc.h"
#include "battery_percent.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "epaper.h"
#include "esp_log.h"
#include "sdcard.h"

static const char *TAG = "board_hal_ws133e6";

static battery_adc_t *vbat_adc = NULL;

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing Waveshare 13.3E6 Board HAL");

    const gpio_config_t charge_cfg = {
        .pin_bit_mask = 1ULL << BOARD_HAL_CHARGE_STATE_PIN,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,  // the board has none
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&charge_cfg));

    const battery_adc_config_t vbat_cfg = {
        .unit = ADC_UNIT_1,
        .channel = BOARD_HAL_BAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .enable_pin = -1,
        .samples = 16,
        .divider = BOARD_HAL_BAT_DIVIDER,
        .cal_scale = 1.0f,
    };
    battery_adc_create(&vbat_cfg, &vbat_adc);

    const sdcard_config_t sd_cfg = {
        .mount_point = "/storage",  // Must match FS_MOUNT_POINT in config.h
        .clk_pin = BOARD_HAL_SD_CLK_PIN,
        .cmd_pin = BOARD_HAL_SD_CMD_PIN,
        .d0_pin = BOARD_HAL_SD_D0_PIN,
        .d1_pin = BOARD_HAL_SD_D1_PIN,
        .d2_pin = BOARD_HAL_SD_D2_PIN,
        .d3_pin = BOARD_HAL_SD_D3_PIN,
    };
    if (sdcard_init(&sd_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "SD card not available, using internal flash");
    }

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4092,  // the panel driver sends row by row
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    const epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = BOARD_HAL_EPD_CS1_PIN,
        .pin_enable = BOARD_HAL_EPD_ENABLE_PIN,
        .nca_waveshare = true,
    };
    epaper_init(&ep_cfg);

    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    ESP_LOGI(TAG, "Preparing Waveshare 13.3E6 for sleep");

    sdcard_deinit();
    epaper_enter_deepsleep();
    battery_adc_destroy(vbat_adc);
    vbat_adc = NULL;
    return ESP_OK;
}

bool board_hal_is_battery_connected(void)
{
    return board_hal_get_battery_voltage() > 2500;
}

int board_hal_get_battery_voltage(void)
{
    return battery_adc_read_mv(vbat_adc);
}

int board_hal_get_battery_percent(void)
{
    int voltage = board_hal_get_battery_voltage();
    return voltage < 0 ? -1 : battery_percent_from_mv(voltage);
}

bool board_hal_is_charging(void)
{
    return gpio_get_level(BOARD_HAL_CHARGE_STATE_PIN) == 0;
}

bool board_hal_is_usb_connected(void)
{
    // The charger only reports while it charges: a full battery on a plain
    // charger, which has no data lines, looks like running on battery
    return usb_serial_jtag_is_connected() || board_hal_is_charging();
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
    // No LED on this board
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
