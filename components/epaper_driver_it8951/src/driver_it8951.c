// IT8951 T-CON driver (GC16 grayscale), e.g. the reTerminal E1003's ED103TC2.
// Protocol reference: ITE IT8951 / Waveshare IT8951 HAT sample code.
//
// The IT8951 drives the waveforms and TPS65185 bias itself; we stream 4bpp
// gray (high nibble = first pixel) over SPI with manual CS, RST and HRDY.
//
// NOTE: a wrong epaper_panel_t.scan_right_to_left mirrors the picture or
// reverses every group of 4 pixels. If contrast is off, set the board's VCOM
// to the value printed on the panel FPC.

#include <string.h>

#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "epaper.h"
#include "epaper_row.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#ifdef CONFIG_PM_ENABLE
#include "esp_pm.h"
#endif

static const char *TAG = "it8951";

#define IT8951_TCON_SYS_RUN 0x0001
#define IT8951_TCON_STANDBY 0x0002
#define IT8951_TCON_SLEEP 0x0003
#define IT8951_TCON_REG_RD 0x0010
#define IT8951_TCON_REG_WR 0x0011
#define IT8951_TCON_LD_IMG_AREA 0x0021
#define IT8951_TCON_LD_IMG_END 0x0022
#define IT8951_CMD_DPY_AREA 0x0034
#define IT8951_CMD_GET_DEV_INFO 0x0302
#define IT8951_CMD_VCOM 0x0039
#define IT8951_CMD_TEMP 0x0040

#define IT8951_REG_LISAR 0x0208    // Load Image Start Addr (32-bit: lo@+0, hi@+2)
#define IT8951_REG_LUTAFSR 0x1224  // LUT/display busy status (0 = idle)
#define IT8951_REG_I80CPCR 0x0004  // Host packed-write control

// SPI preambles (16-bit, MSB first)
#define IT8951_PRE_CMD 0x6000
#define IT8951_PRE_WR_DATA 0x0000
#define IT8951_PRE_RD_DATA 0x1000

#define IT8951_BPP_4 2  // pixel-format field: 0=2bpp,1=3bpp,2=4bpp,3=8bpp
#define IT8951_LD_ENDIAN_LITTLE 0
#define IT8951_LD_ENDIAN_BIG 1
#define IT8951_LD_ROTATE 0

// Display modes, as numbered in the ED103TC2's waveform
#define IT8951_MODE_INIT 0
#define IT8951_MODE_GC16 2
#define IT8951_MODE_A2 6

// Fallback VCOM (-2.0 V) if the stored one is invalid (symptom: a blank panel)
#define IT8951_DEFAULT_VCOM_MV 2000

// The waveform is picked by temperature; unless forced, GC16 can refresh blank.
// Room temperature is close enough: the waveform tolerance is wide.
#define IT8951_DEFAULT_TEMP_C 20

// Reads above 4 MHz return stale MISO (Seeed's driver reads at 4 MHz too); the
// ~30 s refresh dominates anyway, so writes run at 4 MHz too
#define IT8951_SPI_CLOCK_HZ (4 * 1000 * 1000)
#define IT8951_SPI_CHUNK 4000  // must be <= bus max_transfer_sz
#define IT8951_BUSY_TIMEOUT_US (5 * 1000 * 1000)
// A refresh (the INIT clear, then GC16) takes longer than a handshake
#define IT8951_REFRESH_TIMEOUT_US (40 * 1000 * 1000)

typedef struct {
    uint16_t panel_w;
    uint16_t panel_h;
    uint16_t img_addr_l;
    uint16_t img_addr_h;
    uint16_t fw_version[8];
    uint16_t lut_version[8];
} it8951_dev_info_t;

static spi_device_handle_t s_spi = NULL;
// Bounce buffer: SPI DMA can't transmit from the PSRAM frame buffer
static uint8_t *s_dma_buf = NULL;
static int s_pin_cs = -1;
static int s_pin_rst = -1;
static int s_pin_busy = -1;    // HRDY: high = ready, low = busy
static int s_pin_enable = -1;  // EPD bias (TPS65185) enable
static uint32_t s_img_addr = 0;
static int8_t s_temp_c = IT8951_DEFAULT_TEMP_C;  // for waveform select
// ED103TC2 geometry until GetSystemInfo; a board may set its own in epaper_config_t
static it8951_dev_info_t s_dev = {.panel_w = 1872, .panel_h = 1404};
// The ED103TC2 boards (E1003, EE03) scan right to left; the M5Paper left to right
static bool s_scan_right_to_left = false;
// epaper_panel_t.mirror, on top of the scan direction
static bool s_mirror = false;
// An HRDY timeout or SPI error since it was last cleared
static bool s_io_failed = false;
static bool s_display_succeeded;

#ifdef CONFIG_PM_ENABLE
// Light sleep mid-update would corrupt the SPI image stream
static esp_pm_lock_handle_t pm_lock = NULL;
#endif

static inline void cs_low(void)
{
    gpio_set_level(s_pin_cs, 0);
}
static inline void cs_high(void)
{
    gpio_set_level(s_pin_cs, 1);
}

// False on HRDY timeout
static bool wait_ready(void)
{
    int64_t deadline = esp_timer_get_time() + IT8951_BUSY_TIMEOUT_US;
    while (gpio_get_level(s_pin_busy) == 0) {
        if (esp_timer_get_time() > deadline) {
            ESP_LOGE(TAG, "HRDY timeout");
            s_io_failed = true;
            return false;
        }
        vTaskDelay(1);
    }
    return true;
}

static void spi_tx(const uint8_t *tx, size_t len)
{
    spi_transaction_t t = {.length = len * 8, .tx_buffer = tx};
    esp_err_t ret = spi_device_polling_transmit(s_spi, &t);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "SPI tx %d bytes failed: %s", (int) len, esp_err_to_name(ret));
        s_io_failed = true;
    }
}

static void spi_txrx(const uint8_t *tx, uint8_t *rx, size_t len)
{
    spi_transaction_t t = {.length = len * 8, .tx_buffer = tx, .rx_buffer = rx};
    if (spi_device_polling_transmit(s_spi, &t) != ESP_OK) {
        s_io_failed = true;
    }
}

static void spi_write16(uint16_t v)
{
    uint8_t b[2] = {(uint8_t) (v >> 8), (uint8_t) (v & 0xFF)};
    spi_tx(b, 2);
}

static uint16_t spi_read16(void)
{
    uint8_t tx[2] = {0, 0};
    uint8_t rx[2] = {0, 0};
    spi_txrx(tx, rx, 2);
    return ((uint16_t) rx[0] << 8) | rx[1];
}

// These hold the bus while CS is low: wait_ready() yields, and an SD
// transaction on the shared bus would be clocked into the IT8951. Acquired
// after the first wait_ready so a long wait doesn't block the SD.
static void it8951_write_cmd(uint16_t cmd)
{
    wait_ready();
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    cs_low();
    spi_write16(IT8951_PRE_CMD);
    wait_ready();
    spi_write16(cmd);
    cs_high();
    spi_device_release_bus(s_spi);
}

static void it8951_write_data(uint16_t data)
{
    wait_ready();
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    cs_low();
    spi_write16(IT8951_PRE_WR_DATA);
    wait_ready();
    spi_write16(data);
    cs_high();
    spi_device_release_bus(s_spi);
}

static uint16_t it8951_read_data(void)
{
    wait_ready();
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    cs_low();
    spi_write16(IT8951_PRE_RD_DATA);
    wait_ready();
    (void) spi_read16();  // dummy word (read latency)
    wait_ready();
    uint16_t v = spi_read16();
    cs_high();
    spi_device_release_bus(s_spi);
    return v;
}

static void it8951_read_data_buf(uint16_t *buf, size_t words)
{
    wait_ready();
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    cs_low();
    spi_write16(IT8951_PRE_RD_DATA);
    wait_ready();
    (void) spi_read16();  // dummy word (read latency)
    wait_ready();
    // One continuous transaction: gaps between words can re-present stale MISO
    uint8_t rx[64] = {0};
    const size_t nbytes = words * 2;
    if (nbytes <= sizeof(rx)) {
        spi_transaction_t t = {.length = nbytes * 8, .rxlength = nbytes * 8, .rx_buffer = rx};
        esp_err_t ret = spi_device_polling_transmit(s_spi, &t);
        if (ret != ESP_OK) {
            ESP_LOGE(TAG, "SPI read %d bytes failed: %s", (int) nbytes, esp_err_to_name(ret));
            s_io_failed = true;
        }
        for (size_t i = 0; i < words; i++) {
            buf[i] = ((uint16_t) rx[i * 2] << 8) | rx[i * 2 + 1];
        }
    } else {
        for (size_t i = 0; i < words; i++) {
            buf[i] = spi_read16();
        }
    }
    cs_high();
    spi_device_release_bus(s_spi);
}

static void it8951_write_reg(uint16_t reg, uint16_t val)
{
    it8951_write_cmd(IT8951_TCON_REG_WR);
    it8951_write_data(reg);
    it8951_write_data(val);
}

static uint16_t it8951_read_reg(uint16_t reg)
{
    it8951_write_cmd(IT8951_TCON_REG_RD);
    it8951_write_data(reg);
    return it8951_read_data();
}

static void it8951_reset(void)
{
    // Boards without a reset line (M5Paper) cycle the supply rail instead
    if (s_pin_rst < 0) {
        return;
    }
    gpio_set_level(s_pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(s_pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(100));
}

static bool it8951_get_dev_info(void)
{
    for (int attempt = 0; attempt < 8; attempt++) {
        it8951_write_cmd(IT8951_CMD_GET_DEV_INFO);
        it8951_read_data_buf((uint16_t *) &s_dev, sizeof(s_dev) / 2);
        uint32_t addr = ((uint32_t) s_dev.img_addr_h << 16) | s_dev.img_addr_l;
        // Guard against a flaky SPI read: sane size, address in the external RAM window
        if (s_dev.panel_w >= 100 && s_dev.panel_w <= 4096 && s_dev.panel_h >= 100 &&
            s_dev.panel_h <= 4096 && addr >= 0x100000 && addr < 0x04000000) {
            s_img_addr = addr;
            return true;
        }
        ESP_LOGW(TAG, "dev info invalid (panel %ux%u, addr 0x%08lx), retry", s_dev.panel_w,
                 s_dev.panel_h, (unsigned long) addr);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    ESP_LOGE(TAG, "GetSystemInfo failed validation after retries");
    return false;
}

static int16_t it8951_get_vcom(void)
{
    it8951_write_cmd(IT8951_CMD_VCOM);
    it8951_write_data(0);  // 0 = read
    return (int16_t) it8951_read_data();
}

static void it8951_set_vcom(uint16_t mv)
{
    it8951_write_cmd(IT8951_CMD_VCOM);
    it8951_write_data(1);  // 1 = set
    it8951_write_data(mv);
}

static void it8951_set_temp(int16_t celsius)
{
    it8951_write_cmd(IT8951_CMD_TEMP);
    it8951_write_data(1);  // 1 = force-write temperature
    it8951_write_data((uint16_t) celsius);
}

static void it8951_set_target_memory(uint32_t addr)
{
    it8951_write_reg(IT8951_REG_LISAR + 2, (uint16_t) (addr >> 16));
    it8951_write_reg(IT8951_REG_LISAR, (uint16_t) (addr & 0xFFFF));
}

static void it8951_wait_display_ready(void)
{
    int64_t deadline = esp_timer_get_time() + IT8951_REFRESH_TIMEOUT_US;
    while (it8951_read_reg(IT8951_REG_LUTAFSR) != 0) {
        if (esp_timer_get_time() > deadline) {
            ESP_LOGE(TAG, "display LUT timeout");
            s_io_failed = true;
            return;
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

static void it8951_display_area(uint16_t x, uint16_t y, uint16_t w, uint16_t h, uint16_t mode)
{
    it8951_wait_display_ready();
    it8951_write_cmd(IT8951_CMD_DPY_AREA);
    it8951_write_data(x);
    it8951_write_data(y);
    it8951_write_data(w);
    it8951_write_data(h);
    it8951_write_data(mode);
}

static void it8951_init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    s_pin_cs = cfg->pin_cs;
    s_pin_rst = cfg->pin_rst;
    s_pin_busy = cfg->pin_busy;
    s_pin_enable = cfg->pin_enable;
    s_scan_right_to_left = panel->scan_right_to_left;
    if (cfg->panel_w > 0 && cfg->panel_h > 0) {
        s_dev.panel_w = (uint16_t) cfg->panel_w;
        s_dev.panel_h = (uint16_t) cfg->panel_h;
    }

    // Release the hold latched for deep sleep, or the bias stays off
    if (s_pin_enable >= 0) {
        gpio_hold_dis(s_pin_enable);
    }

    gpio_config_t out_cfg = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << s_pin_cs),
    };
    if (s_pin_rst >= 0) {
        out_cfg.pin_bit_mask |= (1ULL << s_pin_rst);
    }
    if (s_pin_enable >= 0) {
        out_cfg.pin_bit_mask |= (1ULL << s_pin_enable);
    }
    gpio_config(&out_cfg);
    gpio_config_t in_cfg = {
        .mode = GPIO_MODE_INPUT,
        .pin_bit_mask = (1ULL << s_pin_busy),
    };
    gpio_config(&in_cfg);

    cs_high();
    if (s_pin_rst >= 0) {
        gpio_set_level(s_pin_rst, 1);
    }
    if (s_pin_enable >= 0) {
        gpio_set_level(s_pin_enable, 1);
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    // Manual CS: it must stay low across preamble and payload
    spi_device_interface_config_t dev_cfg = {
        .clock_speed_hz = IT8951_SPI_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    esp_err_t ret = spi_bus_add_device(cfg->spi_host, &dev_cfg, &s_spi);
    if (ret != ESP_OK) {
        ESP_LOGE(TAG, "spi_bus_add_device failed: %s", esp_err_to_name(ret));
        return;
    }

#ifdef CONFIG_PM_ENABLE
    esp_err_t pm_ret = esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock);
    if (pm_ret != ESP_OK) {
        ESP_LOGE(TAG, "Failed to create PM lock: %s", esp_err_to_name(pm_ret));
    }
#endif

    s_dma_buf = heap_caps_malloc(IT8951_SPI_CHUNK, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
    if (!s_dma_buf) {
        ESP_LOGE(TAG, "failed to alloc %d-byte SPI DMA buffer", IT8951_SPI_CHUNK);
    }

    it8951_reset();
    if (!wait_ready()) {
        ESP_LOGE(TAG, "IT8951 not responding after reset");
        return;
    }

    it8951_write_cmd(IT8951_TCON_SYS_RUN);
    if (!it8951_get_dev_info()) {
        ESP_LOGE(TAG, "aborting init: no valid device info");
        return;
    }

    int16_t vcom = it8951_get_vcom();
    if (cfg->vcom_mv > 0) {
        // The board's value (from the panel FPC) beats the stored one
        if (vcom != cfg->vcom_mv) {
            ESP_LOGI(TAG, "VCOM %d mV -> board value -%d mV", vcom, cfg->vcom_mv);
            it8951_set_vcom((uint16_t) cfg->vcom_mv);
        }
    } else if (vcom <= 0 || vcom > 5000) {
        ESP_LOGW(TAG, "VCOM invalid; applying -%d mV default", IT8951_DEFAULT_VCOM_MV);
        it8951_set_vcom(IT8951_DEFAULT_VCOM_MV);
    }

    // Packed write, so streamed image data isn't byte-padded
    it8951_write_reg(IT8951_REG_I80CPCR, 0x0001);

    // Refined later by it8951_set_temperature() from a live sensor reading
    it8951_set_temp(s_temp_c);
}

static void it8951_set_mirror(bool mirror)
{
    s_mirror = mirror;
}

static void it8951_set_temperature(int8_t celsius)
{
    s_temp_c = celsius;
    if (s_spi) {
        it8951_set_temp(celsius);
    }
}

static void it8951_display(uint8_t *image)
{
    s_display_succeeded = false;
    if (!s_spi || !image || !s_dma_buf) {
        return;
    }
    s_io_failed = false;
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    const uint16_t w = s_dev.panel_w;
    const uint16_t h = s_dev.panel_h;
    const size_t row_bytes = (size_t) w / 2;

    it8951_set_target_memory(s_img_addr);

    it8951_write_cmd(IT8951_TCON_LD_IMG_AREA);
    // Little-endian reverses each word's 4 pixels; with the row's words
    // reversed below, that reverses every pixel for right-to-left panels
    const uint16_t ld_endian =
        s_scan_right_to_left ? IT8951_LD_ENDIAN_LITTLE : IT8951_LD_ENDIAN_BIG;
    it8951_write_data((ld_endian << 8) | (IT8951_BPP_4 << 4) | IT8951_LD_ROTATE);
    it8951_write_data(0);  // x
    it8951_write_data(0);  // y
    it8951_write_data(w);
    it8951_write_data(h);

    const bool mirror = s_mirror;
    wait_ready();
    // One CS-low session (toggling CS resets the write pointer), holding the
    // bus so an SD transaction can't be clocked in and shift every later row
    spi_device_acquire_bus(s_spi, portMAX_DELAY);
    cs_low();
    spi_write16(IT8951_PRE_WR_DATA);
    for (uint16_t y = 0; y < h; y++) {
        const uint8_t *src = image + (size_t) y * row_bytes;
        epaper_row_for_scan(s_dma_buf, src, row_bytes, s_scan_right_to_left, mirror);
        spi_tx(s_dma_buf, row_bytes);
        // Yield so the busy-spinning push doesn't trip the IDLE watchdog; the
        // IT8951 has no inter-row deadline
        if ((y & 63) == 63) {
            vTaskDelay(1);
        }
    }
    cs_high();
    spi_device_release_bus(s_spi);

    it8951_write_cmd(IT8951_TCON_LD_IMG_END);

    // Never refresh a frame that didn't load in full
    if (!s_io_failed) {
        // A white INIT clear first: GC16 alone leaves visible ghosting (e.g. of
        // a QR code). The image is already loaded, so only the brief clear
        // precedes it.
        it8951_display_area(0, 0, w, h, IT8951_MODE_INIT);
        it8951_wait_display_ready();

        it8951_display_area(0, 0, w, h, IT8951_MODE_GC16);
        it8951_wait_display_ready();
    }
    // A refresh wait that times out may still have redrawn; it counts as failed
    s_display_succeeded = !s_io_failed;
    if (!s_display_succeeded) {
        ESP_LOGE(TAG, "Display update failed");
    }

#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
}

static bool it8951_last_display_succeeded(void)
{
    return s_display_succeeded;
}

static void it8951_clear(uint8_t *image, uint8_t color)
{
    (void) color;
    // Always white (nibble 0xF): the Spectra white index doesn't map to a gray.
    // The caller then displays the buffer.
    if (image) {
        memset(image, 0xFF, (size_t) s_dev.panel_w * s_dev.panel_h / 2);
    }
}

static void it8951_enter_deepsleep(void)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    if (s_spi) {
        it8951_write_cmd(IT8951_TCON_SLEEP);
    }
    // The board cuts IT8951 core power separately
    if (s_pin_enable >= 0) {
        gpio_set_level(s_pin_enable, 0);
        // Latch it, or the TPS65185 enable floats up in deep sleep and the bias
        // rail draws milliamps all night
        gpio_hold_en(s_pin_enable);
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

static uint16_t it8951_get_width(void)
{
    return s_dev.panel_w;
}

static uint16_t it8951_get_height(void)
{
    return s_dev.panel_h;
}

const epaper_driver_t epaper_driver_it8951 = {
    .init = it8951_init,
    .display = it8951_display,
    .last_display_succeeded = it8951_last_display_succeeded,
    .clear = it8951_clear,
    .enter_deepsleep = it8951_enter_deepsleep,
    .set_mirror = it8951_set_mirror,
    .set_temperature = it8951_set_temperature,
    .get_width = it8951_get_width,
    .get_height = it8951_get_height,
};

const epaper_panel_t epaper_panel_10in3_ed103tc2 = {
    .id = "10in3_ed103tc2",
    .label = "10.3\" ED103TC2 (1872x1404)",
    .display_type = "gc16",
    .driver = &epaper_driver_it8951,
    .scan_right_to_left = true,
};

// Rows run the other way from the ED103TC2's, so with its settings the
// picture comes out mirrored (#161)
const epaper_panel_t epaper_panel_10in3_es103tc1 = {
    .id = "10in3_es103tc1",
    .label = "10.3\" ES103TC1 (1872x1404)",
    .display_type = "gc16",
    .driver = &epaper_driver_it8951,
    .scan_right_to_left = true,
    .mirror = true,
};

const epaper_panel_t epaper_panel_4in7_ed047tc2 = {
    .id = "4in7_ed047tc2",
    .label = "4.7\" ED047TC2 (960x540)",
    .display_type = "gc16",
    .driver = &epaper_driver_it8951,
};
