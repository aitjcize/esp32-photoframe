#include <time.h>

#include "axp2101.h"
#include "battery_percent.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "pcf85063.h"
#include "sensor.h"

#ifdef CONFIG_HAS_SDCARD
#include "sdcard.h"
#endif

static const char *TAG = "board_hal_waveshare";

static i2c_master_bus_handle_t i2c_bus = NULL;

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing WaveShare PhotoPainter Board HAL");

    // --- I2C bus ---
    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = 0,
        .scl_io_num = BOARD_HAL_I2C_SCL_PIN,
        .sda_io_num = BOARD_HAL_I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        // The board has 4.7k pull-ups; ours would also drain through the bus
        // the unpowered audio codecs hold low in deep sleep.
        .flags.enable_internal_pullup = false,
    };
    // Manually recover I2C bus before initializing the master driver.
    // If the ESP32 entered deep sleep mid-I2C-transaction, a slave may still
    // be holding SDA low. Toggle SCL 9+ times to clock out any stuck data,
    // then send a STOP condition (SDA low->high while SCL is high).
    gpio_set_direction(BOARD_HAL_I2C_SCL_PIN, GPIO_MODE_OUTPUT_OD);
    gpio_set_direction(BOARD_HAL_I2C_SDA_PIN, GPIO_MODE_OUTPUT_OD);
    gpio_set_pull_mode(BOARD_HAL_I2C_SCL_PIN, GPIO_PULLUP_ONLY);
    gpio_set_pull_mode(BOARD_HAL_I2C_SDA_PIN, GPIO_PULLUP_ONLY);
    for (int i = 0; i < 9; i++) {
        gpio_set_level(BOARD_HAL_I2C_SCL_PIN, 0);
        esp_rom_delay_us(5);
        gpio_set_level(BOARD_HAL_I2C_SCL_PIN, 1);
        esp_rom_delay_us(5);
    }
    // STOP condition
    gpio_set_level(BOARD_HAL_I2C_SDA_PIN, 0);
    esp_rom_delay_us(5);
    gpio_set_level(BOARD_HAL_I2C_SCL_PIN, 1);
    esp_rom_delay_us(5);
    gpio_set_level(BOARD_HAL_I2C_SDA_PIN, 1);
    esp_rom_delay_us(5);
    // Release GPIOs so I2C driver can take over
    gpio_reset_pin(BOARD_HAL_I2C_SCL_PIN);
    gpio_reset_pin(BOARD_HAL_I2C_SDA_PIN);

    ESP_ERROR_CHECK(i2c_new_master_bus(&i2c_bus_config, &i2c_bus));
    axp2101_init(i2c_bus, BOARD_HAL_AXP2101_IRQ_PIN);
    axp2101_cmd_init();

    // Initialize SHTC3 sensor (part of this board's power/sensor hal)
    esp_err_t shtc3_ret = sensor_init(i2c_bus);
    if (shtc3_ret == ESP_OK) {
        ESP_LOGI(TAG, "SHTC3 sensor initialized successfully");
    } else {
        ESP_LOGW(TAG, "SHTC3 sensor initialization failed (sensor may not be present)");
    }

#ifdef CONFIG_HAS_SDCARD
    // Initialize SD Card (SDIO)
    sdcard_config_t sd_cfg = {
        .mount_point = "/storage",  // Must match FS_MOUNT_POINT in config.h
        .clk_pin = BOARD_HAL_SD_CLK_PIN,
        .cmd_pin = BOARD_HAL_SD_CMD_PIN,
        .d0_pin = BOARD_HAL_SD_D0_PIN,
        .d1_pin = BOARD_HAL_SD_D1_PIN,
        .d2_pin = BOARD_HAL_SD_D2_PIN,
        .d3_pin = BOARD_HAL_SD_D3_PIN,
    };
    if (sdcard_init(&sd_cfg) == ESP_OK) {
        ESP_LOGI(TAG, "SD Card initialized");
    } else {
        ESP_LOGW(TAG, "SD Card not initialized (optional)");
    }
#endif

    // Initialize SPI bus
    ESP_LOGI(TAG, "Initializing SPI bus...");
    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = -1,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 1200 * 825 / 2 + 100,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    // Initialize E-Paper Display Port
    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = -1,
        .pin_enable = -1,
        .rail_cut_by_board = true,  // ALDO4, in axp2101_basic_sleep_start
    };
    epaper_init(&ep_cfg);

    // Initialize onboard LEDs (active-low)
    gpio_config_t led_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << BOARD_HAL_LED_RED_PIN) | (1ULL << BOARD_HAL_LED_GREEN_PIN),
    };
    gpio_config(&led_conf);
    board_hal_led_set(BOARD_HAL_LED_POWER, false);
    board_hal_led_set(BOARD_HAL_LED_ACTIVITY, false);

    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    ESP_LOGI(TAG, "Preparing system for sleep");

    // Put SHTC3 sensor to sleep
    if (sensor_is_available()) {
        sensor_sleep();
        ESP_LOGI(TAG, "SHTC3 sensor put to sleep");
    }

    // Unmount the SD card before the PMIC cuts its power rail so the card
    // sees a clean shutdown and the SDIO host releases its pins.
#ifdef CONFIG_HAS_SDCARD
    sdcard_deinit();
#endif

    // Park the panel lines before the PMIC drops its rail (ALDO4).
    epaper_enter_deepsleep();

    ESP_LOGI(TAG, "Preparing AXP2101 for sleep");
    axp2101_basic_sleep_start();
    return ESP_OK;
}

// A battery reading at or above this is taken as proof a pack is attached.
// Below any usable LiPo (3.0V cutoff) but far above the ~0mV the AXP2101
// reports with no battery, so it separates the two cleanly.
#define BATTERY_PRESENT_MIN_MV 2500

bool board_hal_is_battery_connected(void)
{
    // Prefer the voltage reading over the AXP2101's detection bit, which is
    // unreliable here -- see board_hal_get_battery_percent below.
    if (axp2101_get_battery_voltage() >= BATTERY_PRESENT_MIN_MV) {
        return true;
    }
    return axp2101_is_battery_connected();
}

int board_hal_get_battery_percent(void)
{
    // Don't use the AXP2101's fuel gauge: sleep preparation disables battery
    // detection/monitoring (matching the stock firmware), so with the frame
    // asleep almost all the time the gauge never observes the discharge and
    // its SOC output stays frozen (#107 — stuck at a constant percentage).
    // Derive the percentage from the battery voltage instead, like the other
    // boards.
    //
    // Don't gate this on axp2101_is_battery_connected(). Sleep teardown
    // disables battery detection (axp2101_basic_sleep_start, matching stock
    // firmware) and init only re-enables it when a register read reports it
    // off -- a read this chip is documented to NACK intermittently, see the
    // USB-status cache in axp2101.cpp. With an external supply present the
    // detection bit is ambiguous as well, which is how #120 surfaced: the
    // frame answered -1% while charging. A plausible battery voltage is the
    // stronger evidence, so trust that and reserve -1 for genuinely having
    // no reading. That matters beyond the display -- -1 also went out as
    // X-Battery-Percentage and was silently dropped server-side (#123).
    int voltage = axp2101_get_battery_voltage();
    if (voltage < BATTERY_PRESENT_MIN_MV) {
        return -1;
    }
    return battery_percent_from_mv(voltage);
}

int board_hal_get_battery_voltage(void)
{
    return axp2101_get_battery_voltage();
}

bool board_hal_is_charging(void)
{
    return axp2101_is_charging();
}

bool board_hal_is_usb_connected(void)
{
    return axp2101_is_usb_connected();
}

void board_hal_shutdown(void)
{
    axp2101_shutdown();
}

esp_err_t board_hal_get_temperature(float *t)
{
    if (!t)
        return ESP_ERR_INVALID_ARG;
    if (!sensor_is_available())
        return ESP_ERR_INVALID_STATE;

    float h_dummy;
    return sensor_read(t, &h_dummy);
}

esp_err_t board_hal_get_humidity(float *h)
{
    if (!h)
        return ESP_ERR_INVALID_ARG;
    if (!sensor_is_available())
        return ESP_ERR_INVALID_STATE;
    float t_dummy;
    return sensor_read(&t_dummy, h);
}

esp_err_t board_hal_rtc_init(void)
{
    return pcf85063_init(i2c_bus);
}

esp_err_t board_hal_rtc_get_time(time_t *t)
{
    if (!t)
        return ESP_ERR_INVALID_ARG;
    return pcf85063_read_time(t);
}

esp_err_t board_hal_rtc_set_time(time_t t)
{
    return pcf85063_write_time(t);
}

bool board_hal_rtc_is_available(void)
{
    return pcf85063_is_available();
}

void board_hal_led_set(board_hal_led_t led, bool on)
{
    // Waveshare LEDs are active-low
    int level = on ? 0 : 1;
    switch (led) {
    case BOARD_HAL_LED_POWER:
        gpio_set_level(BOARD_HAL_LED_RED_PIN, level);
        break;
    case BOARD_HAL_LED_ACTIVITY:
        gpio_set_level(BOARD_HAL_LED_GREEN_PIN, level);
        break;
    }
}

static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_7in3_spectra6,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
