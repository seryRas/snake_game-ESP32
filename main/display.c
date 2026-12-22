#include "display.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "tlc5947.h"

#define PIN_ADDR0 25
#define PIN_ADDR1 17
#define PIN_ADDR2 16
#define PIN_ADDR3 27
#define PIN_COL_EN 14

#define PIN_TLC_MOSI 23
#define PIN_TLC_SCLK 18
#define PIN_TLC_XLAT 13
#define PIN_TLC_BLANK 12

#define REFRESH_HZ 60
#define COL_PERIOD_US (1000000 / (REFRESH_HZ * MATRIX_WIDTH))
#define MAX_PWM 4095u
#define MAX_RGB8 255u

// tlc5947 channel map from schematic (row0 top, row7 bottom)
const uint8_t MAP_R[ROWS] = {22, 19, 16, 13, 10, 7, 4, 1};
const uint8_t MAP_G[ROWS] = {21, 18, 15, 12, 9, 6, 3, 0};
const uint8_t MAP_B[ROWS] = {23, 20, 17, 14, 11, 8, 5, 2};

// double buffer so drawing doesnt tear the frame
static Rgb12 frameBuffers[2][MATRIX_HEIGHT][MATRIX_WIDTH];
static Rgb12 (*frontBuf)[MATRIX_WIDTH] = frameBuffers[0];
static Rgb12 (*backBuf)[MATRIX_WIDTH] = frameBuffers[1];
static portMUX_TYPE fbLock = portMUX_INITIALIZER_UNLOCKED;

static tlc5947_t tlcDriver;
static esp_timer_handle_t scanTimer = NULL;
static volatile int activeCol = -1;
static uint8_t brightnessPct = 35;

static inline void disableColumns(void) { gpio_set_level(PIN_COL_EN, 1); }

static inline void enableColumn(void) { gpio_set_level(PIN_COL_EN, 0); }

static inline void selectColumnAddr(int col) {
    gpio_set_level(PIN_ADDR0, (col >> 0) & 1);
    gpio_set_level(PIN_ADDR1, (col >> 1) & 1);
    gpio_set_level(PIN_ADDR2, (col >> 2) & 1);
    gpio_set_level(PIN_ADDR3, (col >> 3) & 1);
}

// multiplex timer - switches one column at a time
static void onScanTick(void* arg) {
    (void)arg;

    disableColumns();

    int col = activeCol + 1;
    if (col >= MATRIX_WIDTH) {
        col = 0;
    }
    activeCol = col;

    Rgb12 colData[MATRIX_HEIGHT];
    portENTER_CRITICAL(&fbLock);
    Rgb12(*src)[MATRIX_WIDTH] = frontBuf;
    for (int row = 0; row < MATRIX_HEIGHT; row++) {
        colData[row] = src[row][col];
    }
    portEXIT_CRITICAL(&fbLock);

    for (int row = 0; row < MATRIX_HEIGHT; row++) {
        tlc5947_set_ch(&tlcDriver, MAP_R[row], colData[row].r & 0x0FFFu);
        tlc5947_set_ch(&tlcDriver, MAP_G[row], colData[row].g & 0x0FFFu);
        tlc5947_set_ch(&tlcDriver, MAP_B[row], colData[row].b & 0x0FFFu);
    }
    tlc5947_update(&tlcDriver, true);

    selectColumnAddr(col);
    enableColumn();
}

esp_err_t initDisplay(void) {
    memset(frameBuffers, 0, sizeof(frameBuffers));

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << PIN_ADDR0) | (1ULL << PIN_ADDR1) |
                        (1ULL << PIN_ADDR2) | (1ULL << PIN_ADDR3) |
                        (1ULL << PIN_COL_EN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE};
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;

    disableColumns();
    selectColumnAddr(0);

    tlc5947_config_t cfg = {.host = SPI3_HOST,
                            .mosi_io = PIN_TLC_MOSI,
                            .sclk_io = PIN_TLC_SCLK,
                            .xlat_io = PIN_TLC_XLAT,
                            .blank_io = PIN_TLC_BLANK,
                            .chips = 1,
                            .clock_hz = 30 * 1000 * 1000,
                            .dma_chan = 0};
    err = tlc5947_init(&tlcDriver, &cfg);
    if (err != ESP_OK) return err;

    tlc5947_fill(&tlcDriver, 0);
    tlc5947_update(&tlcDriver, true);

    const esp_timer_create_args_t timerArgs = {
        .callback = &onScanTick,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "matrixScan"};
    err = esp_timer_create(&timerArgs, &scanTimer);
    if (err != ESP_OK) return err;

    return esp_timer_start_periodic(scanTimer, COL_PERIOD_US);
}

void setBrightness(uint8_t percent) {
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
    brightnessPct = percent;
}

// smooth led fade out
static inline uint16_t scaleChannel(uint8_t val) {
    if (val == 0) return 0;

    uint32_t gammaVal =
        ((uint32_t)val * (uint32_t)val * MAX_PWM) / (MAX_RGB8 * MAX_RGB8);
    uint32_t out = (gammaVal * brightnessPct) / 100u;
    if (out == 0) out = 1;
    if (out > MAX_PWM) out = MAX_PWM;
    return (uint16_t)out;
}

Rgb12 rgb8To12(uint8_t r, uint8_t g, uint8_t b) {
    Rgb12 color = {
        .r = scaleChannel(r), .g = scaleChannel(g), .b = scaleChannel(b)};
    return color;
}

void clearScreen(void) { memset(backBuf, 0, sizeof(frameBuffers[0])); }

void fillScreen(Rgb12 color) {
    for (int y = 0; y < MATRIX_HEIGHT; y++) {
        for (int x = 0; x < MATRIX_WIDTH; x++) {
            backBuf[y][x] = color;
        }
    }
}

void drawPixel(int x, int y, Rgb12 color) {
    if (x < 0 || x >= MATRIX_WIDTH || y < 0 || y >= MATRIX_HEIGHT) {
        return;
    }
    backBuf[y][x] = color;
}

// swap buffers under lock
void swapBuffers(void) {
    portENTER_CRITICAL(&fbLock);
    Rgb12(*tmp)[MATRIX_WIDTH] = frontBuf;
    frontBuf = backBuf;
    backBuf = tmp;
    portEXIT_CRITICAL(&fbLock);
}

static const uint8_t* getGlyph3x5(char ch) {
    static const uint8_t digits[10][5] = {
        {0b111, 0b101, 0b101, 0b101, 0b111},
        {0b010, 0b110, 0b010, 0b010, 0b111},
        {0b111, 0b001, 0b111, 0b100, 0b111},
        {0b111, 0b001, 0b111, 0b001, 0b111},
        {0b101, 0b101, 0b111, 0b001, 0b001},
        {0b111, 0b100, 0b111, 0b001, 0b111},
        {0b111, 0b100, 0b111, 0b101, 0b111},
        {0b111, 0b001, 0b010, 0b010, 0b010},
        {0b111, 0b101, 0b111, 0b101, 0b111},
        {0b111, 0b101, 0b111, 0b001, 0b111},
    };
    static const uint8_t blank[5] = {0, 0, 0, 0, 0};

    if (ch >= '0' && ch <= '9') {
        return digits[ch - '0'];
    }
    return blank;
}

void drawChar3x5(int x, int y, char ch, Rgb12 color) {
    const uint8_t* glyph = getGlyph3x5(ch);
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 3; col++) {
            if (glyph[row] & (1u << (2 - col))) {
                drawPixel(x + col, y + row, color);
            }
        }
    }
}

void drawDigit4x5(int x, int y, int digit, Rgb12 color) {
    static const uint8_t digits[10][5] = {
        {0b1111, 0b1001, 0b1001, 0b1001, 0b1111},
        {0b0110, 0b1110, 0b0110, 0b0110, 0b0110},
        {0b1111, 0b0001, 0b1111, 0b1000, 0b1111},
        {0b1111, 0b0001, 0b0111, 0b0001, 0b1111},
        {0b1001, 0b1001, 0b1111, 0b0001, 0b0001},
        {0b1111, 0b1000, 0b1111, 0b0001, 0b1111},
        {0b1111, 0b1000, 0b1111, 0b1001, 0b1111},
        {0b1111, 0b0001, 0b0010, 0b0100, 0b0100},
        {0b1111, 0b1001, 0b1111, 0b1001, 0b1111},
        {0b1111, 0b1001, 0b1111, 0b0001, 0b1111},
    };
    if (digit < 0 || digit > 9) return;

    const uint8_t* glyph = digits[digit];
    for (int row = 0; row < 5; row++) {
        for (int col = 0; col < 4; col++) {
            if (glyph[row] & (1u << (3 - col))) {
                drawPixel(x + col, y + row, color);
            }
        }
    }
}

void drawCenteredScore(int y, int value, Rgb12 color) {
    if (value < 0) value = 0;

    char text[4];
    int len = 0;
    if (value >= 100) {
        text[len++] = (char)('0' + (value / 100));
        text[len++] = (char)('0' + ((value / 10) % 10));
        text[len++] = (char)('0' + (value % 10));
    } else if (value >= 10) {
        text[len++] = (char)('0' + (value / 10));
        text[len++] = (char)('0' + (value % 10));
    } else {
        text[len++] = (char)('0' + value);
    }

    int totalWidth = len * 4 - 1;
    int startX = (MATRIX_WIDTH - totalWidth) / 2;
    for (int i = 0; i < len; i++) {
        drawChar3x5(startX + i * 4, y, text[i], color);
    }
}
