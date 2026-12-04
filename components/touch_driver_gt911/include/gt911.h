#ifndef GT911_H
#define GT911_H

#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Put an idle GT911 touch controller to sleep (Green mode draws ~3.3 mA, Sleep
// ~0.1 mA) and latch INT low through deep sleep. Call gt911_release() on boot.
esp_err_t gt911_sleep(i2c_master_bus_handle_t bus, gpio_num_t int_pin);

// Release the INT pad hold latched by gt911_sleep().
void gt911_release(gpio_num_t int_pin);

#ifdef __cplusplus
}
#endif

#endif  // GT911_H
