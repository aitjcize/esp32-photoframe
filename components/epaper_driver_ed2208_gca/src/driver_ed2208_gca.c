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

static const char *TAG = "epaper_ed2208_gca";

static epaper_config_t g_cfg;

// PSR byte-0 bits that reverse the gate (UD) and source (SHL) scan directions;
// flipping both shows the frame rotated by 180 degrees (streamed updates only)
#define PSR_SCAN_FLIP 0x0C
static bool s_flip_180 = false;
static spi_device_handle_t spi;
// epaper_panel_t.mirror
static bool s_mirror = false;
static bool s_display_succeeded;
// Whether the panel takes the rows of the streamed frame under way
static bool s_stream_ok;

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t pm_lock = NULL;
#endif

#define EPD_WIDTH 800
#define EPD_HEIGHT 480
// 2 pixels per byte
#define EPD_BUF_SIZE (EPD_WIDTH / 2 * EPD_HEIGHT)

#define DEFAULT_SPI_HZ (20 * 1000 * 1000)
#define SPI_MAX_CHUNK 4092
// Per CS window
#define DATA_CHUNK_SIZE 128

static void spi_begin(void)
{
    esp_err_t ret = spi_device_acquire_bus(spi, portMAX_DELAY);
    assert(ret == ESP_OK);
}

static void spi_end(void)
{
    spi_device_release_bus(spi);
}

static void spi_write(const uint8_t *data, size_t len)
{
    spi_transaction_t t = {};
    t.rxlength = 0;
    while (len > 0) {
        size_t chunk = (len > SPI_MAX_CHUNK) ? SPI_MAX_CHUNK : len;
        t.length = chunk * 8;
        t.tx_buffer = data;
        esp_err_t ret = spi_device_polling_start(spi, &t, portMAX_DELAY);
        if (ret == ESP_OK) {
            ret = spi_device_polling_end(spi, portMAX_DELAY);
        }
        assert(ret == ESP_OK);
        data += chunk;
        len -= chunk;
    }
}

// Command and data in a single CS window
static void cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
    gpio_set_level(g_cfg.pin_dc, 0);  // command
    spi_begin();
    gpio_set_level(g_cfg.pin_cs, 0);

    spi_transaction_ext_t cmd_t = {
        .command_bits = 8,
        .base =
            {
                .flags = SPI_TRANS_VARIABLE_CMD,
                .cmd = cmd,
            },
    };
    esp_err_t ret = spi_device_polling_start(spi, &cmd_t.base, portMAX_DELAY);
    if (ret == ESP_OK) {
        spi_device_polling_end(spi, portMAX_DELAY);
    }
    assert(ret == ESP_OK);

    if (len > 0) {
        gpio_set_level(g_cfg.pin_dc, 1);  // data
        // Copy to the stack to avoid PSRAM DMA issues
        uint8_t buf[16];
        assert(len <= sizeof(buf));
        memcpy(buf, data, len);
        spi_write(buf, len);
    }

    gpio_set_level(g_cfg.pin_cs, 1);
    spi_end();
}

static void send_command(uint8_t cmd)
{
    cmd_data(cmd, NULL, 0);
}

static void send_chunk(const uint8_t *buf, size_t len)
{
    gpio_set_level(g_cfg.pin_dc, 1);  // data
    spi_begin();
    gpio_set_level(g_cfg.pin_cs, 0);
    spi_write(buf, len);
    gpio_set_level(g_cfg.pin_cs, 1);
    spi_end();
}

// Chunks are copied to the stack to avoid PSRAM DMA issues. Mirrored rows are
// sent from their far end with the pixels reversed.
static void send_buffer(const uint8_t *data, int len, bool mirror)
{
    uint8_t buf[DATA_CHUNK_SIZE];

    if (mirror) {
        const size_t row_bytes = EPD_WIDTH / 2;
        for (const uint8_t *row = data; row < data + len; row += row_bytes) {
            for (size_t off = 0; off < row_bytes; off += DATA_CHUNK_SIZE) {
                size_t chunk = row_bytes - off;
                if (chunk > DATA_CHUNK_SIZE) {
                    chunk = DATA_CHUNK_SIZE;
                }
                epaper_row_reverse_pixels(buf, row + row_bytes - off - chunk, chunk);
                send_chunk(buf, chunk);
            }
        }
    } else {
        const uint8_t *ptr = data;
        int remaining = len;
        while (remaining > 0) {
            int chunk = (remaining > DATA_CHUNK_SIZE) ? DATA_CHUNK_SIZE : remaining;
            memcpy(buf, ptr, chunk);
            send_chunk(buf, chunk);

            ptr += chunk;
            remaining -= chunk;
        }
    }
}

static bool is_busy(void)
{
    int level = gpio_get_level(g_cfg.pin_busy);
    return level == 0;
}

static bool wait_busy(const char *label)
{
    vTaskDelay(pdMS_TO_TICKS(10));
    int wait_count = 0;
    while (is_busy()) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (++wait_count > 4000) {  // 40s timeout
            ESP_LOGW(TAG, "[%s] BUSY timeout after 40s", label);
            return false;
        }
    }
    return true;
}

static void gpio_init(void)
{
    // Release pad holds latched for the last deep sleep
    gpio_hold_dis(g_cfg.pin_cs);
    gpio_hold_dis(g_cfg.pin_dc);
    gpio_hold_dis(g_cfg.pin_rst);

    // Levels before enabling outputs, to avoid glitches
    gpio_set_level(g_cfg.pin_cs, 1);
    gpio_set_level(g_cfg.pin_dc, 0);
    gpio_set_level(g_cfg.pin_rst, 1);

    gpio_config_t out_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_rst) | (1ULL << g_cfg.pin_dc) | (1ULL << g_cfg.pin_cs),
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&out_conf));

    gpio_config_t in_conf = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_busy),
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&in_conf));

    if (g_cfg.pin_enable >= 0) {
        gpio_hold_dis(g_cfg.pin_enable);
        gpio_config_t en_conf = {
            .mode = GPIO_MODE_OUTPUT,
            .pin_bit_mask = (1ULL << g_cfg.pin_enable),
        };
        ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&en_conf));
        gpio_set_level(g_cfg.pin_enable, 1);
        vTaskDelay(pdMS_TO_TICKS(100));  // allow display power to stabilize
    }
}

static void spi_add_device(void)
{
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = g_cfg.gca_spi_hz ? g_cfg.gca_spi_hz : DEFAULT_SPI_HZ,
        .mode = 0,
        .spics_io_num = -1,  // CS is manually controlled
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(g_cfg.spi_host, &devcfg, &spi));
}

static void hw_reset(void)
{
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
    gpio_set_level(g_cfg.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(50));
}

static uint8_t psr_flip(void)
{
    return s_flip_180 ? PSR_SCAN_FLIP : 0;
}

// Good Display's own register set, as GxEPD2 and the paperlesspaper firmware
// program it
static void send_init_sequence_gdep073e01(void)
{
    cmd_data(0xAA, (uint8_t[]){0x49, 0x55, 0x20, 0x08, 0x09, 0x18}, 6);  // CMDH
    cmd_data(0x01, (uint8_t[]){0x3F, 0x00, 0x32, 0x2A, 0x0E, 0x2A}, 6);  // PWRR
    cmd_data(0x00, (uint8_t[]){0x5F ^ psr_flip()}, 1);                   // PSR
    cmd_data(0x13, (uint8_t[]){0x00, 0x04}, 2);                          // IPC
    cmd_data(0x30, (uint8_t[]){0x02}, 1);                                // PLL
    cmd_data(0x41, (uint8_t[]){0x00}, 1);                                // TSE
    cmd_data(0x50, (uint8_t[]){0x3F}, 1);                                // CDI
    cmd_data(0x60, (uint8_t[]){0x02, 0x00}, 2);                          // TCON
    cmd_data(0x61, (uint8_t[]){0x03, 0x20, 0x01, 0xE0}, 4);              // TRES
    cmd_data(0x82, (uint8_t[]){0x1E}, 1);                                // VDCS
    cmd_data(0x84, (uint8_t[]){0x01}, 1);                                // T_VDCS
    cmd_data(0x86, (uint8_t[]){0x00}, 1);                                // AGID
    cmd_data(0xE3, (uint8_t[]){0x2F}, 1);                                // PWS
    cmd_data(0xE0, (uint8_t[]){0x00}, 1);                                // CCSET
    cmd_data(0xE6, (uint8_t[]){0x00}, 1);                                // TSSET
}

static void send_init_sequence(void)
{
    if (g_cfg.gca_gdep073e01_init) {
        send_init_sequence_gdep073e01();
        return;
    }

    cmd_data(0xAA, (uint8_t[]){0x49, 0x55, 0x20, 0x08, 0x09, 0x18}, 6);  // CMDH
    cmd_data(0x01, (uint8_t[]){0x3F}, 1);                                // PWRR
    cmd_data(0x00, (uint8_t[]){0x5F ^ psr_flip(), 0x69}, 2);             // PSR
    cmd_data(0x03, (uint8_t[]){0x00, 0x54, 0x00, 0x44}, 4);              // POFS
    cmd_data(0x05, (uint8_t[]){0x40, 0x1F, 0x1F, 0x2C}, 4);              // BTST1
    cmd_data(0x06, (uint8_t[]){0x6F, 0x1F, 0x16, 0x25}, 4);              // BTST2 (Seeed_GFX tuned)
    cmd_data(0x08, (uint8_t[]){0x6F, 0x1F, 0x1F, 0x22}, 4);              // BTST3
    cmd_data(0x30, (uint8_t[]){0x03}, 1);                                // PLL
    cmd_data(0x50, (uint8_t[]){0x3F}, 1);                                // CDI
    cmd_data(0x60, (uint8_t[]){0x02, 0x00}, 2);                          // TCON
    cmd_data(0x61, (uint8_t[]){0x03, 0x20, 0x01, 0xE0}, 4);              // TRES
    cmd_data(0x84, (uint8_t[]){0x01}, 1);                                // T_VDCS
    cmd_data(0xE3, (uint8_t[]){0x2F}, 1);                                // PWS
}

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

// Wake the panel and open its frame memory for a frame
static bool frame_begin(void)
{
    hw_reset();
    if (!wait_busy("reset")) {
        return false;
    }
    send_init_sequence();
    if (!wait_busy("init")) {
        return false;
    }
    send_command(0x10);  // DATA_START_TRANSMISSION
    return true;
}

// Show the loaded frame. A frame that didn't load, or an unpowered panel, is
// never refreshed; a refresh wait that times out may still have redrawn, and
// counts as failed.
static bool frame_refresh(void)
{
    if (!wait_busy("data")) {
        return false;
    }
    send_command(0x04);  // POWER_ON
    if (!wait_busy("power_on")) {
        return false;
    }
    cmd_data(0x12, (uint8_t[]){0x00}, 1);  // DISPLAY_REFRESH
    return wait_busy("refresh");
}

static void frame_end(void)
{
    cmd_data(0x02, (uint8_t[]){0x00}, 1);  // POWER_OFF
    wait_busy("power_off");
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DEEP_SLEEP
}

// False if the panel stopped answering
static bool display_update_cycle(uint8_t *image)
{
    pm_acquire();
    bool ok = frame_begin();
    if (ok) {
        ESP_LOGI(TAG, "Sending %d bytes in %d-byte chunks%s", EPD_BUF_SIZE, DATA_CHUNK_SIZE,
                 s_mirror ? ", mirrored" : "");
        send_buffer(image, EPD_BUF_SIZE, s_mirror);
        ok = frame_refresh();
    }
    frame_end();
    pm_release();
    return ok;
}

static uint16_t gca_get_width(void)
{
    return EPD_WIDTH;
}

static uint16_t gca_get_height(void)
{
    return EPD_HEIGHT;
}

static void gca_init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    g_cfg = *cfg;

    ESP_LOGI(TAG, "Initializing ED2208-GCA (Spectra 6) E-Paper Driver");

    spi_add_device();
    gpio_init();

#ifdef CONFIG_PM_ENABLE
    esp_err_t ret = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create PM lock: %s", esp_err_to_name(ret));
    }
#endif
}

static void gca_clear(uint8_t *image, uint8_t color)
{
    // The caller then displays the buffer
    uint8_t packed = (color << 4) | color;
    memset(image, packed, EPD_BUF_SIZE);
}

static void gca_set_mirror(bool mirror)
{
    s_mirror = mirror;
}

static void gca_display(uint8_t *image)
{
    ESP_LOGI(TAG, "Starting display update: %d bytes", EPD_BUF_SIZE);
    s_display_succeeded = display_update_cycle(image);
    if (s_display_succeeded) {
        ESP_LOGI(TAG, "Display update complete");
    } else {
        ESP_LOGE(TAG, "Display update failed");
    }
}

static bool gca_last_display_succeeded(void)
{
    return s_display_succeeded;
}

static bool gca_stream_begin(bool flip_180)
{
    ESP_LOGI(TAG, "Starting streamed display update%s", flip_180 ? " (rotated 180)" : "");
    pm_acquire();
    s_flip_180 = flip_180;
    s_stream_ok = frame_begin();
    return s_stream_ok;
}

static void gca_stream_write(const uint8_t *data, size_t len)
{
    if (s_stream_ok) {
        send_buffer(data, (int) len, s_mirror);
    }
}

static bool gca_stream_end(bool refresh)
{
    bool ok = s_stream_ok && (!refresh || frame_refresh());
    frame_end();
    s_flip_180 = false;
    s_stream_ok = false;
    pm_release();
    ESP_LOGI(TAG, "Streamed display update %s",
             !ok       ? "failed"
             : refresh ? "complete"
                       : "abandoned");
    return ok;
}

static void gca_enter_deepsleep(void)
{
    ESP_LOGI(TAG, "Entering deep sleep");

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif

    // Already asleep after each update; sent again to be safe
    cmd_data(0x02, (uint8_t[]){0x00}, 1);  // POWER_OFF
    wait_busy("deepsleep_power_off");
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DEEP_SLEEP

    epaper_sleep_plan_t plan = epaper_sleep_plan(&g_cfg);
    if (plan.park_lines) {
        // Ground panel lines before VDD drops so they don't back-feed through
        // its ESD diodes; MOSI/SCLK go Hi-Z in deep sleep on their own.
        gpio_set_level(g_cfg.pin_cs, 0);
        gpio_set_level(g_cfg.pin_dc, 0);
        gpio_set_level(g_cfg.pin_rst, 0);
        gpio_pullup_dis(g_cfg.pin_cs);
        gpio_pullup_dis(g_cfg.pin_dc);
        gpio_pullup_dis(g_cfg.pin_rst);
        gpio_pullup_dis(g_cfg.pin_busy);
        if (g_cfg.pin_cs1 >= 0) {
            gpio_set_level(g_cfg.pin_cs1, 0);
            gpio_pullup_dis(g_cfg.pin_cs1);
        }

        if (plan.cut_enable) {
            vTaskDelay(pdMS_TO_TICKS(100));  // let the panel enter sleep first
            gpio_set_level(g_cfg.pin_enable, 0);
            gpio_hold_en(g_cfg.pin_enable);
        }
        // Latch the pads so the rail stays cut and lines grounded through deep sleep
        gpio_hold_en(g_cfg.pin_cs);
        gpio_hold_en(g_cfg.pin_dc);
        gpio_hold_en(g_cfg.pin_rst);
        if (g_cfg.pin_cs1 >= 0) {
            gpio_hold_en(g_cfg.pin_cs1);
        }
// On chips that hold single pads through deep sleep (ESP32-C5/C6),
// gpio_hold_en() alone does it and this call does not exist
#if !SOC_GPIO_SUPPORT_HOLD_SINGLE_IO_IN_DSLP
        gpio_deep_sleep_hold_en();
#endif
    }

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
}

const epaper_driver_t epaper_driver_gca = {
    .init = gca_init,
    .display = gca_display,
    .last_display_succeeded = gca_last_display_succeeded,
    .stream_begin = gca_stream_begin,
    .stream_write = gca_stream_write,
    .stream_end = gca_stream_end,
    .clear = gca_clear,
    .enter_deepsleep = gca_enter_deepsleep,
    .set_mirror = gca_set_mirror,
    .set_temperature = NULL,
    .get_width = gca_get_width,
    .get_height = gca_get_height,
};

const epaper_panel_t epaper_panel_7in3_spectra6 = {
    .id = "7in3_spectra6",
    .label = "7.3\" Spectra 6 (800x480)",
    .display_type = "spectra6",
    .connector = "50-pin",
    .driver = &epaper_driver_gca,
};
