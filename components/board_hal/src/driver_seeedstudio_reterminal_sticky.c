#include "board_hal.h"
#include "bq27220.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "esp_log.h"
#include "pcf8563.h"
#include "sd_power.h"
#include "sdcard.h"
#include "sensor.h"

static const char *TAG = "board_hal_sticky";
static i2c_master_dev_handle_t gauge;

static void hold_output(gpio_num_t pin, int high)
{
    // Preload before releasing the deep-sleep hold, especially on the power latch.
    gpio_set_level(pin, high);
    gpio_set_direction(pin, GPIO_MODE_OUTPUT);
    gpio_hold_dis(pin);
    gpio_hold_en(pin);
}

void board_hal_hold_power(void)
{
    hold_output(BOARD_HAL_POWER_HOLD, 1);
    hold_output(BOARD_HAL_POWER_LOCK, 1);
    gpio_deep_sleep_hold_en();
}

static void init_sensors(void)
{
    i2c_master_bus_handle_t bus;
    i2c_master_bus_config_t config = {
        .i2c_port = 0,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .scl_io_num = BOARD_HAL_I2C_SCL_PIN,
        .sda_io_num = BOARD_HAL_I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    if (i2c_new_master_bus(&config, &bus) != ESP_OK) {
        ESP_LOGW(TAG, "Sensor bus unavailable");
        return;
    }
    sensor_init(bus);
    pcf8563_init(bus);
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = 0x55,
        .scl_speed_hz = 100000,
    };
    if (i2c_master_probe(bus, cfg.device_address, 100) != ESP_OK ||
        i2c_master_bus_add_device(bus, &cfg, &gauge) != ESP_OK) {
        ESP_LOGW(TAG, "BQ27220 unavailable");
    }
}

esp_err_t board_hal_init(void)
{
    hold_output(BOARD_HAL_CHARGE_EN_N, 0);
    hold_output(BOARD_HAL_TOUCH_EN, 0);
    hold_output(BOARD_HAL_TOUCH_RST, 0);
    hold_output(BOARD_HAL_MIC_EN, 0);
    hold_output(BOARD_HAL_BUZZER, 0);
    gpio_set_direction(BOARD_HAL_USB_DETECT, GPIO_MODE_INPUT);
    gpio_hold_dis(BOARD_HAL_SD_PWR_PIN);
    sd_power_discharge(BOARD_HAL_SD_PWR_PIN, BOARD_HAL_SD_CS_PIN);

    spi_bus_config_t bus = {
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = BOARD_HAL_SPI_MISO_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .data4_io_num = -1,
        .data5_io_num = -1,
        .data6_io_num = -1,
        .data7_io_num = -1,
        .max_transfer_sz = 4092,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus, SPI_DMA_CH_AUTO));
    epaper_config_t panel = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_cs1 = -1,
        .pin_dc = BOARD_HAL_EPD_DC_PIN,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_enable = BOARD_HAL_EPD_ENABLE_PIN,
    };
    epaper_init(&panel);
    sd_power_on(BOARD_HAL_SD_PWR_PIN, BOARD_HAL_SD_CS_PIN);
    sdcard_config_t sd = {
        .mount_point = "/storage", .host_id = SPI2_HOST, .cs_pin = BOARD_HAL_SD_CS_PIN};
    if (sdcard_init(&sd) != ESP_OK) {
        ESP_LOGW(TAG, "No SD storage; using flash");
    }
    init_sensors();
    return ESP_OK;
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    if (sensor_is_available()) {
        sensor_sleep();
    }
    sdcard_deinit();
    epaper_enter_deepsleep();
    hold_output(BOARD_HAL_SD_PWR_PIN, 0);
    return ESP_OK;
}

static bool gauge_read(uint8_t reg, uint8_t data[2])
{
    return gauge && i2c_master_transmit_receive(gauge, &reg, 1, data, 2, 100) == ESP_OK;
}

int board_hal_get_battery_voltage(void)
{
    return bq27220_voltage_mv(gauge_read);
}

bool board_hal_is_battery_connected(void)
{
    return board_hal_get_battery_voltage() > 500;
}

int board_hal_get_battery_percent(void)
{
    return bq27220_percent(gauge_read);
}

bool board_hal_is_usb_connected(void)
{
    return gpio_get_level(BOARD_HAL_USB_DETECT);
}

bool board_hal_is_charging(void)
{
    return bq27220_charging(gauge_read, board_hal_is_usb_connected());
}

void board_hal_led_set(board_hal_led_t led, bool on)
{
    (void) led;
    (void) on;
}

static const epaper_panel_t *const panels[] = {&epaper_panel_3in97_gray4};
const epaper_panel_t *const *board_hal_get_panels(size_t *count)
{
    *count = 1;
    return panels;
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
