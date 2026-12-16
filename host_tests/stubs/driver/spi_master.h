// Host-test stub for driver/spi_master.h: tests define the bus functions
#pragma once

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef void *spi_device_handle_t;
typedef struct {
    int clock_speed_hz, mode, spics_io_num, queue_size, flags;
} spi_device_interface_config_t;
typedef struct {
    size_t length;
    const void *tx_buffer;
} spi_transaction_t;

#define SPI_DEVICE_HALFDUPLEX 1
#define spi_bus_add_device(host, cfg, handle) ((void) (cfg), ESP_OK)

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t spi_device_acquire_bus(spi_device_handle_t dev, TickType_t wait);
void spi_device_release_bus(spi_device_handle_t dev);
esp_err_t spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *tx);
#ifdef __cplusplus
}
#endif
