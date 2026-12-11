// M5Stack M5Paper v1.1 (also v1.0, which is electrically identical): ESP32
// (D0WDQ6-V3, not an S3) with an IT8951 driving a 4.7" grayscale panel and a
// microSD on the same SPI bus; SHT30 and BM8563 RTC on I2C0. The IT8951 has no
// reset line; it is reset by cycling EPD_PWR_EN.

#include <math.h>

#include "battery_adc.h"
#include "battery_percent.h"
#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/rtc_io.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "pcf8563.h"
#include "sensor.h"

#ifdef CONFIG_HAS_SDCARD
#include "sdcard.h"
#endif

static const char *TAG = "board_hal_m5paper_v11";

static i2c_master_bus_handle_t i2c_bus = NULL;

#define VBAT_ADC_CHANNEL BOARD_HAL_BAT_ADC_PIN
#define VBAT_VOLTAGE_DIVIDER 2.0f  // M5Stack's own SCALE_INV

// Optional per-unit correction for resistor-divider tolerance, measured with a
// multimeter: set to (multimeter_mV / firmware_reported_mV). 1.0 = none.
#ifndef VBAT_CAL_SCALE
#define VBAT_CAL_SCALE 1.0f
#endif

static battery_adc_t *vbat_adc = NULL;

static void board_hal_battery_adc_init(void)
{
    if (vbat_adc)
        return;

    // The divider is always connected, so there is no enable pin or settle time.
    battery_adc_config_t cfg = {
        .unit = ADC_UNIT_1,
        .channel = VBAT_ADC_CHANNEL,
        .atten = ADC_ATTEN_DB_12,
        .enable_pin = BOARD_HAL_BAT_EN_PIN,
        .settle_ms = 0,
        .samples = 8,
        .divider = VBAT_VOLTAGE_DIVIDER,
        .cal_scale = VBAT_CAL_SCALE,
    };
    battery_adc_create(&cfg, &vbat_adc);
}

// The power button only pulses the regulator on; on battery the board turns
// itself off unless GPIO2 is driven high. It goes through the RTC IO mux so the
// latch survives deep sleep.
static void main_power_hold(void)
{
    // Drive the pad high before releasing last cycle's hold, so it never floats.
    rtc_gpio_init(BOARD_HAL_MAIN_PWR_PIN);
    rtc_gpio_set_direction(BOARD_HAL_MAIN_PWR_PIN, RTC_GPIO_MODE_OUTPUT_ONLY);
    rtc_gpio_set_level(BOARD_HAL_MAIN_PWR_PIN, 1);
    rtc_gpio_hold_dis(BOARD_HAL_MAIN_PWR_PIN);
}

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing M5Paper v1.1 Board HAL");

    main_power_hold();

    // Release the remaining pad holds latched by the previous deep-sleep cycle.
    gpio_hold_dis(BOARD_HAL_EPD_ENABLE_PIN);
    gpio_hold_dis(BOARD_HAL_EXT_PWR_EN_PIN);

    // Undo prepare_for_sleep()'s rtc_gpio_isolate() on MOSI, which survives
    // deep sleep and would leave the SPI bus with a dead MOSI.
    rtc_gpio_hold_dis(BOARD_HAL_SPI_MOSI_PIN);
    rtc_gpio_deinit(BOARD_HAL_SPI_MOSI_PIN);

    // EPD_PWR_EN feeds the IT8951 and panel bias. EXT_PWR_EN only feeds the
    // Grove ports; keep it off to save power.
    gpio_config_t rail_cfg = {
        .pin_bit_mask = (1ULL << BOARD_HAL_EPD_ENABLE_PIN) | (1ULL << BOARD_HAL_EXT_PWR_EN_PIN),
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&rail_cfg);
    gpio_set_level(BOARD_HAL_EXT_PWR_EN_PIN, 0);
    gpio_set_level(BOARD_HAL_EPD_ENABLE_PIN, 1);
    // The IT8951 returns garbage device info if queried sooner, with no reset
    // line to recover (M5Stack's own driver also waits 1 s).
    vTaskDelay(pdMS_TO_TICKS(1000));

    ESP_LOGI(TAG, "Initializing SPI bus...");

    // Deselect both devices early to avoid contention on the shared bus.
    gpio_config_t cs_cfg = {
        .pin_bit_mask = (1ULL << BOARD_HAL_EPD_CS_PIN) | (1ULL << BOARD_HAL_SD_CS_PIN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&cs_cfg);
    gpio_set_level(BOARD_HAL_EPD_CS_PIN, 1);
    gpio_set_level(BOARD_HAL_SD_CS_PIN, 1);

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = BOARD_HAL_SPI_MISO_PIN,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        // The IT8951 driver streams in <=4000-byte bursts (same as the E1003);
        // a small DMA buffer leaves SD sector-read DMA unaffected.
        .max_transfer_sz = 4092,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_SCLK,
    };
    // MOSI/MISO are swapped relative to HSPI's IOMUX pins (MOSI 13, MISO 12), so
    // the bus goes through the GPIO matrix; fine, since the IT8951 runs at 4 MHz.
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,      // unused on IT8951
        .pin_rst = BOARD_HAL_EPD_RST_PIN,    // -1: reset is done by cycling the rail
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,  // HRDY
        .pin_cs1 = BOARD_HAL_EPD_CS1_PIN,    // unused
        // The rail is already up; don't let the driver toggle it again.
        .pin_enable = -1,
        .panel_w = BOARD_HAL_EPD_PANEL_WIDTH,
        .panel_h = BOARD_HAL_EPD_PANEL_HEIGHT,
        .vcom_mv = BOARD_HAL_EPD_VCOM_MV,
    };
    epaper_init(&ep_cfg);

#ifdef CONFIG_HAS_SDCARD
    ESP_LOGI(TAG, "Initializing SD card (SPI)...");
    sdcard_config_t sd_cfg = {
        .mount_point = "/storage",
        .host_id = SPI2_HOST,
        .cs_pin = BOARD_HAL_SD_CS_PIN,
    };

    esp_err_t sd_ret = sdcard_init(&sd_cfg);
    if (sd_ret == ESP_OK) {
        ESP_LOGI(TAG, "SD card initialized successfully");
    } else {
        ESP_LOGW(TAG, "SD card initialization failed: %s", esp_err_to_name(sd_ret));
    }
#endif

    board_hal_battery_adc_init();

    i2c_master_bus_config_t i2c_bus_config = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = 0,
        .scl_io_num = BOARD_HAL_I2C_SCL_PIN,
        .sda_io_num = BOARD_HAL_I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t i2c_ret = i2c_new_master_bus(&i2c_bus_config, &i2c_bus);
    if (i2c_ret == ESP_OK) {
        if (sensor_init(i2c_bus) == ESP_OK) {
            ESP_LOGI(TAG, "SHT30 sensor initialized");
            // Lets the IT8951 pick the right waveform for the temperature.
            float temp_c = 0.0f, humidity = 0.0f;
            if (sensor_read(&temp_c, &humidity) == ESP_OK) {
                epaper_set_temperature((int8_t) lroundf(temp_c));
                ESP_LOGI(TAG, "Panel temperature set to %.1f C", temp_c);
            }
        }
        // The BM8563 is a PCF8563 clone and shares its register map.
        if (pcf8563_init(i2c_bus) == ESP_OK) {
            ESP_LOGI(TAG, "BM8563 RTC initialized");
        }
    } else {
        ESP_LOGE(TAG, "Failed to initialize I2C bus: %s", esp_err_to_name(i2c_ret));
    }

    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    ESP_LOGI(TAG, "Preparing M5Paper v1.1 for sleep");

    if (sensor_is_available()) {
        sensor_sleep();
        ESP_LOGI(TAG, "SHT30 sensor put to sleep");
    }

    // Cutting the rail also resets the IT8951 for the next wake.
    epaper_enter_deepsleep();
    gpio_set_level(BOARD_HAL_EPD_ENABLE_PIN, 0);

#ifdef CONFIG_HAS_SDCARD
    sdcard_deinit();
#endif

    // MOSI (GPIO12) is the MTDI strapping pin: if high at the wake reset, the
    // chip selects 1.8V flash and fails to boot. Isolate it so it settles low
    // (as ESP-IDF's deep-sleep example does).
    rtc_gpio_isolate(BOARD_HAL_SPI_MOSI_PIN);

    battery_adc_destroy(vbat_adc);
    vbat_adc = NULL;

    // If MAIN_PWR drops, the board powers off and a timer wake never happens.
    // It is an RTC pad, so it needs the RTC latch; the rail pins are digital pads.
    rtc_gpio_set_level(BOARD_HAL_MAIN_PWR_PIN, 1);
    rtc_gpio_hold_en(BOARD_HAL_MAIN_PWR_PIN);
    gpio_hold_en(BOARD_HAL_EPD_ENABLE_PIN);
    gpio_hold_en(BOARD_HAL_EXT_PWR_EN_PIN);
    gpio_deep_sleep_hold_en();

    return ESP_OK;
}

bool board_hal_is_battery_connected(void)
{
    return board_hal_get_battery_voltage() > 500;
}

int board_hal_get_battery_voltage(void)
{
    if (!vbat_adc) {
        board_hal_battery_adc_init();
        if (!vbat_adc)
            return -1;
    }
    return battery_adc_read_mv(vbat_adc);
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
    // The charger (IP5306-class) exposes no status line and there's no I2C charger.
    return false;
}

bool board_hal_is_usb_connected(void)
{
    // Not detectable: no VBUS sense, no I2C charger, no USB-Serial-JTAG.
    return false;
}

void board_hal_shutdown(void)
{
    // TODO: a real shutdown would drop the GPIO2 latch (the side button brings
    // it back); unused by main/ and untested, so this deep-sleeps like the others.
    ESP_LOGI(TAG, "Shutdown requested, entering deep sleep");
    board_hal_prepare_for_sleep();
    esp_deep_sleep_start();
}

esp_err_t board_hal_rtc_init(void)
{
    return pcf8563_is_available() ? ESP_OK : ESP_ERR_NOT_FOUND;
}

esp_err_t board_hal_rtc_get_time(time_t *t)
{
    return pcf8563_read_time(t);
}

esp_err_t board_hal_rtc_set_time(time_t t)
{
    return pcf8563_write_time(t);
}

bool board_hal_rtc_is_available(void)
{
    return pcf8563_is_available();
}

void board_hal_led_set(board_hal_led_t led, bool on)
{
    // No user-controllable LED on this board
    (void) led;
    (void) on;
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

static const epaper_panel_t *const s_panels[] = {
    &epaper_panel_4in7_ed047tc2,
};

const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = sizeof(s_panels) / sizeof(s_panels[0]);
    return s_panels;
}
