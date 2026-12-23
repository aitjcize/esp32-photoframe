// Seeed 4.26" SSD1677, full refresh using the controller's OTP waveform.
// Register settings follow Seeed_GFX2's Driver_SSD1677 and 4.26" panel config.
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "epaper_row.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef CONFIG_PM_ENABLE
#include "esp_pm.h"
static esp_pm_lock_handle_t pm_lock;
#endif

enum { WIDTH = 800, HEIGHT = 480 };
static const char *TAG = "epaper_ssd1677";
static epaper_config_t pins;
static spi_device_handle_t spi;
static bool mirrored;
static bool succeeded;

static bool write_bytes(bool data, const uint8_t *buf, size_t len)
{
    spi_transaction_t tx = {.length = len * 8, .tx_buffer = buf};
    if (spi_device_acquire_bus(spi, portMAX_DELAY) != ESP_OK) {
        return false;
    }
    gpio_set_level(pins.pin_dc, data);
    gpio_set_level(pins.pin_cs, 0);
    esp_err_t err = spi_device_polling_transmit(spi, &tx);
    gpio_set_level(pins.pin_cs, 1);
    spi_device_release_bus(spi);
    return err == ESP_OK;
}

static bool command(uint8_t cmd)
{
    return write_bytes(false, &cmd, 1);
}

static bool ready(void)
{
    // BUSY is active high. Give the controller time to assert it first.
    for (int i = 0; i < 4000; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (!gpio_get_level(pins.pin_busy)) {
            return true;
        }
    }
    ESP_LOGW(TAG, "BUSY timeout after 40s");
    return false;
}

// A low pin alone may mean the controller ignored the refresh command.
static bool wait_refresh(void)
{
    for (int i = 0; i < 100; ++i) {
        if (gpio_get_level(pins.pin_busy)) {
            return ready();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "Refresh did not start within 1s");
    return false;
}

static bool refresh(const uint8_t *image)
{
    gpio_set_level(pins.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(pins.pin_rst, 1);
    if (!ready() || !command(0x12) || !ready()) {
        return false;
    }

    // Increment X then Y over the full 800x480 RAM window, origin (0,0).
    const struct {
        uint8_t cmd, len, data[5];
    } setup[] = {
        {0x0c, 5, {0xae, 0xc7, 0xc3, 0xc0, 0x80}},  // booster
        {0x3c, 1, {0x05}},                          // border
        {0x01, 3, {0xdf, 0x01, 0x02}},              // 480 gates
        {0x11, 1, {0x03}},
        {0x44, 4, {0, 0, 0x1f, 0x03}},
        {0x45, 4, {0, 0, 0xdf, 0x01}},
        {0x18, 1, {0x80}},  // internal temperature sensor
        {0x4e, 2, {0, 0}},
        {0x4f, 2, {0, 0}},
    };
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i) {
        if (!command(setup[i].cmd) || !write_bytes(true, setup[i].data, setup[i].len)) {
            return false;
        }
    }

    if (!ready() || !command(0x24)) {
        return false;
    }
    uint8_t row[WIDTH / 8];
    for (int y = 0; y < HEIGHT; ++y) {
        epaper_row_bw_plane(row, image + y * (WIDTH / 2), WIDTH, mirrored);
        if (!write_bytes(true, row, sizeof(row))) {
            return false;
        }
    }
    return command(0x22) && write_bytes(true, (uint8_t[]){0xf7}, 1) && command(0x20) &&
           wait_refresh();
}

static void display(uint8_t *image)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    succeeded = image && refresh(image);
    if (!succeeded) {
        ESP_LOGE(TAG, "Display update failed");
    }
    if (!gpio_get_level(pins.pin_busy)) {
        if (!command(0x10) || !write_bytes(true, (uint8_t[]){1}, 1)) {
            ESP_LOGW(TAG, "Panel sleep failed");
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
}

static void init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    (void) panel;
    pins = *cfg;
    succeeded = false;
    spi_device_interface_config_t device = {
        .clock_speed_hz = 10000000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(pins.spi_host, &device, &spi));

    gpio_hold_dis(pins.pin_cs);
    gpio_hold_dis(pins.pin_dc);
    gpio_hold_dis(pins.pin_rst);
    gpio_set_level(pins.pin_cs, 1);
    gpio_set_level(pins.pin_dc, 0);
    gpio_set_level(pins.pin_rst, 1);
    gpio_config_t outputs = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << pins.pin_rst) | (1ULL << pins.pin_dc) | (1ULL << pins.pin_cs),
    };
    gpio_config_t busy = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = 1ULL << pins.pin_busy,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&outputs));
    ESP_ERROR_CHECK(gpio_config(&busy));
    if (pins.pin_enable >= 0) {
        gpio_hold_dis(pins.pin_enable);
        outputs.pin_bit_mask = 1ULL << pins.pin_enable;
        ESP_ERROR_CHECK(gpio_config(&outputs));
        gpio_set_level(pins.pin_enable, 1);
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#ifdef CONFIG_PM_ENABLE
    ESP_ERROR_CHECK_WITHOUT_ABORT(
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock));
#endif
}

static void enter_deepsleep(void)
{
    // The controller sleeps after refresh. Park the pins before removing its supply.
    epaper_sleep_plan_t plan = epaper_sleep_plan(&pins);
    if (plan.park_lines) {
        gpio_set_level(pins.pin_cs, 0);
        gpio_set_level(pins.pin_dc, 0);
        gpio_set_level(pins.pin_rst, 0);
        gpio_hold_en(pins.pin_cs);
        gpio_hold_en(pins.pin_dc);
        gpio_hold_en(pins.pin_rst);
        if (plan.cut_enable) {
            gpio_set_level(pins.pin_enable, 0);
            gpio_hold_en(pins.pin_enable);
        }
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
        gpio_deep_sleep_hold_en();
#endif
    }
}

static void clear(uint8_t *image, uint8_t color)
{
    (void) color;
    if (image) {
        memset(image, 0xff, WIDTH * HEIGHT / 2);
    }
}

static void set_mirror(bool mirror)
{
    mirrored = mirror;
}

static bool last_display_succeeded(void)
{
    return succeeded;
}

static uint16_t get_width(void)
{
    return WIDTH;
}

static uint16_t get_height(void)
{
    return HEIGHT;
}

static const epaper_driver_t driver = {
    .init = init,
    .display = display,
    .last_display_succeeded = last_display_succeeded,
    .clear = clear,
    .enter_deepsleep = enter_deepsleep,
    .set_mirror = set_mirror,
    .get_width = get_width,
    .get_height = get_height,
};

const epaper_panel_t epaper_panel_4in26_bw = {
    .id = "4in26_bw",
    .label = "4.26\" black and white (800x480)",
    .display_type = "bw",
    .connector = "24-pin",
    .mirror = true,
    .driver = &driver,
};
