#include "display.h"
#include "tlc5947.h"

#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "esp_timer.h"
#include "driver/gpio.h"

#include <string.h>

#define HCT154_ADDR0    25
#define HCT154_ADDR1    17
#define HCT154_ADDR2    16
#define HCT154_ADDR3    27
#define HCT154_COL_EN   14

#define TLC_MOSI        23
#define TLC_SCLK        18
#define TLC_XLAT        13
#define TLC_BLANK       12

#define DISPLAY_FRAME_RATE_HZ   60
#define DISPLAY_COL_DWELL_US    (1000000 / (DISPLAY_FRAME_RATE_HZ * DISPLAY_WIDTH))

const uint8_t MAP_R[ROWS] = {22, 19, 16, 13, 10, 7, 4, 1};
const uint8_t MAP_G[ROWS] = {21, 18, 15, 12,  9, 6, 3, 0};
const uint8_t MAP_B[ROWS] = {23, 20, 17, 14, 11, 8, 5, 2};

static rgb12_t fb_buf[2][DISPLAY_HEIGHT][DISPLAY_WIDTH];
static rgb12_t (*fb_front)[DISPLAY_WIDTH] = fb_buf[0];
static rgb12_t (*fb_back)[DISPLAY_WIDTH]  = fb_buf[1];
static portMUX_TYPE fb_mux = portMUX_INITIALIZER_UNLOCKED;

static tlc5947_t s_tlc;
static esp_timer_handle_t s_scan_timer = NULL;
static volatile int s_cur_col = -1;

static uint8_t s_brightness_pct = 35;

static inline void col_disable_all(void) {
    gpio_set_level(HCT154_COL_EN, 1);
}

static inline void col_enable_selected(void) {
    gpio_set_level(HCT154_COL_EN, 0);
}

static inline void col_select(int col) {
    gpio_set_level(HCT154_ADDR0, (col >> 0) & 1);
    gpio_set_level(HCT154_ADDR1, (col >> 1) & 1);
    gpio_set_level(HCT154_ADDR2, (col >> 2) & 1);
    gpio_set_level(HCT154_ADDR3, (col >> 3) & 1);
}

static void scan_timer_cb(void *arg) {
    (void)arg;

    col_disable_all();

    int col = s_cur_col + 1;
    if (col >= DISPLAY_WIDTH) {
        col = 0;
    }
    s_cur_col = col;

    rgb12_t col_pixels[DISPLAY_HEIGHT];
    portENTER_CRITICAL(&fb_mux);
    rgb12_t (*front)[DISPLAY_WIDTH] = fb_front;
    for (int r = 0; r < DISPLAY_HEIGHT; ++r) {
        col_pixels[r] = front[r][col];
    }
    portEXIT_CRITICAL(&fb_mux);

    for (int r = 0; r < DISPLAY_HEIGHT; ++r) {
        tlc5947_set_ch(&s_tlc, MAP_R[r], col_pixels[r].r & 0x0FFFu);
        tlc5947_set_ch(&s_tlc, MAP_G[r], col_pixels[r].g & 0x0FFFu);
        tlc5947_set_ch(&s_tlc, MAP_B[r], col_pixels[r].b & 0x0FFFu);
    }
    tlc5947_update(&s_tlc, true);

    col_select(col);
    col_enable_selected();
}

esp_err_t display_init(void) {
    memset(fb_buf, 0, sizeof(fb_buf));

    gpio_config_t io = {
        .pin_bit_mask = (1ULL << HCT154_ADDR0) | (1ULL << HCT154_ADDR1) |
                        (1ULL << HCT154_ADDR2) | (1ULL << HCT154_ADDR3) |
                        (1ULL << HCT154_COL_EN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    esp_err_t err = gpio_config(&io);
    if (err != ESP_OK) return err;

    col_disable_all();
    col_select(0);

    tlc5947_config_t cfg = {
        .host = SPI3_HOST,
        .mosi_io = TLC_MOSI,
        .sclk_io = TLC_SCLK,
        .xlat_io = TLC_XLAT,
        .blank_io = TLC_BLANK,
        .chips = 1,
        .clock_hz = 30 * 1000 * 1000,
        .dma_chan = 0
    };
    err = tlc5947_init(&s_tlc, &cfg);
    if (err != ESP_OK) return err;

    tlc5947_fill(&s_tlc, 0);
    tlc5947_update(&s_tlc, true);

    const esp_timer_create_args_t scan_args = {
        .callback = &scan_timer_cb,
        .arg = NULL,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "disp_scan"
    };
    err = esp_timer_create(&scan_args, &s_scan_timer);
    if (err != ESP_OK) return err;

    return esp_timer_start_periodic(s_scan_timer, DISPLAY_COL_DWELL_US);
}

void display_set_brightness(uint8_t percent) {
    if (percent < 1) percent = 1;
    if (percent > 100) percent = 100;
    s_brightness_pct = percent;
}

static inline uint16_t u8_to_u12_scaled(uint8_t v) {
    if (v == 0) return 0;

    uint32_t lin = ((uint32_t)v * (uint32_t)v * 4095u) / (255u * 255u);
    uint32_t scaled = (lin * s_brightness_pct) / 100u;
    if (scaled == 0) scaled = 1;
    if (scaled > 4095u) scaled = 4095u;
    return (uint16_t)scaled;
}

rgb12_t display_rgb8(uint8_t r, uint8_t g, uint8_t b) {
    rgb12_t c = {
        .r = u8_to_u12_scaled(r),
        .g = u8_to_u12_scaled(g),
        .b = u8_to_u12_scaled(b)
    };
    return c;
}

void display_clear(void) {
    memset(fb_back, 0, sizeof(fb_buf[0]));
}

void display_fill(rgb12_t color) {
    for (int y = 0; y < DISPLAY_HEIGHT; ++y) {
        for (int x = 0; x < DISPLAY_WIDTH; ++x) {
            fb_back[y][x] = color;
        }
    }
}

void display_set_pixel(int x, int y, rgb12_t color) {
    if (x < 0 || x >= DISPLAY_WIDTH || y < 0 || y >= DISPLAY_HEIGHT) {
        return;
    }
#if DISPLAY_FLIP_X
    x = (DISPLAY_WIDTH - 1) - x;
#endif
#if DISPLAY_FLIP_Y
    y = (DISPLAY_HEIGHT - 1) - y;
#endif
    fb_back[y][x] = color;
}

void display_present(void) {
    portENTER_CRITICAL(&fb_mux);
    rgb12_t (*tmp)[DISPLAY_WIDTH] = fb_front;
    fb_front = fb_back;
    fb_back = tmp;
    portEXIT_CRITICAL(&fb_mux);
}

static const uint8_t *font3x5_glyph(char ch) {
    static const uint8_t DIGITS[10][5] = {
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
    static const uint8_t GLYPH_S[5]     = {0b111, 0b100, 0b111, 0b001, 0b111};
    static const uint8_t GLYPH_P[5]     = {0b111, 0b101, 0b111, 0b100, 0b100};
    static const uint8_t GLYPH_G[5]     = {0b111, 0b100, 0b101, 0b101, 0b111};
    static const uint8_t GLYPH_O[5]     = {0b111, 0b101, 0b101, 0b101, 0b111};
    static const uint8_t GLYPH_DASH[5]  = {0b000, 0b000, 0b111, 0b000, 0b000};
    static const uint8_t GLYPH_SPACE[5] = {0b000, 0b000, 0b000, 0b000, 0b000};

    if (ch >= '0' && ch <= '9') return DIGITS[ch - '0'];
    switch (ch) {
        case 'S': return GLYPH_S;
        case 'P': return GLYPH_P;
        case 'G': return GLYPH_G;
        case 'O': return GLYPH_O;
        case '-': return GLYPH_DASH;
        default:  return GLYPH_SPACE;
    }
}

void display_draw_char3x5(int x, int y, char ch, rgb12_t color) {
    const uint8_t *g = font3x5_glyph(ch);
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 3; ++col) {
            if (g[row] & (1u << (2 - col))) {
                display_set_pixel(x + col, y + row, color);
            }
        }
    }
}

void display_draw_digit4x5(int x, int y, int digit, rgb12_t color) {
    static const uint8_t DIGITS4X5[10][5] = {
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
    const uint8_t *g = DIGITS4X5[digit];
    for (int row = 0; row < 5; ++row) {
        for (int col = 0; col < 4; ++col) {
            if (g[row] & (1u << (3 - col))) {
                display_set_pixel(x + col, y + row, color);
            }
        }
    }
}

void display_draw_number_centered(int y, int value, rgb12_t color) {
    if (value < 0) value = 0;
    if (value > 999) value = 999;

    char buf[4];
    int len = 0;
    if (value >= 100) {
        buf[len++] = (char)('0' + (value / 100));
        buf[len++] = (char)('0' + ((value / 10) % 10));
        buf[len++] = (char)('0' + (value % 10));
    } else if (value >= 10) {
        buf[len++] = (char)('0' + (value / 10));
        buf[len++] = (char)('0' + (value % 10));
    } else {
        buf[len++] = (char)('0' + value);
    }

    int total_w = len * 4 - 1;
    int start_x = (DISPLAY_WIDTH - total_w) / 2;
    for (int i = 0; i < len; ++i) {
        display_draw_char3x5(start_x + i * 4, y, buf[i], color);
    }
}
