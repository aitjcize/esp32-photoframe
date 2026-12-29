#include <assert.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "epaper_row.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

static const char *TAG = "epaper_ed2208_nca";

static epaper_config_t g_cfg;
static spi_device_handle_t spi;
static bool is_709;
static bool s_mirror = false;
static bool s_display_succeeded;

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t pm_lock = NULL;
#endif

#define EPD_WIDTH 1200
#define EPD_HEIGHT 1600
// 4 bits per pixel
#define EPD_BUF_SIZE (EPD_WIDTH / 2 * EPD_HEIGHT)

// Init data from T133A01_Defines.h
static const uint8_t PSR_V[] = {0xDF, 0x69};
static const uint8_t PWR_V[] = {0x0F, 0x00, 0x28, 0x2C, 0x28, 0x38};
static const uint8_t POF_V[] = {0x00};
static const uint8_t TRES_V[] = {0x04, 0xB0, 0x03, 0x20};
static const uint8_t CCSET_V_CUR[] = {0x01};
static const uint8_t PWS_V[] = {0x22};
static const uint8_t BTST_V[] = {0xD8, 0x18};  // both boosters

static const uint8_t r74DataBuf[] = {0xC0, 0x1C, 0x1C, 0xCC, 0xCC, 0xCC, 0x15, 0x15, 0x55};
static const uint8_t rf0DataBuf[] = {0x49, 0x55, 0x13, 0x5D, 0x05, 0x10};
static const uint8_t r60DataBuf[] = {0x03, 0x03};
static const uint8_t r86DataBuf[] = {0x10};
static const uint8_t rb6DataBuf[] = {0x07};
static const uint8_t rb7DataBuf[] = {0x01};
static const uint8_t rb0DataBuf[] = {0x01};
static const uint8_t rb1DataBuf[] = {0x02};

static bool is_canvas(void)
{
    return g_cfg.nca_bloomin8 || g_cfg.nca_bloomin8_gen2;
}

// Whether CCSET goes out among the init commands or, as Seeed does it, after them
static bool ccset_in_init(void)
{
    return is_canvas() || g_cfg.nca_waveshare;
}

static void set_dc(int level)
{
    if (g_cfg.pin_dc >= 0) {
        gpio_set_level(g_cfg.pin_dc, level);
    }
}

// The Canvas frames each write with CS. Only its first byte is a command.
static void select_data(void)
{
    if (!is_canvas()) {
        set_dc(1);
    }
}

static bool wait_busy(const char *label);

// Hold the bus for the whole CS window. An SD transaction slipping in between
// command and data would be clocked into the panel and desync one controller.
// With wait_label, the window lasts until the panel is idle again.
static bool send_command_window(uint8_t cmd, const uint8_t *data, size_t len, bool both,
                                const char *wait_label)
{
    if (spi_device_acquire_bus(spi, portMAX_DELAY) != ESP_OK) {
        return false;
    }
    if (both) {
        gpio_set_level(g_cfg.pin_cs1, 0);
    }
    gpio_set_level(g_cfg.pin_cs, 0);
    set_dc(0);  // command
    spi_transaction_t t_cmd = {.length = 8, .tx_buffer = &cmd};
    esp_err_t ret = spi_device_transmit(spi, &t_cmd);

    if (ret == ESP_OK && len > 0) {
        select_data();
        spi_transaction_t t_data = {.length = len * 8, .tx_buffer = data};
        ret = spi_device_transmit(spi, &t_data);
    }

    bool ok = ret == ESP_OK;
    if (ok && wait_label) {
        ok = wait_busy(wait_label);
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    gpio_set_level(g_cfg.pin_cs, 1);
    if (both) {
        gpio_set_level(g_cfg.pin_cs1, 1);
    }
    spi_device_release_bus(spi);
    return ok;
}

static bool send_command(uint8_t cmd, const uint8_t *data, size_t len, bool both)
{
    return send_command_window(cmd, data, len, both, NULL);
}

static bool cmd_data_both(uint8_t cmd, const uint8_t *data, size_t len)
{
    bool ok = send_command(cmd, data, len, true);
    vTaskDelay(pdMS_TO_TICKS(10));
    return ok;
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
        if (++wait_count > (is_709 ? 6000 : 4000)) {
            ESP_LOGW(TAG, "[%s] BUSY timeout", label);
            return false;
        }
    }
    return true;
}

// Gen 2 sends 0xA5 to the left controller only
static bool send_a5(void)
{
    const uint8_t data = 0x44;
    return g_cfg.nca_bloomin8_gen2 ? send_command(0xA5, &data, 1, false)
                                   : cmd_data_both(0xA5, &data, 1);
}

static bool cmd_both_and_wait(uint8_t cmd, const uint8_t *data, size_t len, const char *label)
{
    if (g_cfg.nca_bloomin8_gen2) {
        return send_command_window(cmd, data, len, true, label);
    }
    bool done = cmd_data_both(cmd, data, len) && wait_busy(label);
    if (is_709) {
        vTaskDelay(pdMS_TO_TICKS(30));
    }
    return done;
}

static void gpio_init(void)
{
    // Release pad holds latched by epaper_enter_deepsleep
    gpio_hold_dis(g_cfg.pin_cs);
    gpio_hold_dis(g_cfg.pin_cs1);
    if (g_cfg.pin_dc >= 0) {
        gpio_hold_dis(g_cfg.pin_dc);
    }
    gpio_hold_dis(g_cfg.pin_rst);

    // Set levels before enabling the output drivers to avoid glitches. Gen 2
    // keeps the lines low until its rail is up.
    const int idle = g_cfg.nca_bloomin8_gen2 ? 0 : 1;
    gpio_set_level(g_cfg.pin_cs, idle);
    gpio_set_level(g_cfg.pin_cs1, idle);
    set_dc(0);
    gpio_set_level(g_cfg.pin_rst, idle);

    gpio_config_t out_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_rst) | (1ULL << g_cfg.pin_cs) | (1ULL << g_cfg.pin_cs1) |
                        (g_cfg.pin_dc >= 0 ? 1ULL << g_cfg.pin_dc : 0),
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
        if (g_cfg.nca_bloomin8_gen2) {
            gpio_set_level(g_cfg.pin_enable, 0);
        }
        ESP_ERROR_CHECK_WITHOUT_ABORT(gpio_config(&en_conf));
        if (g_cfg.nca_bloomin8_gen2) {
            vTaskDelay(pdMS_TO_TICKS(500));  // discharge the rail after a restart
        }
        gpio_set_level(g_cfg.pin_enable, 1);
        vTaskDelay(pdMS_TO_TICKS(100));  // let display power stabilize
    }

    if (g_cfg.nca_bloomin8_gen2) {
        gpio_set_level(g_cfg.pin_rst, 1);
        gpio_set_level(g_cfg.pin_cs, 1);
        gpio_set_level(g_cfg.pin_cs1, 1);
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

static void spi_add_device(void)
{
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = (is_canvas() ? 20 : 10) * 1000 * 1000,
        .mode = 0,
        .spics_io_num = -1,  // CS is manually controlled
        .queue_size = 7,
        .flags = SPI_DEVICE_HALFDUPLEX,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(g_cfg.spi_host, &devcfg, &spi));
}

static void hw_reset(void)
{
    const bool twice = g_cfg.nca_bloomin8 || g_cfg.nca_waveshare;
    const int ms = twice ? 30 : 20;
    const int pulses = twice ? 2 : 1;
    if (twice) {
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
    for (int i = 0; i < pulses; i++) {
        gpio_set_level(g_cfg.pin_rst, 0);
        vTaskDelay(pdMS_TO_TICKS(ms));
        gpio_set_level(g_cfg.pin_rst, 1);
        vTaskDelay(pdMS_TO_TICKS(ms));
    }
}

// Two driver ICs: CS selects the left half, CS1 the right (active low)
static bool send_init_sequence(void)
{
    // Seeed's GDEB0709E01 profile uses different analog timing and booster settings.
    static const uint8_t timing_709[] = {0x00, 0x0c, 0x0c, 0xd9, 0xdd, 0xdd, 0x15, 0x15, 0x55};
    static const uint8_t booster_709[] = {0xe0, 0x20};
    static const uint8_t booster_waveshare[] = {0xE8, 0x28};
    const uint8_t *booster = is_709                ? booster_709
                             : g_cfg.nca_waveshare ? booster_waveshare
                                                   : BTST_V;
    // 0x74 goes to the left controller, with no delay before the next command
    if (!wait_busy("init") ||
        !send_command(0x74, is_709 ? timing_709 : r74DataBuf, sizeof(r74DataBuf), false)) {
        return false;
    }

    // Bloomin8 133 v1.8.46 b1227 and 133C5 v1.1.13 use a different PSR, border
    // and CCSET order.
    if (!cmd_data_both(0xF0, rf0DataBuf, sizeof(rf0DataBuf))) {
        return false;
    }
    if (is_canvas()) {
        if (!cmd_data_both(0x00, (uint8_t[]){0xDF, 0x6B}, 2) || !send_a5() ||
            !cmd_data_both(0x30, (uint8_t[]){0x08}, 1) ||
            !cmd_data_both(0x50, (uint8_t[]){0xF7}, 1)) {
            return false;
        }
    } else {
        if (!cmd_data_both(0x00, PSR_V, sizeof(PSR_V)))
            return false;
        if (is_709) {
            if (!send_command(0xA5, (uint8_t[]){0x44, 0x54, 0x00}, 3, false))
                return false;
            vTaskDelay(pdMS_TO_TICKS(10));
        }
        const uint8_t cdi = g_cfg.nca_waveshare ? 0xF7 : 0x37;
        if (!cmd_data_both(0x50, &cdi, 1))
            return false;
    }

    const struct {
        uint8_t cmd;
        const uint8_t *data;
        size_t len;
        bool both;
    } init[] = {
        {0x60, r60DataBuf, sizeof(r60DataBuf), true},
        {0x86, r86DataBuf, sizeof(r86DataBuf), true},
        {0xE3, PWS_V, sizeof(PWS_V), true},
        {0x61, TRES_V, sizeof(TRES_V), true},
        // PWR through 0xB1 go to the left controller only
        {0x01, PWR_V, sizeof(PWR_V), false},
        {0xB6, rb6DataBuf, sizeof(rb6DataBuf), false},
        {0x06, booster, sizeof(BTST_V), false},
        {0xB7, rb7DataBuf, sizeof(rb7DataBuf), false},
        {0x05, booster, sizeof(BTST_V), false},
        {0xB0, rb0DataBuf, sizeof(rb0DataBuf), false},
        {0xB1, rb1DataBuf, sizeof(rb1DataBuf), false},
    };
    for (size_t i = 0; i < sizeof(init) / sizeof(init[0]); i++) {
        if (ccset_in_init() && init[i].cmd == 0x61 &&
            !cmd_data_both(0xE0, CCSET_V_CUR, sizeof(CCSET_V_CUR))) {
            return false;
        }
        if (!send_command(init[i].cmd, init[i].data, init[i].len, init[i].both)) {
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    return true;
}

static uint8_t color_get(uint8_t c)
{
    switch (c) {
    case 0:
        return 0x00;  // Black
    case 1:
        return 0x01;  // White
    case 2:
        return 0x02;  // Yellow
    case 3:
        return 0x03;  // Red
    case 5:
        return 0x05;  // Blue
    case 6:
        return 0x06;  // Green
    default:
        return 0x01;  // White
    }
}

// Bytes [off, off + n) of a row as the panel gets them. Mirrored, they come
// reversed from the far end, so each controller gets the opposite half.
static void fill_line(uint8_t *line_buf, const uint8_t *row, size_t row_bytes, size_t off, size_t n,
                      bool mirror)
{
    if (mirror) {
        epaper_row_reverse_pixels(line_buf, row + row_bytes - off - n, n);
    } else {
        memcpy(line_buf, row + off, n);
    }
    for (size_t i = 0; i < n; i++) {
        uint8_t b = line_buf[i];
        line_buf[i] = (color_get((b >> 4) & 0x0F) << 4) | color_get(b & 0x0F);
    }
}

static uint16_t nca_get_width(void)
{
    return EPD_WIDTH;
}

static uint16_t nca_get_height(void)
{
    return EPD_HEIGHT;
}

static void nca_init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    g_cfg = *cfg;
    is_709 = panel == &epaper_panel_7in09_spectra6;

    ESP_LOGI(TAG, "Initializing %s", panel->label);

    spi_add_device();
    gpio_init();

#ifdef CONFIG_PM_ENABLE
    esp_err_t ret = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create PM lock: %s", esp_err_to_name(ret));
    }
#endif
    // No reset or init here: nca_display() runs them before every refresh.
}

static bool nca_last_display_succeeded(void)
{
    return s_display_succeeded;
}

static void nca_clear(uint8_t *image, uint8_t color)
{
    uint8_t c = color_get(color);
    uint8_t packed = (c << 4) | c;
    // The caller then displays the buffer
    memset(image, packed, EPD_BUF_SIZE);
}

static void nca_set_mirror(bool mirror)
{
    s_mirror = mirror;
}

static void nca_display(uint8_t *image)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif

    s_display_succeeded = false;
    ESP_LOGI(TAG, "Starting display update: %d bytes", EPD_BUF_SIZE);

    // Re-init before every refresh: the analog side isn't re-armed after POF,
    // so later refreshes leave the picture unchanged (ha-esp32-photoframe #9).
    // Deep-sleeping frames never hit it, as every wake is a boot.
    hw_reset();
    if (!send_init_sequence() ||
        (!ccset_in_init() && !cmd_data_both(0xE0, CCSET_V_CUR, sizeof(CCSET_V_CUR))) ||
        !wait_busy("ccset")) {
        goto out;
    }
    if (g_cfg.nca_bloomin8_gen2) {
        if (!send_command(0x40, NULL, 0, false) || !wait_busy("0x40")) {
            goto out;
        }
        vTaskDelay(pdMS_TO_TICKS(30));
    }

    const bool mirror = s_mirror;
    uint16_t block_w_bytes = EPD_WIDTH / 2 / 2;  // 300 bytes (packed)
    uint16_t row_stride_bytes = EPD_WIDTH / 2;   // 600 bytes

    uint8_t *line_buf = heap_caps_malloc(block_w_bytes, MALLOC_CAP_DMA);
    if (!line_buf) {
        ESP_LOGE(TAG, "Malloc failed");
        goto out;
    }

    // Hold the shared bus for the whole pixel transfer, or SD traffic gets
    // clocked into the panel and shifts every later row; released before the
    // slow refresh wait.
    if (spi_device_acquire_bus(spi, portMAX_DELAY) != ESP_OK) {
        free(line_buf);
        goto out;
    }

    esp_err_t ret = ESP_OK;
    const int cs[] = {g_cfg.pin_cs, g_cfg.pin_cs1};
    for (int half = 0; half < 2 && ret == ESP_OK; half++) {
        gpio_set_level(cs[half], 0);
        set_dc(0);
        uint8_t dtm_cmd = 0x10;
        spi_transaction_t t_dtm = {.length = 8, .tx_buffer = &dtm_cmd};
        ret = spi_device_transmit(spi, &t_dtm);
        select_data();
        for (uint16_t row = 0; row < EPD_HEIGHT && ret == ESP_OK; row++) {
            fill_line(line_buf, image + (size_t) row * row_stride_bytes, row_stride_bytes,
                      half * block_w_bytes, block_w_bytes, mirror);
            spi_transaction_t t_line = {.length = block_w_bytes * 8, .tx_buffer = line_buf};
            ret = spi_device_transmit(spi, &t_line);
        }
        gpio_set_level(cs[half], 1);
        if (g_cfg.nca_bloomin8) {
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
    spi_device_release_bus(spi);
    free(line_buf);
    if (ret != ESP_OK) {
        goto out;
    }

    // A refresh wait that times out may still have redrawn; it counts as failed
    if (cmd_both_and_wait(0x04, NULL, 0, "power_on")) {
        if (g_cfg.nca_bloomin8) {
            vTaskDelay(pdMS_TO_TICKS(100));
        } else if (g_cfg.nca_waveshare) {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        const uint8_t drf = is_canvas() || g_cfg.nca_waveshare ? 0x00 : 0x01;
        s_display_succeeded = cmd_both_and_wait(0x12, &drf, 1, "refresh");
    }

    // Power off even after a failed PON or refresh; a POF failure doesn't undo
    // a refresh that completed
    if (g_cfg.nca_bloomin8_gen2 || is_709) {
        if (!cmd_both_and_wait(0x02, POF_V, sizeof(POF_V), "power_off")) {
            ESP_LOGW(TAG, "Power-off failed");
        }
        goto out;
    }
    if (!cmd_data_both(0x02, POF_V, sizeof(POF_V))) {
        ESP_LOGW(TAG, "Power-off command failed");
    }
    wait_busy("power_off");

out:
    if (!s_display_succeeded) {
        ESP_LOGE(TAG, "Display update failed");
    }
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
    return;
}

static void nca_enter_deepsleep(void)
{
    ESP_LOGI(TAG, "Entering deep sleep");

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif

    // The Canvas powers down the panel rail after POF.
    if (!is_canvas()) {
        send_command(0x07, (uint8_t[]){0xA5}, 1, g_cfg.nca_waveshare);  // DEEP_SLEEP
        vTaskDelay(pdMS_TO_TICKS(1));
        wait_busy("deepsleep");
    }

    if (g_cfg.pin_enable >= 0) {
        // Drive panel-facing GPIOs low before cutting VDD so they don't
        // back-feed through the panel's ESD diodes; MOSI/SCLK go Hi-Z on their own
        gpio_set_level(g_cfg.pin_cs, 0);
        set_dc(0);
        gpio_set_level(g_cfg.pin_rst, 0);
        if (g_cfg.pin_cs1 >= 0) {
            gpio_set_level(g_cfg.pin_cs1, 0);
        }

        vTaskDelay(pdMS_TO_TICKS(100));  // let the panel enter sleep first
        gpio_set_level(g_cfg.pin_enable, 0);
        // Latch the pads low so they stay that way through deep sleep
        gpio_hold_en(g_cfg.pin_enable);
        gpio_hold_en(g_cfg.pin_cs);
        if (g_cfg.pin_dc >= 0) {
            gpio_hold_en(g_cfg.pin_dc);
        }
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

const epaper_driver_t epaper_driver_nca = {
    .init = nca_init,
    .display = nca_display,
    .last_display_succeeded = nca_last_display_succeeded,
    .clear = nca_clear,
    .enter_deepsleep = nca_enter_deepsleep,
    .set_mirror = nca_set_mirror,
    .set_temperature = NULL,
    .get_width = nca_get_width,
    .get_height = nca_get_height,
};

const epaper_panel_t epaper_panel_13in3_spectra6 = {
    .id = "13in3_spectra6",
    .label = "13.3\" Spectra 6 (1200x1600)",
    .display_type = "spectra6",
    .driver = &epaper_driver_nca,
};

const epaper_panel_t epaper_panel_7in09_spectra6 = {
    .id = "7in09_spectra6",
    .label = "7.09\" Spectra 6 (GDEB0709E01, 1200x1600)",
    .display_type = "spectra6",
    .driver = &epaper_driver_nca,
};
