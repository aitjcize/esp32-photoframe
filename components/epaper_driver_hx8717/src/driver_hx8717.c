// HX8717 with a 4.2" 400x300 panel in black, white, yellow and red (Good
// Display's GDEY0420F51 family), as in the PicPak.
//
// Registers, reset timing and clock are the ones the PicPak's own firmware
// uses, as documented by the open-PicPak project. The vertical scan is the one
// GxEPD2_420c_GDEY0420F51 sets: PicPak's firmware scans the other way and turns
// its pictures upside down first.

#include <assert.h>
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
#endif

static const char *TAG = "epaper_hx8717";

#define EPD_WIDTH 400
#define EPD_HEIGHT 300
// Rows as the caller packs them (2 pixels per byte) and as the panel takes them
#define SRC_ROW_BYTES (EPD_WIDTH / 2)
#define ROW_BYTES (EPD_WIDTH / 4)

#define SPI_CLOCK_HZ (1 * 1000 * 1000)

// A refresh takes about 19 s
#define STEP_TIMEOUT_MS 2000
#define REFRESH_TIMEOUT_MS 40000

// PSR: scan up, shift right. Flipping both turns the picture by 180 degrees.
#define PSR_SCAN 0x0F
#define PSR_SCAN_FLIP 0x0C

static epaper_config_t g_cfg;
static spi_device_handle_t spi;
static bool s_mirror = false;  // epaper_panel_t.mirror
static bool s_display_succeeded;
static bool s_stream_ok;

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t pm_lock = NULL;
#endif

static void pm_acquire(void)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
}

static void pm_release(void)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
}

static void spi_begin(void)
{
    esp_err_t ret = spi_device_acquire_bus(spi, portMAX_DELAY);
    assert(ret == ESP_OK);
    (void) ret;
    gpio_set_level(g_cfg.pin_cs, 0);
}

static void spi_end(void)
{
    gpio_set_level(g_cfg.pin_cs, 1);
    spi_device_release_bus(spi);
}

static void spi_send(spi_transaction_t *t)
{
    esp_err_t ret = spi_device_polling_start(spi, t, portMAX_DELAY);
    if (ret == ESP_OK) {
        ret = spi_device_polling_end(spi, portMAX_DELAY);
    }
    assert(ret == ESP_OK);
}

// `data` must be in internal RAM
static void spi_write(const uint8_t *data, size_t len)
{
    gpio_set_level(g_cfg.pin_dc, 1);
    spi_transaction_t t = {.length = len * 8, .tx_buffer = data};
    spi_send(&t);
}

// Command and data in a single CS window
static void cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
    gpio_set_level(g_cfg.pin_dc, 0);
    spi_begin();
    spi_transaction_ext_t cmd_t = {
        .command_bits = 8,
        .base = {.flags = SPI_TRANS_VARIABLE_CMD, .cmd = cmd},
    };
    spi_send(&cmd_t.base);
    if (len > 0) {
        uint8_t buf[16];
        assert(len <= sizeof(buf));
        memcpy(buf, data, len);
        spi_write(buf, len);
    }
    spi_end();
}

// Whole rows, two pixels per byte
static void send_rows(const uint8_t *data, size_t len)
{
    uint8_t row[ROW_BYTES];
    for (size_t off = 0; off + SRC_ROW_BYTES <= len; off += SRC_ROW_BYTES) {
        epaper_row_bwry(row, data + off, EPD_WIDTH, s_mirror);
        spi_begin();
        spi_write(row, sizeof(row));
        spi_end();
    }
}

static bool wait_busy(const char *label, int timeout_ms)
{
    vTaskDelay(pdMS_TO_TICKS(10));
    int waited_ms = 0;
    while (gpio_get_level(g_cfg.pin_busy) == 0) {
        vTaskDelay(pdMS_TO_TICKS(10));
        waited_ms += 10;
        if (waited_ms > timeout_ms) {
            ESP_LOGW(TAG, "[%s] BUSY timeout after %d ms", label, timeout_ms);
            return false;
        }
    }
    return true;
}

// A 5 ms pulse doesn't wake the controller from its deep sleep
static void hw_reset(void)
{
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(g_cfg.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
}

// Wake the panel and open its frame memory for a frame
static bool frame_begin(bool flip_180)
{
    const uint8_t scan = flip_180 ? PSR_SCAN ^ PSR_SCAN_FLIP : PSR_SCAN;

    hw_reset();
    if (!wait_busy("reset", STEP_TIMEOUT_MS)) {
        return false;
    }
    cmd_data(0x00, (uint8_t[]){scan, 0x29}, 2);              // PSR
    cmd_data(0x01, (uint8_t[]){0x07, 0x00}, 2);              // PWRR
    cmd_data(0x06, (uint8_t[]){0x0F, 0x8B, 0x9C, 0x96}, 4);  // BTST
    cmd_data(0x30, (uint8_t[]){0x08}, 1);                    // PLL
    cmd_data(0x50, (uint8_t[]){0x37}, 1);                    // CDI: white border
    cmd_data(0x61, (uint8_t[]){0x01, 0x90, 0x01, 0x2C}, 4);  // TRES: 400x300
    cmd_data(0x65, (uint8_t[]){0x00, 0x00, 0x00, 0x00}, 4);  // GSST
    cmd_data(0xE7, (uint8_t[]){0x96}, 1);
    cmd_data(0xE9, (uint8_t[]){0x01}, 1);
    cmd_data(0xFF, (uint8_t[]){0xA5}, 1);
    cmd_data(0x04, NULL, 0);  // PON
    if (!wait_busy("power_on", STEP_TIMEOUT_MS)) {
        return false;
    }
    // The window: columns 0-399, rows 0-299
    cmd_data(0x83, (uint8_t[]){0x00, 0x00, 0x01, 0x8F, 0x00, 0x00, 0x01, 0x2B, 0x00}, 9);
    cmd_data(0x10, NULL, 0);  // DTM
    return true;
}

// A refresh wait that times out may still have redrawn; it counts as failed
static bool frame_refresh(void)
{
    cmd_data(0x12, (uint8_t[]){0x00}, 1);  // DRF
    return wait_busy("refresh", REFRESH_TIMEOUT_MS);
}

static void frame_end(void)
{
    cmd_data(0x02, (uint8_t[]){0x00}, 1);  // POF
    wait_busy("power_off", STEP_TIMEOUT_MS);
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DSLP
}

static void hx8717_init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    (void) panel;
    g_cfg = *cfg;
    ESP_LOGI(TAG, "Initializing HX8717 (4.2\" four-color) E-Paper Driver");

    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = SPI_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = -1,  // CS is manually controlled
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(g_cfg.spi_host, &devcfg, &spi));

    // Levels before enabling outputs, to avoid glitches
    gpio_set_level(g_cfg.pin_cs, 1);
    gpio_set_level(g_cfg.pin_dc, 0);
    gpio_set_level(g_cfg.pin_rst, 1);
    gpio_config_t out_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_rst) | (1ULL << g_cfg.pin_dc) | (1ULL << g_cfg.pin_cs),
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&out_conf));
    gpio_config_t in_conf = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_busy),
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&in_conf));

#ifdef CONFIG_PM_ENABLE
    esp_err_t ret = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create PM lock: %s", esp_err_to_name(ret));
    }
#endif
}

static bool hx8717_stream_begin(bool flip_180)
{
    pm_acquire();
    s_stream_ok = frame_begin(flip_180);
    return s_stream_ok;
}

static void hx8717_stream_write(const uint8_t *data, size_t len)
{
    if (s_stream_ok) {
        send_rows(data, len);
    }
}

static bool hx8717_stream_end(bool refresh)
{
    bool ok = s_stream_ok && (!refresh || frame_refresh());
    frame_end();
    s_stream_ok = false;
    pm_release();
    ESP_LOGI(TAG, "Display update %s", !ok ? "failed" : refresh ? "complete" : "abandoned");
    return ok;
}

static void hx8717_display(uint8_t *image)
{
    hx8717_stream_begin(false);
    hx8717_stream_write(image, SRC_ROW_BYTES * EPD_HEIGHT);
    s_display_succeeded = hx8717_stream_end(true);
}

static bool hx8717_last_display_succeeded(void)
{
    return s_display_succeeded;
}

static void hx8717_clear(uint8_t *image, uint8_t color)
{
    // The caller then displays the buffer
    memset(image, (color << 4) | color, SRC_ROW_BYTES * EPD_HEIGHT);
}

static void hx8717_set_mirror(bool mirror)
{
    s_mirror = mirror;
}

// Already asleep after each update, but not after a power-up. BUSY stays low
// in deep sleep, so there is nothing to wait for. The panel keeps its power,
// so its lines need no parking.
static void hx8717_enter_deepsleep(void)
{
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DSLP
}

static uint16_t hx8717_get_width(void)
{
    return EPD_WIDTH;
}

static uint16_t hx8717_get_height(void)
{
    return EPD_HEIGHT;
}

const epaper_driver_t epaper_driver_hx8717 = {
    .init = hx8717_init,
    .display = hx8717_display,
    .last_display_succeeded = hx8717_last_display_succeeded,
    .stream_begin = hx8717_stream_begin,
    .stream_write = hx8717_stream_write,
    .stream_end = hx8717_stream_end,
    .clear = hx8717_clear,
    .enter_deepsleep = hx8717_enter_deepsleep,
    .set_mirror = hx8717_set_mirror,
    .set_temperature = NULL,
    .get_width = hx8717_get_width,
    .get_height = hx8717_get_height,
};

const epaper_panel_t epaper_panel_4in2_bwry = {
    .id = "4in2_bwry",
    .label = "4.2\" 4-color (400x300)",
    .display_type = "bwry",
    .driver = &epaper_driver_hx8717,
};
