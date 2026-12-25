#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "board_hal.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "epaper.h"
#include "esp_log.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "n32_proto.h"
#include "sdcard.h"

static const char *TAG = "board_hal_bloomin8_133_gen2";

#define N32_UART UART_NUM_1
// It misses a command now and then, on hardware the first after power-up and
// one sent right behind a reply
#define N32_ATTEMPTS 6
#define N32_REPLY_MS 500
#define N32_GAP_MS 50
// The N32 cuts the power about 1.5 s after it answers
#define N32_POWER_CUT_MS 5000

#define GAUGE_ADDR 0x24
#define CHARGER_ADDR 0x6B
#define CHARGER_STATUS_REG 0x08
#define I2C_TIMEOUT_MS 100
// The gauge can take 200 ms to answer after power-up
#define GAUGE_ATTEMPTS 8
#define GAUGE_RETRY_MS 25
// It can briefly read 0 % after power-up
#define FLAT_CONFIRM_MS 1000
#define SD_POWER_UP_MS 500

static SemaphoreHandle_t s_i2c_mutex;
static i2c_master_bus_handle_t s_i2c_bus;
static i2c_master_dev_handle_t s_gauge;
static i2c_master_dev_handle_t s_charger;

static SemaphoreHandle_t s_n32_mutex;
static SemaphoreHandle_t s_n32_replied;
static portMUX_TYPE s_n32_lock = portMUX_INITIALIZER_UNLOCKED;
static n32_type_t s_n32_awaited = N32_OTHER;
static n32_msg_t s_n32_reply;

static atomic_int s_request = BOARD_HAL_REQUEST_NONE;
static board_hal_wake_t s_wake = BOARD_HAL_WAKE_POWER_ON;
static uint32_t s_alarm_left;

static void n32_send(const char *command)
{
    // One write per line, so lines from two tasks can't interleave
    char line[48];
    int len = snprintf(line, sizeof(line), "%s\n", command);
    uart_write_bytes(N32_UART, line, len);
}

static void n32_report_battery(void)
{
    int percent = board_hal_get_battery_percent();
    if (percent < 0) {
        return;
    }
    char command[32];
    snprintf(command, sizeof(command), "AT+BATT,%d#", percent);
    n32_send(command);
    n32_send(board_hal_is_charging() ? "AT+CHARGING,1#" : "AT+CHARGING,0#");
}

static void n32_handle(const char *line)
{
    n32_msg_t msg = n32_parse(line);
    switch (msg.type) {
    case N32_BATTERY_QUERY:
        n32_report_battery();
        break;
    case N32_POWER_KEY:
        ESP_LOGI(TAG, "Power button pressed");
        atomic_store(&s_request, BOARD_HAL_REQUEST_SLEEP);
        break;
    case N32_RESTORE:
        ESP_LOGI(TAG, "Power button held twice");
        atomic_store(&s_request, BOARD_HAL_REQUEST_WIFI_SETUP);
        break;
    case N32_OTHER:
        ESP_LOGD(TAG, "N32: %s", line);
        break;
    default: {
        portENTER_CRITICAL(&s_n32_lock);
        bool awaited = msg.type == s_n32_awaited;
        if (awaited) {
            s_n32_reply = msg;
            s_n32_awaited = N32_OTHER;
        }
        portEXIT_CRITICAL(&s_n32_lock);
        if (awaited) {
            xSemaphoreGive(s_n32_replied);
        }
        break;
    }
    }
}

static void n32_task(void *arg)
{
    n32_line_t line = {0};
    while (1) {
        char c;
        if (uart_read_bytes(N32_UART, &c, 1, portMAX_DELAY) == 1 && n32_line_push(&line, c)) {
            n32_handle(line.text);
        }
    }
}

static bool n32_request(const char *command, n32_type_t type, n32_msg_t *reply)
{
    xSemaphoreTake(s_n32_mutex, portMAX_DELAY);
    bool ok = false;
    for (int i = 0; i < N32_ATTEMPTS && !ok; i++) {
        // Drop a reply that came after the previous wait gave up
        xSemaphoreTake(s_n32_replied, 0);
        portENTER_CRITICAL(&s_n32_lock);
        s_n32_awaited = type;
        portEXIT_CRITICAL(&s_n32_lock);
        vTaskDelay(pdMS_TO_TICKS(N32_GAP_MS));
        n32_send(command);
        if (xSemaphoreTake(s_n32_replied, pdMS_TO_TICKS(N32_REPLY_MS)) == pdTRUE) {
            portENTER_CRITICAL(&s_n32_lock);
            *reply = s_n32_reply;
            portEXIT_CRITICAL(&s_n32_lock);
            ok = reply->ok;
        }
        if (!ok) {
            ESP_LOGW(TAG, "N32 did not accept %s (attempt %d)", command, i + 1);
        }
    }
    portENTER_CRITICAL(&s_n32_lock);
    s_n32_awaited = N32_OTHER;
    portEXIT_CRITICAL(&s_n32_lock);
    xSemaphoreGive(s_n32_mutex);
    return ok;
}

static esp_err_t n32_init(void)
{
    s_n32_mutex = xSemaphoreCreateMutex();
    s_n32_replied = xSemaphoreCreateBinary();
    if (!s_n32_mutex || !s_n32_replied) {
        return ESP_ERR_NO_MEM;
    }
    const uart_config_t cfg = {
        .baud_rate = 921600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_XTAL,  // steady under frequency scaling
    };
    esp_err_t err = uart_driver_install(N32_UART, 1024, 0, 0, NULL, 0);
    if (err == ESP_OK) {
        err = uart_param_config(N32_UART, &cfg);
    }
    if (err == ESP_OK) {
        err = uart_set_pin(N32_UART, BOARD_HAL_N32_TX_PIN, BOARD_HAL_N32_RX_PIN, UART_PIN_NO_CHANGE,
                           UART_PIN_NO_CHANGE);
    }
    if (err != ESP_OK) {
        return err;
    }
    // End whatever the pins sent while they were being switched over
    uart_write_bytes(N32_UART, "\n", 1);
    return xTaskCreate(n32_task, "n32", 4096, NULL, 6, NULL) == pdPASS ? ESP_OK : ESP_ERR_NO_MEM;
}

static esp_err_t i2c_open(void)
{
    s_i2c_mutex = xSemaphoreCreateMutex();
    if (!s_i2c_mutex) {
        return ESP_ERR_NO_MEM;
    }
    i2c_master_bus_config_t bus_cfg = {
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .i2c_port = 0,
        .scl_io_num = BOARD_HAL_I2C_SCL_PIN,
        .sda_io_num = BOARD_HAL_I2C_SDA_PIN,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_cfg, &s_i2c_bus);
    if (err != ESP_OK) {
        return err;
    }
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = GAUGE_ADDR,
        .scl_speed_hz = 100000,
    };
    err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_gauge);
    if (err == ESP_OK) {
        dev_cfg.device_address = CHARGER_ADDR;
        err = i2c_master_bus_add_device(s_i2c_bus, &dev_cfg, &s_charger);
    }
    return err;
}

// The N32 drives this bus once the C5 is off, so let go of it for good
static void i2c_release(void)
{
    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    if (s_gauge) {
        i2c_master_bus_rm_device(s_gauge);
        s_gauge = NULL;
    }
    if (s_charger) {
        i2c_master_bus_rm_device(s_charger);
        s_charger = NULL;
    }
    if (s_i2c_bus) {
        i2c_del_master_bus(s_i2c_bus);
        s_i2c_bus = NULL;
    }
    const gpio_config_t floating = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << BOARD_HAL_I2C_SDA_PIN) | (1ULL << BOARD_HAL_I2C_SCL_PIN),
    };
    gpio_config(&floating);
    xSemaphoreGive(s_i2c_mutex);
}

static bool i2c_read(i2c_master_dev_handle_t *dev, uint8_t reg, uint8_t *data, size_t len)
{
    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    bool ok =
        *dev && i2c_master_transmit_receive(*dev, &reg, 1, data, len, I2C_TIMEOUT_MS) == ESP_OK;
    xSemaphoreGive(s_i2c_mutex);
    return ok;
}

static bool read_gauge(int *percent, int *millivolts)
{
    static atomic_bool tried;
    // Wait for a gauge still starting up, not for one that isn't there
    int attempts = atomic_exchange(&tried, true) ? 1 : GAUGE_ATTEMPTS;
    for (int i = 0; i < attempts; i++) {
        uint8_t regs[4];
        if (i2c_read(&s_gauge, 0, regs, sizeof(regs)) &&
            eta9002_decode(regs, percent, millivolts)) {
            return true;
        }
        if (i + 1 < attempts) {
            vTaskDelay(pdMS_TO_TICKS(GAUGE_RETRY_MS));
        }
    }
    return false;
}

static bool charger_read(uint8_t reg, uint8_t *value)
{
    return i2c_read(&s_charger, reg, value, 1);
}

static bool charger_write(uint8_t reg, uint8_t value)
{
    const uint8_t data[] = {reg, value};
    xSemaphoreTake(s_i2c_mutex, portMAX_DELAY);
    bool ok =
        s_charger && i2c_master_transmit(s_charger, data, sizeof(data), I2C_TIMEOUT_MS) == ESP_OK;
    xSemaphoreGive(s_i2c_mutex);
    return ok;
}

static bool battery_flat(void)
{
    return n32_battery_flat(board_hal_get_battery_percent(), board_hal_is_usb_connected());
}

// CS low, or it would feed the unpowered card
static void sdcard_power_off(void)
{
    gpio_set_level(BOARD_HAL_SD_ENABLE_PIN, 1);
    gpio_set_level(BOARD_HAL_SD_CS_PIN, 0);
    const gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << BOARD_HAL_SD_ENABLE_PIN) | (1ULL << BOARD_HAL_SD_CS_PIN),
    };
    ESP_ERROR_CHECK(gpio_config(&out));
}

static void init_pins(void)
{
    // Levels first, so enabling the outputs doesn't glitch the lines
    gpio_set_level(BOARD_HAL_STATUS_PIN, 0);
    gpio_set_level(BOARD_HAL_POWER_HOLD_PIN, 0);
    const gpio_config_t out = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << BOARD_HAL_STATUS_PIN) | (1ULL << BOARD_HAL_POWER_HOLD_PIN),
    };
    ESP_ERROR_CHECK(gpio_config(&out));
    const gpio_config_t sd_detect = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = 1ULL << BOARD_HAL_SD_DETECT_PIN,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&sd_detect));
    // Off until it is mounted. The panel's 620 ms start in between also resets
    // a card that was on when the chip restarted.
    sdcard_power_off();
    gpio_hold_dis(BOARD_HAL_SD_ENABLE_PIN);
    gpio_hold_dis(BOARD_HAL_SD_CS_PIN);
}

static void mount_sdcard(void)
{
    if (gpio_get_level(BOARD_HAL_SD_DETECT_PIN)) {
        ESP_LOGI(TAG, "No SD card");
        return;
    }
    gpio_set_level(BOARD_HAL_SD_CS_PIN, 1);
    gpio_set_level(BOARD_HAL_SD_ENABLE_PIN, 0);
    vTaskDelay(pdMS_TO_TICKS(SD_POWER_UP_MS));
    const sdcard_config_t sd_cfg = {
        .mount_point = "/storage",
        .host_id = SPI2_HOST,
        .cs_pin = BOARD_HAL_SD_CS_PIN,
    };
    // Storage falls back to internal flash
    if (sdcard_init(&sd_cfg) != ESP_OK) {
        ESP_LOGW(TAG, "SD card not usable");
        sdcard_power_off();
    }
}

esp_err_t board_hal_init(void)
{
    ESP_LOGI(TAG, "Initializing %s Board HAL", BOARD_HAL_NAME);
    init_pins();

    if (i2c_open() != ESP_OK) {
        ESP_LOGW(TAG, "Battery gauge and charger unavailable");
    } else if (!eta69631_setup(charger_read, charger_write)) {
        ESP_LOGW(TAG, "Charger not set up");
    }
    ESP_ERROR_CHECK(n32_init());

    if (esp_reset_reason() == ESP_RST_POWERON) {
        n32_msg_t reply;
        if (n32_request("AT+GETBOOT?#", N32_BOOT, &reply)) {
            s_wake = reply.wake;
            if (n32_request("AT+GETCRON?#", N32_ALARM_LEFT, &reply)) {
                s_alarm_left = reply.seconds;
            }
        }
        ESP_LOGI(TAG, "Powered on by the N32: wake %d, alarm in %lu s", s_wake,
                 (unsigned long) s_alarm_left);
    }

    spi_bus_config_t bus_cfg = {
        .mosi_io_num = BOARD_HAL_SPI_MOSI_PIN,
        .miso_io_num = BOARD_HAL_SPI_MISO_PIN,
        .sclk_io_num = BOARD_HAL_SPI_SCLK_PIN,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 4092,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(SPI2_HOST, &bus_cfg, SPI_DMA_CH_AUTO));

    epaper_config_t ep_cfg = {
        .spi_host = SPI2_HOST,
        .pin_cs = BOARD_HAL_EPD_CS_PIN,
        .pin_dc = -1,
        .pin_rst = BOARD_HAL_EPD_RST_PIN,
        .pin_busy = BOARD_HAL_EPD_BUSY_PIN,
        .pin_cs1 = BOARD_HAL_EPD_CS1_PIN,
        .nca_bloomin8_gen2 = true,
        .pin_enable = BOARD_HAL_EPD_ENABLE_PIN,
    };
    epaper_init(&ep_cfg);
    mount_sdcard();
    return ESP_OK;
}

board_hal_wake_t board_hal_get_wake(void)
{
    return s_wake;
}

uint32_t board_hal_get_alarm_left(void)
{
    return s_alarm_left;
}

const char *board_hal_get_bt_wake_mac(void)
{
    // Only the HTTP server's task asks. An N32 that never answers holds it up
    // for seconds, so not on every request.
    static int tries_left = 3;
    static char mac[18];
    if (!mac[0] && tries_left > 0) {
        tries_left--;
        n32_msg_t reply;
        if (n32_request("AT+BTMAC?#", N32_BT_MAC, &reply)) {
            memcpy(mac, reply.mac, sizeof(mac));
        }
    }
    return mac;
}

void board_hal_set_bt_wake_name(const char *name)
{
    char command[40];
    snprintf(command, sizeof(command), "AT+SETNAME,%.11s#", name);
    n32_msg_t reply;
    n32_request(command, N32_NAME_SET, &reply);
}

board_hal_request_t board_hal_take_request(void)
{
    return atomic_exchange(&s_request, BOARD_HAL_REQUEST_NONE);
}

esp_err_t board_hal_prepare_for_sleep(void)
{
    epaper_enter_deepsleep();
    sdcard_deinit();
    sdcard_power_off();
    // For the deep sleep that follows if the N32 doesn't cut the power
    gpio_hold_en(BOARD_HAL_SD_ENABLE_PIN);
    gpio_hold_en(BOARD_HAL_SD_CS_PIN);
    return ESP_OK;
}

esp_err_t board_hal_power_off(uint32_t wake_seconds)
{
    // For the deep sleep that follows a failure here: the N32 owns the key, so
    // only what it sends can wake the chip
    esp_sleep_enable_ext1_wakeup_io(1ULL << BOARD_HAL_N32_RX_PIN, ESP_EXT1_WAKEUP_ANY_LOW);

    // More scheduled wakes would drain a flat battery to its cut-off
    bool flat = battery_flat();
    if (flat) {
        vTaskDelay(pdMS_TO_TICKS(FLAT_CONFIRM_MS));
        flat = battery_flat();
    }
    if (flat) {
        ESP_LOGW(TAG, "Battery flat: staying off until it is charged");
        wake_seconds = 0;
    }

    char command[32];
    snprintf(command, sizeof(command), "AT+SETCRON,%lu#", (unsigned long) wake_seconds);
    n32_msg_t reply;
    // Powered off without its alarm, the frame would never wake
    if (!n32_request(command, N32_ALARM_SET, &reply)) {
        ESP_LOGE(TAG, "N32 alarm not set; keeping the power on");
        return ESP_FAIL;
    }

    i2c_release();
    // After SHUTDOWN the N32 ignores the alarm and waits for the charge to come back
    if (!n32_request(flat ? "AT+SHUTDOWN#" : "AT+POWEROFF#", N32_POWER_OFF, &reply)) {
        ESP_LOGE(TAG, "N32 did not cut the power");
        return ESP_ERR_TIMEOUT;
    }
    vTaskDelay(pdMS_TO_TICKS(N32_POWER_CUT_MS));
    ESP_LOGE(TAG, "Still powered after the N32 agreed to cut it");
    return ESP_FAIL;
}

bool board_hal_is_battery_connected(void)
{
    return board_hal_get_battery_voltage() > 2500;
}

int board_hal_get_battery_voltage(void)
{
    int percent, millivolts;
    return read_gauge(&percent, &millivolts) ? millivolts : -1;
}

int board_hal_get_battery_percent(void)
{
    int percent, millivolts;
    return read_gauge(&percent, &millivolts) ? percent : -1;
}

bool board_hal_is_charging(void)
{
    uint8_t status;
    return i2c_read(&s_charger, CHARGER_STATUS_REG, &status, 1) && eta69631_charging(status);
}

bool board_hal_is_usb_connected(void)
{
    uint8_t status;
    return i2c_read(&s_charger, CHARGER_STATUS_REG, &status, 1) && eta69631_power_good(status);
}

// The N32 only counts down an alarm; power_manager restores the clock from it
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
