#pragma once
#include <stddef.h>
#include "shim.h"
typedef int esp_err_t;
typedef int spi_device_handle_t;
enum { ESP_OK, ESP_FAIL };
enum { SPI2_HOST, SPI_DMA_DISABLED };
#define GPIO_MODE_INPUT 0
typedef struct { size_t length; const void *tx_buffer; void *rx_buffer; } spi_transaction_t;
typedef struct { int sclk_io_num, miso_io_num, mosi_io_num, quadwp_io_num, quadhd_io_num; } spi_bus_config_t;
typedef struct { int clock_speed_hz, mode, spics_io_num, queue_size; } spi_device_interface_config_t;
#define ESP_ERROR_CHECK(x) do { if ((x) != ESP_OK) abort(); } while (0)
#define spi_bus_initialize(h, b, d) ((void)(b), ESP_OK)
int spi_bus_add_device(int host, const spi_device_interface_config_t *dev, spi_device_handle_t *out);
int spi_device_polling_transmit(spi_device_handle_t d, spi_transaction_t *t);
#define esp_err_to_name(e) ((void)(e), "panne")
