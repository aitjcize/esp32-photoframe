// Seeed EE05 monochrome and Sticky grayscale. Sticky register settings and
// detection follow Seeed-Projects/OSHW-reTerminal-Sticky (see docs/BOARDS.md).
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
static bool sticky;
static bool ssd2677;
static bool succeeded;
static bool panel_asleep;
static bool power_off_pending;

static bool transfer(bool data, spi_transaction_t *tx)
{
    if (spi_device_acquire_bus(spi, portMAX_DELAY) != ESP_OK) {
        return false;
    }
    gpio_set_level(pins.pin_dc, data);
    gpio_set_level(pins.pin_cs, 0);
    esp_err_t err = spi_device_polling_transmit(spi, tx);
    gpio_set_level(pins.pin_cs, 1);
    spi_device_release_bus(spi);
    return err == ESP_OK;
}

static bool write_bytes(bool data, const uint8_t *buf, size_t len)
{
    spi_transaction_t tx = {.length = len * 8, .tx_buffer = buf};
    return transfer(data, &tx);
}

static bool read_byte(uint8_t *value)
{
    spi_transaction_t tx = {.rxlength = 8, .rx_buffer = value};
    return transfer(true, &tx);
}

static bool command(uint8_t cmd)
{
    return write_bytes(false, &cmd, 1);
}

static bool busy(void)
{
    return gpio_get_level(pins.pin_busy) == (ssd2677 ? 0 : 1);
}

static bool ready(void)
{
    // Give the controller time to assert it first.
    for (int i = 0; i < 4000; ++i) {
        vTaskDelay(pdMS_TO_TICKS(10));
        if (!busy()) {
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
        if (busy()) {
            return ready();
        }
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    ESP_LOGW(TAG, "Refresh did not start within 1s");
    return false;
}

static bool reg(uint8_t cmd, uint8_t value)
{
    return command(cmd) && write_bytes(true, &value, 1);
}

static void reset_panel(int low_ms)
{
    gpio_set_level(pins.pin_rst, 0);
    vTaskDelay(pdMS_TO_TICKS(low_ms));
    gpio_set_level(pins.pin_rst, 1);
    vTaskDelay(pdMS_TO_TICKS(10));
}

static bool detect_controller(void)
{
    // Both Sticky revisions share the connector. ID and temperature use MOSI.
    reset_panel(20);
    uint8_t id;
    if (!command(0x70) || !read_byte(&id)) {
        return false;
    }
    ssd2677 = id == 0x07;
    ESP_LOGI(TAG, "Sticky controller SSD%d", ssd2677 ? 2677 : 1677);
    return true;
}

static const uint8_t *source_row(const uint8_t *image, int y)
{
    // Sticky mounts the panel at 180 degrees. Combined with its X mirror,
    // this reverses just the rows, on every screen: its display rotation is 0.
    return image + (sticky ? HEIGHT - 1 - y : y) * (WIDTH / 2);
}

// Sticky retains panel power. Finish shutting down the analog supply before
// sending deep sleep or resetting the controller for another refresh.
static bool power_off_2677(void)
{
    if (!power_off_pending)
        return true;
    if (busy() || !reg(0x02, 0) || !ready()) {
        ESP_LOGW(TAG, "Power-off pending");
        return false;
    }
    power_off_pending = false;
    return true;
}

static bool refresh_2677(const uint8_t *image)
{
    static const struct {
        uint8_t cmd, len, data[8];
    } setup[] = {
        {0x00, 2, {0x2f, 0x0e}},
        {0x06, 4, {0x0f, 0x8b, 0x93, 0xc1}},
        {0xe7, 1, {0xc1}},
        {0x30, 1, {0x08}},
        {0x50, 1, {0x77}},
        {0x62, 8, {0x76, 0x76, 0x76, 0x5a, 0x9d, 0x8a, 0x76, 0x62}},
        {0x61, 4, {0x03, 0x20, 0x02, 0xa8}},  // Sticky controller window, 800x480 visible
        {0xe0, 1, {0x10}},
        {0x65, 4, {0}},
        {0xe9, 1, {1}},
    };
    reset_panel(20);
    if (!ready()) {
        return false;
    }
    for (size_t i = 0; i < sizeof(setup) / sizeof(setup[0]); ++i) {
        if (!command(setup[i].cmd) || !write_bytes(true, setup[i].data, setup[i].len))
            return false;
        if (setup[i].cmd == 0x00 && !ready())
            return false;
    }
    uint8_t temp;
    if (!ready() || !command(0x40) || !ready() || !read_byte(&temp) || !reg(0xe0, 0x12) ||
        !reg(0xe6, (int8_t) temp <= 15 ? 0xf1 : 0xfa) || !command(0xa5) || !ready() ||
        !command(0x10)) {
        return false;
    }
    // One packed two-bit row, black=0 and white=3, MSB first.
    uint8_t row[WIDTH / 4];
    for (int y = 0; y < HEIGHT; ++y) {
        const uint8_t *src = source_row(image, y);
        for (int x = 0; x < WIDTH; x += 2) {
            uint8_t pair = src[mirrored ? (WIDTH - 2 - x) / 2 : x / 2];
            uint8_t a = ((pair >> 4) * 3 + 7) / 15;
            uint8_t b = ((pair & 15) * 3 + 7) / 15;
            uint8_t nibble = mirrored ? (b << 2) | a : (a << 2) | b;
            if (x % 4 == 0)
                row[x / 4] = nibble << 4;
            else
                row[x / 4] |= nibble;
        }
        if (!write_bytes(true, row, sizeof(row)))
            return false;
    }
    power_off_pending = true;
    bool ok = command(0x04) && ready() && reg(0x12, 0) && wait_refresh();
    power_off_2677();
    return ok;
}

static bool refresh_1677(const uint8_t *image)
{
    reset_panel(10);
    if (!ready() || !command(0x12) || !ready()) {
        return false;
    }

    // Increment X then Y over the full 800x480 RAM window, origin (0,0).
    const struct {
        uint8_t cmd, len, data[5];
    } setup[] = {
        {0x0c, 5, {0xae, 0xc7, 0xc3, 0xc0, 0x80}},  // booster
        {0x3c, 1, {sticky ? 0x00 : 0x05}},          // border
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

    if (!ready())
        return false;
    // In grayscale RAM 0x24 takes inverted high bits and 0x26 inverted low bits.
    uint8_t hi[WIDTH / 8], lo[WIDTH / 8];
    for (int plane = 0; plane < (sticky ? 2 : 1); ++plane) {
        if (!command(plane ? 0x26 : 0x24))
            return false;
        for (int y = 0; y < HEIGHT; ++y) {
            const uint8_t *src = source_row(image, y);
            if (sticky)
                epaper_row_gray4_planes(lo, hi, src, WIDTH, mirrored);
            else
                epaper_row_bw_plane(hi, src, WIDTH, mirrored);
            if (!write_bytes(true, plane ? lo : hi, sizeof(hi)))
                return false;
        }
    }
    if (sticky && (!command(0x1a) || !write_bytes(true, (uint8_t[]){0x67, 0x00}, 2)))
        return false;
    return reg(0x22, sticky ? 0xd7 : 0xf7) && command(0x20) && wait_refresh();
}

static void sleep_panel(void)
{
    if (!power_off_2677())
        return;
    panel_asleep = ssd2677 ? reg(0x07, 0xa5) : reg(0x10, sticky ? 0x03 : 0x01);
    if (!panel_asleep)
        ESP_LOGW(TAG, "Panel sleep failed");
    vTaskDelay(pdMS_TO_TICKS(100));
}

static void display(uint8_t *image)
{
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_acquire(pm_lock);
    }
#endif
    panel_asleep = false;
    bool detected = !sticky || (power_off_2677() && detect_controller());
    succeeded = detected && image && (ssd2677 ? refresh_2677(image) : refresh_1677(image));
    if (!succeeded) {
        ESP_LOGE(TAG, "Display update failed");
    }
    if (detected && !busy()) {
        sleep_panel();
    }
#ifdef CONFIG_PM_ENABLE
    if (pm_lock) {
        esp_pm_lock_release(pm_lock);
    }
#endif
}

static void init(const epaper_config_t *cfg, const epaper_panel_t *panel)
{
    sticky = panel == &epaper_panel_3in97_gray4;
    ssd2677 = false;
    panel_asleep = false;
    power_off_pending = false;
    pins = *cfg;
    succeeded = false;
    spi_device_interface_config_t device = {
        .clock_speed_hz = 10000000,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
        .flags = SPI_DEVICE_HALFDUPLEX | (sticky ? SPI_DEVICE_3WIRE : SPI_DEVICE_NO_DUMMY),
    };
    ESP_ERROR_CHECK(spi_bus_add_device(pins.spi_host, &device, &spi));

    // Preload the idle levels before releasing the previous deep-sleep holds.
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
    gpio_hold_dis(pins.pin_cs);
    gpio_hold_dis(pins.pin_dc);
    gpio_hold_dis(pins.pin_rst);
    ESP_ERROR_CHECK(gpio_config(&busy));
    if (pins.pin_enable >= 0) {
        gpio_set_level(pins.pin_enable, 1);
        outputs.pin_bit_mask = 1ULL << pins.pin_enable;
        ESP_ERROR_CHECK(gpio_config(&outputs));
        gpio_hold_dis(pins.pin_enable);
        if (sticky) {
            gpio_sleep_sel_dis(pins.pin_enable);
            gpio_sleep_sel_dis(pins.pin_rst);
            gpio_sleep_sel_dis(pins.pin_cs);
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
#ifdef CONFIG_PM_ENABLE
    ESP_ERROR_CHECK_WITHOUT_ABORT(
        esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "epd_update", &pm_lock));
#endif
}

static void enter_deepsleep(void)
{
    if (sticky) {
        // Seeed retains the rail during sleep. A wake without a refresh still
        // needs to put the controller to sleep before the host stops.
        if (!panel_asleep && (power_off_pending || detect_controller()) && ready()) {
            sleep_panel();
        }
        gpio_hold_en(pins.pin_cs);
        gpio_hold_en(pins.pin_rst);
        gpio_hold_en(pins.pin_enable);
        return;
    }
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

const epaper_panel_t epaper_panel_3in97_gray4 = {
    .id = "3in97_gray4",
    .label = "3.97\" four-level grayscale (800x480)",
    .display_type = "gc4",
    .driver = &driver,
};
