#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define DISPLAY_WIDTH   16
#define DISPLAY_HEIGHT  8

#define DISPLAY_FLIP_X  0
#define DISPLAY_FLIP_Y  0

typedef struct {
    uint16_t r;
    uint16_t g;
    uint16_t b;
} rgb12_t;

esp_err_t display_init(void);

void display_set_brightness(uint8_t percent);

rgb12_t display_rgb8(uint8_t r, uint8_t g, uint8_t b);

void display_clear(void);

void display_fill(rgb12_t color);

void display_set_pixel(int x, int y, rgb12_t color);

void display_present(void);

void display_draw_char3x5(int x, int y, char ch, rgb12_t color);

void display_draw_digit4x5(int x, int y, int digit, rgb12_t color);

void display_draw_number_centered(int y, int value, rgb12_t color);

#ifdef __cplusplus
}
#endif
