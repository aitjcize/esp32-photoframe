#include "gt911.h"

#include "esp_log.h"
#include "gt911_sleep.h"

static const char *TAG = "gt911";

#define GT911_I2C_TIMEOUT_MS 50

typedef struct {
    i2c_master_bus_handle_t bus;
    gpio_num_t int_pin;
} gt911_ctx_t;

static void set_int_low(void *ctx)
{
    gt911_ctx_t *c = ctx;
    gpio_config_t cfg = {
        .pin_bit_mask = 1ULL << c->int_pin,
        .mode = GPIO_MODE_OUTPUT,
    };
    gpio_config(&cfg);
    gpio_set_level(c->int_pin, 0);
}

static int probe(void *ctx, uint8_t addr)
{
    gt911_ctx_t *c = ctx;
    return i2c_master_probe(c->bus, addr, GT911_I2C_TIMEOUT_MS) == ESP_OK ? 0 : -1;
}

static int i2c_write(void *ctx, uint8_t addr, const uint8_t *buf, size_t len)
{
    gt911_ctx_t *c = ctx;
    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = addr,
        .scl_speed_hz = 100000,
    };
    i2c_master_dev_handle_t dev;
    if (i2c_master_bus_add_device(c->bus, &dev_cfg, &dev) != ESP_OK)
        return -1;
    esp_err_t ret = i2c_master_transmit(dev, buf, len, GT911_I2C_TIMEOUT_MS);
    i2c_master_bus_rm_device(dev);
    return ret == ESP_OK ? 0 : -1;
}

esp_err_t gt911_sleep(i2c_master_bus_handle_t bus, gpio_num_t int_pin)
{
    gt911_ctx_t ctx = {.bus = bus, .int_pin = int_pin};
    gt911_sleep_ops_t ops = {
        .ctx = &ctx,
        .set_int_low = set_int_low,
        .probe = probe,
        .write = i2c_write,
    };
    uint8_t addr = bus ? gt911_sleep_sequence(&ops) : 0;
    if (!bus)
        set_int_low(&ctx);
    gpio_hold_en(int_pin);

    if (addr) {
        ESP_LOGI(TAG, "Touch controller at 0x%02X put to sleep", addr);
        return ESP_OK;
    }
    ESP_LOGI(TAG, "No touch controller answered (absent or already asleep)");
    return ESP_ERR_NOT_FOUND;
}

void gt911_release(gpio_num_t int_pin)
{
    gpio_hold_dis(int_pin);
}
