#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#define PIN_SW1 22
#define PIN_SW2 21
#define PIN_SW3 26
#define PIN_SW4 4

// sw1 pause/start, sw2 menu, sw3 left, sw4 right
#define PIN_BTN_PAUSE PIN_SW1
#define PIN_BTN_MENU PIN_SW2
#define PIN_BTN_LEFT PIN_SW3
#define PIN_BTN_RIGHT PIN_SW4

typedef enum {
    BTN_PAUSE = 0,
    BTN_MENU,
    BTN_LEFT,
    BTN_RIGHT,
    BTN_COUNT
} ButtonId;

typedef struct {
    uint8_t justPressed;
    uint8_t isHeld;
} ButtonInput;

#define BTN_MASK(id) ((uint8_t)(1u << (id)))

esp_err_t initButtons(void);
void pollButtons(ButtonInput* input);
