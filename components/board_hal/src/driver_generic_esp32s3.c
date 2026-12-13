#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/rmt_tx.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "esp_log.h"
#include "esp_sleep.h"

static const char *TAG = "board_hal_generic";

// Send one WS2812 "all off" frame (24 zero bits at 10 MHz: 0.3 us high,
// 0.9 us low each), then hold the line low
static void rgb_led_off(gpio_num_t pin)
{
    rmt_channel_handle_t chan = NULL;
    rmt_encoder_handle_t encoder = NULL;
    rmt_tx_channel_config_t chan_cfg = {
        .gpio_num = pin,
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 48,
        .trans_queue_depth = 1,
    };
    rmt_bytes_encoder_config_t enc_cfg = {
        .bit0 = {.level0 = 1, .duration0 = 3, .level1 = 0, .duration1 = 9},
        .bit1 = {.level0 = 1, .duration0 = 9, .level1 = 0, .duration1 = 3},
        .flags.msb_first = 1,
    };
    static const uint8_t off[3] = {0, 0, 0};
    rmt_transmit_config_t tx_cfg = {.loop_count = 0};

    if (rmt_new_tx_channel(&chan_cfg, &chan) != ESP_OK) {
        ESP_LOGW(TAG, "No RMT channel to switch the RGB LED on GPIO %d off", pin);
        return;
    }
    if (rmt_new_bytes_encoder(&enc_cfg, &encoder) == ESP_OK && rmt_enable(chan) == ESP_OK) {
        rmt_transmit(chan, encoder, off, sizeof(off), &tx_cfg);
        rmt_tx_wait_all_done(chan, 100);
        rmt_disable(chan);
    }
    if (encoder) {
        rmt_del_encoder(encoder);
    }
    rmt_del_channel(chan);

    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_set_level(pin, 0);
}

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing generic ESP32-S3 Board HAL");

    rgb_led_off(BOARD_HAL_RGB_LED_PIN);
    rgb_led_off(BOARD_HAL_RGB_LED_PIN_V11);

    ESP_LOGI(TAG, "Initializing SPI bus...");
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 800 * 480 / 2 + 100,  // Sufficient for the 7.3" and 7.5" panels
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = -1,
        .pin_enable = -1,
    };
    epaper_init(&ep_cfg);

    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    epaper_enter_deepsleep();
    return ESP_OK;
}

// No battery: the board always runs on external power, so it stays awake
// like a frame on USB

bool board_hal_is_battery_connected(void)
{
    return false;
}

int board_hal_get_battery_voltage(void)
{
    return -1;
}

int board_hal_get_battery_percent(void)
{
    return -1;
}

bool board_hal_is_charging(void)
{
    return false;
}

bool board_hal_is_usb_connected(void)
{
    return true;
}

void board_hal_shutdown(void)
{
    ESP_LOGI(TAG, "No power switch, entering deep sleep instead");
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

// The panels on Waveshare's 8-pin e-Paper HAT wiring
static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_7in3_spectra6,
    &epaper_panel_7in5_gray4,
    &epaper_panel_7in5_bw,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
