#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define MATRIX_WIDTH 16
#define MATRIX_HEIGHT 8

typedef struct {
    uint16_t r;
    uint16_t g;
    uint16_t b;
} Rgb12;

esp_err_t initDisplay(void);
void setBrightness(uint8_t percent);
Rgb12 rgb8To12(uint8_t r, uint8_t g, uint8_t b);

void clearScreen(void);
void fillScreen(Rgb12 color);
void drawPixel(int x, int y, Rgb12 color);
void swapBuffers(void);

void drawChar3x5(int x, int y, char ch, Rgb12 color);
void drawDigit4x5(int x, int y, int digit, Rgb12 color);
void drawCenteredScore(int y, int value, Rgb12 color);
