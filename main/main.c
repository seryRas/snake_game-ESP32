#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "driver/gpio.h"
#include "tlc5947.h"
#include <string.h>
#include <stdbool.h>
#include <stdint.h>


// ==== PINY 74HCT154 ====
// Adresové vstupy: A = ADDR0, B = ADDR1, C = ADDR2, D = ADDR3
#define HCT154_ADDR0   25
#define HCT154_ADDR1   17
#define HCT154_ADDR2   16
#define HCT154_ADDR3   27
// COL_EN = společné povolení výstupů (invertované řízení):
//   HIGH = všechny sloupce vypnuté
//   LOW  = dekodér aktivní, vybraný sloupec povolen
#define HCT154_COL_EN  14


// ==== TLC5947 PINY ====
#define TLC_MOSI 23
#define TLC_SCLK 18
#define TLC_XLAT 13
#define TLC_BLANK 12


// Cílová frame rate a odvozené časy
#define FRAME_RATE_HZ        50
#define COL_DWELL_US         (1000000 / (FRAME_RATE_HZ * COLS))


// --- 16bit framebuffer (hodnoty 0..4095) ---
typedef struct { uint16_t r, g, b; } rgb16_t;
static rgb16_t fb[ROWS][COLS];
static rgb16_t fb0[ROWS][COLS];   // baseline kopie pro obnovení

// Ovladač TLC
static tlc5947_t tlc;

// Stav multiplexu
static volatile int cur_col = -1;

// --- Animace ---
typedef enum { ANIM_WIPE_IN = 0, ANIM_ROW_CLEAR = 1 } anim_state_t;
static volatile anim_state_t anim = ANIM_WIPE_IN;

static volatile int  max_lit_cols = 0;   // pro wipe-in
static volatile int  wipe_dir     = +1;  // (zde zůstává +1, používáme jen pro wipe-in)
static volatile uint8_t frame_cnt = 0;   // zpomalení kroků
#define Wipe_Slowdown_Frames  3          // každé 3 frame-ticky posuň hranici sloupců

static volatile int  row_to_clear = 0;   // pro mazání řádků
static volatile uint8_t clear_cnt = 0;
#define CLEAR_ROW_HOLD_FRAMES 5          // prodleva mezi řádky (5×20 ms = ~100 ms)

// ====== MAPOVÁNÍ KANÁLŮ TLC5947 ======
// R: 1, 4, 7, 10, 13, 16, 19, 22
// G: 0, 3, 6, 9, 12, 15, 18, 21
// B: 2, 5, 8, 11, 14, 17, 20, 23
const uint8_t MAP_R[ROWS] = {1, 4, 7, 10, 13, 16, 19, 22};    
const uint8_t MAP_G[ROWS] = {0, 3, 6, 9, 12, 15, 18, 21};   
const uint8_t MAP_B[ROWS] = {2, 5, 8, 11, 14, 17, 20, 23};   

static inline int ch_r(int row) { return MAP_R[row & 7]; }
static inline int ch_g(int row) { return MAP_G[row & 7]; }
static inline int ch_b(int row) { return MAP_B[row & 7]; }

// === Pomocné: GPIO 74HCT154 ===
static inline void col_disable_all(void) { gpio_set_level(HCT154_COL_EN, 1); }
static inline void col_enable_selected(void) { gpio_set_level(HCT154_COL_EN, 0); }
static inline void col_select(int col) {
    gpio_set_level(HCT154_ADDR0, (col >> 0) & 1);
    gpio_set_level(HCT154_ADDR1, (col >> 1) & 1);
    gpio_set_level(HCT154_ADDR2, (col >> 2) & 1);
    gpio_set_level(HCT154_ADDR3, (col >> 3) & 1);
}

// Naplní TLC hodnotami pro daný sloupec; 'lit'==false sloupec zhasne
static void load_column_into_tlc(int col, bool lit) {
    for (int r = 0; r < ROWS; ++r) {
        rgb16_t px = fb[r][col];
        // držíme 0..4095; horní bity odmaskujeme pro jistotu
        uint16_t rv = lit ? (px.r & 0x0FFF) : 0;
        uint16_t gv = lit ? (px.g & 0x0FFF) : 0;
        uint16_t bv = lit ? (px.b & 0x0FFF) : 0;
        tlc5947_set_ch(&tlc, ch_r(r), rv);
        tlc5947_set_ch(&tlc, ch_g(r), gv);
        tlc5947_set_ch(&tlc, ch_b(r), bv);
    }
}

// Periodický multiplex (každých COL_DWELL_US)
static void IRAM_ATTR scan_timer_cb(void *arg) {
    col_disable_all();           // během latche nic nesvítí
    cur_col = (cur_col + 1) % COLS;

    bool lit = true;
    // ve fázi WIPE_IN svítí jen prvních max_lit_cols sloupců
    if (anim == ANIM_WIPE_IN) lit = (cur_col < max_lit_cols);

    load_column_into_tlc(cur_col, lit);
    tlc5947_update(&tlc, true);  // BLANK-sync latch

    col_select(cur_col);
    col_enable_selected();
}

// „Wipe“ + „row clear“ režie – běží 50 Hz
static void IRAM_ATTR frame_timer_cb(void *arg) {
    switch (anim) {
        case ANIM_WIPE_IN:
            if (++frame_cnt >= Wipe_Slowdown_Frames) {
                frame_cnt = 0;
                if (max_lit_cols < COLS) max_lit_cols += wipe_dir; // +1
                if (max_lit_cols >= COLS) {
                    max_lit_cols = COLS;
                    // přechod na mazání řádků
                    anim = ANIM_ROW_CLEAR;
                    row_to_clear = 0;
                    clear_cnt = 0;
                }
            }
        break;

        case ANIM_ROW_CLEAR:
            if (++clear_cnt >= CLEAR_ROW_HOLD_FRAMES) {
                clear_cnt = 0;

                // vizuální pořadí ROW0..ROW7 → fyzické indexy fb[7]..fb[0]
                if (row_to_clear < ROWS) {
                    const int r = (ROWS - 1) - row_to_clear;  // mapuj ROW0→7, ROW1→6, ... ROW7→0
                    for (int c = 0; c < COLS; ++c) {
                        fb[r][c].r = 0;
                        fb[r][c].g = 0;
                        fb[r][c].b = 0;
                    }
                    row_to_clear++;
                }

                // po smazání všech řádků reset na začátek cyklu
                if (row_to_clear >= ROWS) {
                    memcpy(fb, fb0, sizeof(fb));  // obnova obsahu
                    anim = ANIM_WIPE_IN;
                    max_lit_cols = 0;
                    frame_cnt = 0;
                    // (volitelně) row_to_clear = 0;
                }
            }
        break;
    }
}

// Demo obsah: 12bit barvy (0..4095) – zároveň uložíme baseline do fb0
static void fb_init_content(void) {
    for (int c = 0; c < COLS; ++c) {
        if ((c / 4) == 0) {
            for (int r = 0; r < ROWS; ++r) { fb[r][c] = (rgb16_t){0x00FF, 0x0000, 0x0000}; }  //RED stripe
        } else if ((c / 4) == 1) {
            for (int r = 0; r < ROWS; ++r) { fb[r][c] = (rgb16_t){0x0000, 0x00FF, 0x0000}; }  //GREEN stripe
        } else if ((c / 4) == 2) {
            for (int r = 0; r < ROWS; ++r) { fb[r][c] = (rgb16_t){0x0000, 0x0000, 0x00FF}; }  //BLUE stripe
        } else {
            for (int r = 0; r < ROWS; ++r) { fb[r][c] = (rgb16_t){0x00FF, 0x00FF, 0x00FF}; }  //WHITE stripe
        }
    }
    // založ baseline kopii
    memcpy(fb0, fb, sizeof(fb0));
}

void app_main(void) {
    // GPIO 74HCT154
    gpio_config_t io = {
        .pin_bit_mask = (1ULL<<HCT154_ADDR0) | (1ULL<<HCT154_ADDR1) |
                        (1ULL<<HCT154_ADDR2) | (1ULL<<HCT154_ADDR3) |
                        (1ULL<<HCT154_COL_EN),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = 0, .pull_down_en = 0, .intr_type = GPIO_INTR_DISABLE
    };
    gpio_config(&io);
    col_disable_all();
    col_select(0);

    // TLC5947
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
    ESP_ERROR_CHECK(tlc5947_init(&tlc, &cfg));
    tlc5947_fill(&tlc, 0);
    tlc5947_update(&tlc, true);

    fb_init_content();

    // Timery
    const esp_timer_create_args_t scan_tmr_args  = { .callback = &scan_timer_cb,  .name = "scan"  };
    const esp_timer_create_args_t frame_tmr_args = { .callback = &frame_timer_cb, .name = "frame" };
    esp_timer_handle_t scan_tmr, frame_tmr;
    ESP_ERROR_CHECK(esp_timer_create(&scan_tmr_args,  &scan_tmr));
    ESP_ERROR_CHECK(esp_timer_create(&frame_tmr_args, &frame_tmr));
    ESP_ERROR_CHECK(esp_timer_start_periodic(scan_tmr,  COL_DWELL_US));
    ESP_ERROR_CHECK(esp_timer_start_periodic(frame_tmr, 1000000 / FRAME_RATE_HZ));

    while (1) vTaskDelay(pdMS_TO_TICKS(100));
}