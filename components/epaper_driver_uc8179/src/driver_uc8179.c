// UC8179 with the 7.5" GDEY075T7 (reTerminal E1001, XIAO EE04's 24-pin panel)
// in 4-level gray or black and white.
//
// Gray follows Seeed's E1001 4-gray example and uploads its own waveform
// tables, since not every E1001 panel has them in OTP. It goes in as two 1-bit
// planes, each 4bpp pixel rounded to the nearest of the four levels.
// Black and white follows GxEPD2_750_GDEY075T7: OTP waveform, a set bit for
// white, and an all-white "old" plane, as GxEPD2 sends on its first write
// after reset (every write here is).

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

static const char *TAG = "epaper_uc8179";

static epaper_config_t g_cfg;
static spi_device_handle_t spi;
// epaper_panel_t.mirror
static bool s_mirror = false;
// "bw" rather than 4-level gray
static bool s_bw = false;
static bool s_display_succeeded;

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t pm_lock = NULL;
#endif

#define EPD_WIDTH 800
#define EPD_HEIGHT 480
// 2 pixels per byte
#define EPD_BUF_SIZE (EPD_WIDTH / 2 * EPD_HEIGHT)
// One row of one 1-bit plane
#define PLANE_ROW_BYTES (EPD_WIDTH / 8)

// 4-gray waveform tables (7 phases x 6 bytes) from Seeed's E1001 example, the
// same as Seeed_GFX's UC8179_Defines.h
static const uint8_t LUT_VCOM[42] = {
    0x00, 0x00, 0x06, 0x08, 0x07, 0x01, 0x00, 0x06, 0x0A, 0x0B, 0x0A, 0x01, 0x00, 0x03,
    0x03, 0x00, 0x00, 0x03, 0x00, 0x05, 0x09, 0x06, 0x06, 0x01, 0x00, 0x02, 0x02, 0x0A,
    0x0A, 0x01, 0x00, 0x0A, 0x11, 0x06, 0x07, 0x01, 0x00, 0x02, 0x01, 0x02, 0x01, 0x01,
};
static const uint8_t LUT_WW[42] = {
    0x15, 0x00, 0x06, 0x08, 0x07, 0x01, 0x54, 0x06, 0x0A, 0x0B, 0x0A, 0x01, 0x90, 0x03,
    0x03, 0x00, 0x00, 0x03, 0x2A, 0x05, 0x09, 0x06, 0x06, 0x01, 0xAA, 0x02, 0x02, 0x0A,
    0x0A, 0x01, 0x00, 0x0A, 0x11, 0x06, 0x07, 0x01, 0x28, 0x02, 0x01, 0x02, 0x01, 0x01,
};
static const uint8_t LUT_KW[42] = {
    0x2A, 0x00, 0x06, 0x08, 0x07, 0x01, 0x59, 0x06, 0x0A, 0x0B, 0x0A, 0x01, 0x90, 0x03,
    0x03, 0x00, 0x00, 0x03, 0x5A, 0x05, 0x09, 0x06, 0x06, 0x01, 0xA8, 0x02, 0x02, 0x0A,
    0x0A, 0x01, 0x45, 0x0A, 0x11, 0x06, 0x07, 0x01, 0xA8, 0x02, 0x01, 0x02, 0x01, 0x01,
};
static const uint8_t LUT_WK[42] = {
    0x16, 0x00, 0x06, 0x08, 0x07, 0x01, 0xA0, 0x06, 0x0A, 0x0B, 0x0A, 0x01, 0x90, 0x03,
    0x03, 0x00, 0x00, 0x03, 0x99, 0x05, 0x09, 0x06, 0x06, 0x01, 0xA0, 0x02, 0x02, 0x0A,
    0x0A, 0x01, 0x40, 0x0A, 0x11, 0x06, 0x07, 0x01, 0x20, 0x02, 0x01, 0x02, 0x01, 0x01,
};
static const uint8_t LUT_KK[42] = {
    0x26, 0x00, 0x06, 0x08, 0x07, 0x01, 0x6A, 0x06, 0x0A, 0x0B, 0x0A, 0x01, 0x90, 0x03,
    0x03, 0x00, 0x00, 0x03, 0x65, 0x05, 0x09, 0x06, 0x06, 0x01, 0x50, 0x02, 0x02, 0x0A,
    0x0A, 0x01, 0x10, 0x0A, 0x11, 0x06, 0x07, 0x01, 0x10, 0x02, 0x01, 0x02, 0x01, 0x01,
};

#define SPI_MAX_CHUNK 4092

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

// Waveform tables are too long for cmd_data's 16-byte buffer
static void send_chunk(const uint8_t *buf, size_t len);
static void send_lut(uint8_t cmd, const uint8_t *lut)
{
    uint8_t buf[42];
    memcpy(buf, lut, sizeof(buf));
    send_command(cmd);
    send_chunk(buf, sizeof(buf));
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

static void send_plane(const uint8_t *image, bool high_plane, bool mirror)
{
    uint8_t old_row[PLANE_ROW_BYTES];
    uint8_t new_row[PLANE_ROW_BYTES];
    const size_t src_row_bytes = EPD_WIDTH / 2;

    for (int y = 0; y < EPD_HEIGHT; y++) {
        epaper_row_gray4_planes(old_row, new_row, image + y * src_row_bytes, EPD_WIDTH, mirror);
        send_chunk(high_plane ? new_row : old_row, PLANE_ROW_BYTES);
    }
}

static void send_bw_plane(const uint8_t *image, bool mirror)
{
    uint8_t row[PLANE_ROW_BYTES];
    const size_t src_row_bytes = EPD_WIDTH / 2;

    for (int y = 0; y < EPD_HEIGHT; y++) {
        epaper_row_bw_plane(row, image + y * src_row_bytes, EPD_WIDTH, mirror);
        send_chunk(row, PLANE_ROW_BYTES);
    }
}

// The "old" image of a black and white refresh
static void send_white_plane(void)
{
    uint8_t row[PLANE_ROW_BYTES];
    memset(row, 0xFF, sizeof(row));
    for (int y = 0; y < EPD_HEIGHT; y++) {
        send_chunk(row, PLANE_ROW_BYTES);
    }
}

static bool is_busy(void)
{
    return gpio_get_level(g_cfg.pin_busy) == 0;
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
    // The UC8179's write cycle is 100 ns at the fastest
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 10 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = -1,  // CS is manually controlled
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX | SPI_DEVICE_NO_DUMMY,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(g_cfg.spi_host, &devcfg, &spi));
}

static void hw_reset(void)
{
    gpio_set_level(g_cfg.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
}

// Seeed's E1001 4-gray example's initGrayMode(); false if the panel stopped
// answering
static bool send_gray_init(void)
{
    cmd_data(0x01, (uint8_t[]){0x07, 0x17, 0x3F, 0x3F, 0x07}, 5);  // PWR
    cmd_data(0x30, (uint8_t[]){0x06}, 1);                          // PLL
    cmd_data(0x82, (uint8_t[]){0x12}, 1);                          // VDCS: VCOM DC
    cmd_data(0x06, (uint8_t[]){0x27, 0x27, 0x28, 0x17}, 4);        // BTST
    send_command(0x04);                                            // PON
    vTaskDelay(pdMS_TO_TICKS(100));
    if (!wait_busy("power_on")) {
        return false;
    }
    cmd_data(0x00, (uint8_t[]){0x3F}, 1);                    // PSR: KW mode, LUT from registers
    cmd_data(0xE3, (uint8_t[]){0x88}, 1);                    // PWS
    cmd_data(0x50, (uint8_t[]){0x10, 0x07}, 2);              // CDI
    cmd_data(0x52, (uint8_t[]){0x00}, 1);                    // LUTOPT
    cmd_data(0x61, (uint8_t[]){0x03, 0x20, 0x01, 0xE0}, 4);  // TRES: 800x480

    // The tables, VCOM first
    send_lut(0x20, LUT_VCOM);
    if (!wait_busy("lut_vcom")) {
        return false;
    }
    send_lut(0x21, LUT_WW);
    if (!wait_busy("lut_ww")) {
        return false;
    }
    send_lut(0x22, LUT_KW);
    if (!wait_busy("lut_kw")) {
        return false;
    }
    send_lut(0x23, LUT_WK);
    send_lut(0x24, LUT_KK);
    return true;
}

// GxEPD2_750_GDEY075T7's _InitDisplay() and _PowerOn(); false if the panel
// didn't power on
static bool send_bw_init(void)
{
    cmd_data(0x01, (uint8_t[]){0x07, 0x07, 0x3F, 0x3F}, 4);  // PWR
    cmd_data(0x00, (uint8_t[]){0x1F}, 1);                    // PSR: KW mode, LUT from OTP
    cmd_data(0x61, (uint8_t[]){0x03, 0x20, 0x01, 0xE0}, 4);  // TRES: 800x480
    cmd_data(0x15, (uint8_t[]){0x00}, 1);                    // DUSPI: single SPI
    cmd_data(0x50, (uint8_t[]){0x29, 0x07}, 2);              // CDI
    cmd_data(0x60, (uint8_t[]){0x22}, 1);                    // TCON
    send_command(0x04);                                      // PON
    vTaskDelay(pdMS_TO_TICKS(100));
    return wait_busy("power_on");
}

// False if the panel stopped answering: a frame that didn't load, or an
// unpowered panel, is never refreshed
static bool display_update_cycle(uint8_t *image)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    bool mirror = s_mirror;

    hw_reset();
    bool ok = wait_busy("reset");
    if (ok && s_bw) {
        ok = send_bw_init();
        if (ok) {
            send_command(0x10);  // DTM1: old data
            send_white_plane();
            send_command(0x13);  // DTM2: new data
            send_bw_plane(image, mirror);
        }
    } else if (ok) {
        ok = send_gray_init();
        if (ok) {
            send_command(0x10);  // DTM1: old data plane
            send_plane(image, false, mirror);
            send_command(0x13);  // DTM2: new data plane
            send_plane(image, true, mirror);
        }
    }

    // A refresh wait that times out may still have redrawn; it counts as failed
    if (ok) {
        send_command(0x12);  // DRF
        vTaskDelay(pdMS_TO_TICKS(100));
        ok = wait_busy("refresh");
    }

    cmd_data(0x50, (uint8_t[]){0xF7}, 1);  // CDI: float the border before power off
    send_command(0x02);                    // POF
    wait_busy("power_off");
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DSLP

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
    return ok;
}

static uint16_t uc8179_get_width(void)
{
    return EPD_WIDTH;
}

static uint16_t uc8179_get_height(void)
{
    return EPD_HEIGHT;
}

static void uc8179_init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    g_cfg = *cfg;
    s_bw = strcmp(panel->display_type, "bw") == 0;

    ESP_LOGI(TAG, "Initializing UC8179 (7.5\" %s) E-Paper Driver",
             s_bw ? "black and white" : "4-gray");

    spi_add_device();
    gpio_init();

#ifdef CONFIG_PM_ENABLE
    esp_err_t ret = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create PM lock: %s", esp_err_to_name(ret));
    }
#endif
}

static void uc8179_clear(uint8_t *image, uint8_t color)
{
    // White regardless of color: the caller passes the Spectra white index (1),
    // which as a gray is black. The caller then displays the buffer.
    (void) color;
    if (image) {
        memset(image, 0xFF, EPD_BUF_SIZE);
    }
}

static void uc8179_set_mirror(bool mirror)
{
    s_mirror = mirror;
}

static void uc8179_display(uint8_t *image)
{
    ESP_LOGI(TAG, "Starting display update");
    s_display_succeeded = display_update_cycle(image);
    if (s_display_succeeded) {
        ESP_LOGI(TAG, "Display update complete");
    } else {
        ESP_LOGE(TAG, "Display update failed");
    }
}

static bool uc8179_last_display_succeeded(void)
{
    return s_display_succeeded;
}

static void uc8179_enter_deepsleep(void)
{
    ESP_LOGI(TAG, "Entering deep sleep");

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif

    // Already asleep after each update; sent again to be safe
    send_command(0x02);  // POF
    wait_busy("deepsleep_power_off");
    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DSLP

    epaper_sleep_plan_t plan = epaper_sleep_plan(&g_cfg);
    if (plan.park_lines) {
        // Ground the panel-facing pins before cutting its rail so they don't
        // back-feed it, then latch everything through deep sleep
        gpio_set_level(g_cfg.pin_cs, 0);
        gpio_set_level(g_cfg.pin_dc, 0);
        gpio_set_level(g_cfg.pin_rst, 0);
        gpio_pullup_dis(g_cfg.pin_cs);
        gpio_pullup_dis(g_cfg.pin_dc);
        gpio_pullup_dis(g_cfg.pin_rst);
        gpio_pullup_dis(g_cfg.pin_busy);
        if (plan.cut_enable) {
            vTaskDelay(pdMS_TO_TICKS(100));
            gpio_set_level(g_cfg.pin_enable, 0);
            gpio_hold_en(g_cfg.pin_enable);
        }
        gpio_hold_en(g_cfg.pin_cs);
        gpio_hold_en(g_cfg.pin_dc);
        gpio_hold_en(g_cfg.pin_rst);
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

const epaper_driver_t epaper_driver_uc8179 = {
    .init = uc8179_init,
    .display = uc8179_display,
    .last_display_succeeded = uc8179_last_display_succeeded,
    .clear = uc8179_clear,
    .enter_deepsleep = uc8179_enter_deepsleep,
    .set_mirror = uc8179_set_mirror,
    .set_temperature = NULL,
    .get_width = uc8179_get_width,
    .get_height = uc8179_get_height,
};

const epaper_panel_t epaper_panel_7in5_gray4 = {
    .id = "7in5_gray4",
    .label = "7.5\" 4-level gray (800x480)",
    .display_type = "gc4",
    .connector = "24-pin",
    .driver = &epaper_driver_uc8179,
};

const epaper_panel_t epaper_panel_7in5_bw = {
    .id = "7in5_bw",
    .label = "7.5\" black and white (800x480)",
    .display_type = "bw",
    .connector = "24-pin",
    .driver = &epaper_driver_uc8179,
};
