#pragma once
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "esp_err.h"
#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROWS 8
#define COLS 16

extern const uint8_t MAP_R[ROWS];
extern const uint8_t MAP_G[ROWS];
extern const uint8_t MAP_B[ROWS];

typedef struct {
    spi_device_handle_t spi;
    gpio_num_t xlat_io;
    gpio_num_t blank_io;
    int chips;
    int channels;
    size_t frame_bytes;
    uint16_t *gs;
    uint8_t  *tx;
} tlc5947_t;

typedef struct {
    spi_host_device_t host;
    int mosi_io;
    int sclk_io;
    gpio_num_t xlat_io;
    gpio_num_t blank_io;
    int chips;
    int clock_hz;
    int dma_chan;
} tlc5947_config_t;

esp_err_t tlc5947_init(tlc5947_t *dev, const tlc5947_config_t *cfg);

void tlc5947_deinit(tlc5947_t *dev);

static inline void tlc5947_set_ch(tlc5947_t *dev, int ch, uint16_t value) {
    if ((unsigned)ch < (unsigned)dev->channels) dev->gs[ch] = (value & 0x0FFFu);
}

static inline uint16_t tlc5947_get_ch(const tlc5947_t *dev, int ch) {
    return (unsigned)ch < (unsigned)dev->channels ? (dev->gs[ch] & 0x0FFFu) : 0;
}

void tlc5947_fill(tlc5947_t *dev, uint16_t value);

uint16_t tlc5947_u8_to_u12_gamma(uint8_t x);

esp_err_t tlc5947_update(tlc5947_t *dev, bool vblank_sync);

void tlc5947_set_blank(const tlc5947_t *dev, bool blank);

#ifdef __cplusplus
}
#endif
