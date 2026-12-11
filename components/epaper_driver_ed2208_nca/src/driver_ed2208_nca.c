#include <assert.h>
#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "epaper_row.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"

#ifdef CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

static const char *TAG = "epaper_ed2208_nca";

static epaper_config_t g_cfg;
static spi_device_handle_t spi;
static bool s_mirror = false;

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
static const uint8_t DRF_V[] = {0x01};
static const uint8_t CDI_V[] = {0x37};
static const uint8_t TRES_V[] = {0x04, 0xB0, 0x03, 0x20};
static const uint8_t CCSET_V_CUR[] = {0x01};
static const uint8_t PWS_V[] = {0x22};
static const uint8_t BTST_P_V[] = {0xD8, 0x18};
static const uint8_t BTST_N_V[] = {0xD8, 0x18};

static const uint8_t r74DataBuf[] = {0xC0, 0x1C, 0x1C, 0xCC, 0xCC, 0xCC, 0x15, 0x15, 0x55};
static const uint8_t rf0DataBuf[] = {0x49, 0x55, 0x13, 0x5D, 0x05, 0x10};
static const uint8_t r60DataBuf[] = {0x03, 0x03};
static const uint8_t r86DataBuf[] = {0x10};
static const uint8_t rb6DataBuf[] = {0x07};
static const uint8_t rb7DataBuf[] = {0x01};
static const uint8_t rb0DataBuf[] = {0x01};
static const uint8_t rb1DataBuf[] = {0x02};

// Caller owns the bus lock and the CS lines
static void cmd_data_internal(uint8_t cmd, const uint8_t *data, size_t len)
{
    gpio_set_level(g_cfg.pin_dc, 0);  // command
    spi_transaction_t t_cmd = {.length = 8, .tx_buffer = &cmd};
    spi_device_transmit(spi, &t_cmd);

    if (len > 0) {
        gpio_set_level(g_cfg.pin_dc, 1);  // data
        spi_transaction_t t_data = {.length = len * 8, .tx_buffer = data};
        spi_device_transmit(spi, &t_data);
    }
}

// Holds the bus for the whole CS window: an SD transaction slipping in between
// command and data would be clocked into the panel and desync one controller.
static void cmd_data(uint8_t cmd, const uint8_t *data, size_t len)
{
    spi_device_acquire_bus(spi, portMAX_DELAY);
    gpio_set_level(g_cfg.pin_cs, 0);
    cmd_data_internal(cmd, data, len);
    gpio_set_level(g_cfg.pin_cs, 1);
    spi_device_release_bus(spi);
}

// Sends to both controllers. Doesn't call cmd_data: spi_device_acquire_bus is
// not recursive, so nesting would deadlock.
static void cmd_data_both(uint8_t cmd, const uint8_t *data, size_t len)
{
    spi_device_acquire_bus(spi, portMAX_DELAY);
    gpio_set_level(g_cfg.pin_cs1, 0);
    gpio_set_level(g_cfg.pin_cs, 0);
    cmd_data_internal(cmd, data, len);
    gpio_set_level(g_cfg.pin_cs, 1);
    gpio_set_level(g_cfg.pin_cs1, 1);
    spi_device_release_bus(spi);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static bool is_busy(void)
{
    return gpio_get_level(g_cfg.pin_busy) == 0;
}

static void wait_busy(const char *label)
{
    vTaskDelay(pdMS_TO_TICKS(10));
    int wait_count = 0;
    while (is_busy()) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (++wait_count > 4000) {  // 40s timeout
            ESP_LOGW(TAG, "[%s] BUSY timeout after 40s", label);
            return;
        }
    }
}

static void gpio_init(void)
{
    // Release pad holds latched by epaper_enter_deepsleep
    gpio_hold_dis(g_cfg.pin_cs);
    gpio_hold_dis(g_cfg.pin_cs1);
    gpio_hold_dis(g_cfg.pin_dc);
    gpio_hold_dis(g_cfg.pin_rst);

    // Set levels before enabling the output drivers to avoid glitches
    gpio_set_level(g_cfg.pin_cs, 1);
    gpio_set_level(g_cfg.pin_cs1, 1);
    gpio_set_level(g_cfg.pin_dc, 0);
    gpio_set_level(g_cfg.pin_rst, 1);

    gpio_config_t out_conf = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << g_cfg.pin_rst) | (1ULL << g_cfg.pin_dc) | (1ULL << g_cfg.pin_cs) |
                        (1ULL << g_cfg.pin_cs1),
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
        vTaskDelay(pdMS_TO_TICKS(100));  // let display power stabilize
    }
}

static void spi_add_device(void)
{
    spi_device_interface_config_t devcfg = {
        .clock_speed_hz = 10 * 1000 * 1000,
        .mode = 0,
        .spics_io_num = -1,  // CS is manually controlled
        .queue_size = 7,
        .flags = SPI_DEVICE_HALFDUPLEX,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(g_cfg.spi_host, &devcfg, &spi));
}

static void hw_reset(void)
{
    gpio_set_level(g_cfg.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(20));
    gpio_set_level(g_cfg.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(20));
}

// Two driver ICs: CS selects the left half, CS1 the right (active low)
static void send_init_sequence(void)
{
    wait_busy("init");

    // 0x74, and PWR through 0xB1 below, go to the left controller only
    cmd_data(0x74, r74DataBuf, sizeof(r74DataBuf));

    cmd_data_both(0xF0, rf0DataBuf, sizeof(rf0DataBuf));
    cmd_data_both(0x00, PSR_V, sizeof(PSR_V));
    cmd_data_both(0x50, CDI_V, sizeof(CDI_V));
    cmd_data_both(0x60, r60DataBuf, sizeof(r60DataBuf));
    cmd_data_both(0x86, r86DataBuf, sizeof(r86DataBuf));
    cmd_data_both(0xE3, PWS_V, sizeof(PWS_V));
    cmd_data_both(0x61, TRES_V, sizeof(TRES_V));

    cmd_data(0x01, PWR_V, sizeof(PWR_V));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0xB6, rb6DataBuf, sizeof(rb6DataBuf));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0x06, BTST_P_V, sizeof(BTST_P_V));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0xB7, rb7DataBuf, sizeof(rb7DataBuf));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0x05, BTST_N_V, sizeof(BTST_N_V));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0xB0, rb0DataBuf, sizeof(rb0DataBuf));
    vTaskDelay(pdMS_TO_TICKS(10));
    cmd_data(0xB1, rb1DataBuf, sizeof(rb1DataBuf));
    vTaskDelay(pdMS_TO_TICKS(10));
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

    ESP_LOGI(TAG, "Initializing ED2208-NCA (Spectra 6, 13.3\") E-Paper Driver");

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

static void nca_display(uint8_t *image);

static void nca_clear(uint8_t *image, uint8_t color)
{
    uint8_t c = color_get(color);
    uint8_t packed = (c << 4) | c;
    memset(image, packed, EPD_BUF_SIZE);

    ESP_LOGI(TAG, "Clearing display with color 0x%02x", color);
    nca_display(image);
    ESP_LOGI(TAG, "Clear complete");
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

    ESP_LOGI(TAG, "Starting display update: %d bytes", EPD_BUF_SIZE);

    // Re-init before every refresh: the analog side isn't re-armed after POF,
    // so later refreshes leave the picture unchanged (ha-esp32-photoframe #9).
    // Deep-sleeping frames never hit it, as every wake is a boot.
    hw_reset();
    send_init_sequence();

    // CCSET
    cmd_data_both(0xE0, CCSET_V_CUR, sizeof(CCSET_V_CUR));

    wait_busy("ccset");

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
    spi_device_acquire_bus(spi, portMAX_DELAY);

    // Left half
    gpio_set_level(g_cfg.pin_cs, 0);

    gpio_set_level(g_cfg.pin_dc, 0);
    uint8_t dtm_cmd = 0x10;
    spi_transaction_t t_dtm = {.length = 8, .tx_buffer = &dtm_cmd};
    spi_device_transmit(spi, &t_dtm);

    gpio_set_level(g_cfg.pin_dc, 1);

    for (uint16_t row = 0; row < EPD_HEIGHT; row++) {
        fill_line(line_buf, image + (size_t) row * row_stride_bytes, row_stride_bytes, 0,
                  block_w_bytes, mirror);
        spi_transaction_t t_line = {.length = block_w_bytes * 8, .tx_buffer = line_buf};
        spi_device_transmit(spi, &t_line);
    }
    gpio_set_level(g_cfg.pin_cs, 1);

    // Right half
    gpio_set_level(g_cfg.pin_cs1, 0);

    gpio_set_level(g_cfg.pin_dc, 0);
    spi_device_transmit(spi, &t_dtm);

    gpio_set_level(g_cfg.pin_dc, 1);

    for (uint16_t row = 0; row < EPD_HEIGHT; row++) {
        fill_line(line_buf, image + (size_t) row * row_stride_bytes, row_stride_bytes,
                  block_w_bytes, block_w_bytes, mirror);
        spi_transaction_t t_line = {.length = block_w_bytes * 8, .tx_buffer = line_buf};
        spi_device_transmit(spi, &t_line);
    }
    gpio_set_level(g_cfg.pin_cs1, 1);

    spi_device_release_bus(spi);

    free(line_buf);

    cmd_data_both(0x04, NULL, 0);  // PON
    wait_busy("power_on");

    cmd_data_both(0x12, DRF_V, sizeof(DRF_V));  // DRF
    wait_busy("refresh");

    cmd_data_both(0x02, POF_V, sizeof(POF_V));  // POF
    wait_busy("power_off");

    ESP_LOGI(TAG, "Display update complete");

out:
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

    cmd_data(0x07, (uint8_t[]){0xA5}, 1);  // DEEP_SLEEP
    vTaskDelay(pdMS_TO_TICKS(1));
    wait_busy("deepsleep");

    if (g_cfg.pin_enable >= 0) {
        // Drive panel-facing GPIOs low before cutting VDD so they don't
        // back-feed through the panel's ESD diodes; MOSI/SCLK go Hi-Z on their own
        gpio_set_level(g_cfg.pin_cs, 0);
        gpio_set_level(g_cfg.pin_dc, 0);
        gpio_set_level(g_cfg.pin_rst, 0);
        if (g_cfg.pin_cs1 >= 0) {
            gpio_set_level(g_cfg.pin_cs1, 0);
        }

        vTaskDelay(pdMS_TO_TICKS(100));  // let the panel enter sleep first
        gpio_set_level(g_cfg.pin_enable, 0);
        // Latch the pads low so they stay that way through deep sleep
        gpio_hold_en(g_cfg.pin_enable);
        gpio_hold_en(g_cfg.pin_cs);
        gpio_hold_en(g_cfg.pin_dc);
        gpio_hold_en(g_cfg.pin_rst);
        if (g_cfg.pin_cs1 >= 0) {
            gpio_hold_en(g_cfg.pin_cs1);
        }
        gpio_deep_sleep_hold_en();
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
