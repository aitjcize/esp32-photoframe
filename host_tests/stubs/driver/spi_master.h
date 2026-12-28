// Host-test stub for driver/spi_master.h: tests define the bus functions
#pragma once

#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

typedef void *spi_device_handle_t;
typedef struct {
    int clock_speed_hz, mode, spics_io_num, queue_size, flags;
} spi_device_interface_config_t;
typedef struct {
    uint32_t flags;
    uint16_t cmd;
    size_t length;
    size_t rxlength;
    const void *tx_buffer;
    void *rx_buffer;
} spi_transaction_t;
typedef struct {
    spi_transaction_t base;
    uint8_t command_bits;
} spi_transaction_ext_t;

#define SPI_DEVICE_HALFDUPLEX 1
#define SPI_DEVICE_NO_DUMMY 2
#define SPI_DEVICE_3WIRE 4
#define SPI_TRANS_VARIABLE_CMD 1
#define spi_bus_add_device(host, cfg, handle) \
    ((void) (cfg), *(handle) = (spi_device_handle_t) 1, ESP_OK)

#ifdef __cplusplus
extern "C" {
#endif
esp_err_t spi_device_acquire_bus(spi_device_handle_t dev, TickType_t wait);
void spi_device_release_bus(spi_device_handle_t dev);
esp_err_t spi_device_transmit(spi_device_handle_t dev, spi_transaction_t *tx);
esp_err_t spi_device_polling_transmit(spi_device_handle_t dev, spi_transaction_t *tx);
esp_err_t spi_device_polling_start(spi_device_handle_t dev, spi_transaction_t *tx, TickType_t wait);
esp_err_t spi_device_polling_end(spi_device_handle_t dev, TickType_t wait);
#ifdef __cplusplus
}
#endif
