#include "battery_adc_guard.h"
#include "battery_percent.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/usb_serial_jtag.h"
#include "epaper.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "board_hal_picpak";

// For the pin to settle without the button's pull-up
#define VBAT_SETTLE_MS 5

static battery_adc_guard_t vbat;
static int s_last_mv = -1;

static void battery_init(void)
{
    vbat.mutex = xSemaphoreCreateMutex();
    if (!vbat.mutex) {
        return;
    }
    const battery_adc_config_t cfg = {
        .unit = ADC_UNIT_1,
        .channel = BOARD_HAL_BAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .enable_pin = -1,
        .samples = 16,
        .divider = BOARD_HAL_BAT_DIVIDER,
        .cal_scale = 1.0f,
    };
    battery_adc_create(&cfg, &vbat.adc);

    // The ADC took the pin; make it the button again
    const gpio_config_t key_cfg = {
        .pin_bit_mask = 1ULL << BOARD_HAL_WAKEUP_KEY,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&key_cfg);
}

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing PicPak Board HAL");

    gpio_set_level(BOARD_HAL_EPD_CS_PIN, 1);
    const gpio_config_t out_cfg = {
        .pin_bit_mask = (1ULL << BOARD_HAL_EPD_CS_PIN) | (1ULL << BOARD_HAL_LED_PIN),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&out_cfg);
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);

    const spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,  // the panel's registers can't be read on every frame
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4092,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    const epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = -1,
        .pin_enable = -1,
    };
    epaper_init(&ep_cfg);

    battery_init();
    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    ESP_LOGI(TAG, "Preparing PicPak for sleep");

    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);
    epaper_enter_deepsleep();
    if (vbat.mutex) {
        battery_adc_guard_close(&vbat);
    }
    return ESP_OK;
}

int board_hal_get_battery_voltage(void)
{
    if (!vbat.mutex) {
        return -1;
    }
    xSemaphoreTake(vbat.mutex, portMAX_DELAY);
    if (vbat.adc) {
        gpio_pullup_dis(BOARD_HAL_WAKEUP_KEY);
        vTaskDelay(pdMS_TO_TICKS(VBAT_SETTLE_MS));
        int mv = battery_adc_read_mv(vbat.adc);
        gpio_pullup_en(BOARD_HAL_WAKEUP_KEY);
        s_last_mv = battery_mv_beside_key(mv, s_last_mv);
    }
    int mv = s_last_mv;
    xSemaphoreGive(vbat.mutex);
    return mv;
}

bool board_hal_is_battery_connected(void)
{
    return board_hal_get_battery_voltage() > 0;
}

int board_hal_get_battery_percent(void)
{
    int voltage = board_hal_get_battery_voltage();
    return voltage < 0 ? -1 : battery_percent_from_mv(voltage);
}

bool board_hal_is_charging(void)
{
    // No charger status is known, so USB presence is the proxy, as on the XIAOs
    return usb_serial_jtag_is_connected();
}

bool board_hal_is_usb_connected(void)
{
    // False on a plain charger, which has no data lines
    return usb_serial_jtag_is_connected();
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

void board_hal_led_set(board_hal_led_t led, bool on)
{
    // Single LED: activity only, so it doesn't stay lit as a power light
    if (led == BOARD_HAL_LED_ACTIVITY) {
        gpio_set_level(BOARD_HAL_LED_PIN, on);
    }
}

esp_err_t board_hal_get_temperature(float *t)
{
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t board_hal_get_humidity(float *h)
{
    return ESP_ERR_NOT_SUPPORTED;
}

static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_4in2_bwry,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
