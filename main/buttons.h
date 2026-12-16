#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define BTN_PIN_SW1     22
#define BTN_PIN_SW2     21
#define BTN_PIN_SW3     26
#define BTN_PIN_SW4     4

#define BTN_GPIO_PAUSE  BTN_PIN_SW1
#define BTN_GPIO_MENU   BTN_PIN_SW2
#define BTN_GPIO_LEFT   BTN_PIN_SW3
#define BTN_GPIO_RIGHT  BTN_PIN_SW4

typedef enum {
    BTN_PAUSE = 0,
    BTN_MENU,
    BTN_LEFT,
    BTN_RIGHT,
    BTN_COUNT
} button_id_t;

typedef struct {
    uint8_t pressed_mask;
    uint8_t held_mask;
} button_events_t;

#define BTN_BIT(id) ((uint8_t)(1u << (id)))

esp_err_t buttons_init(void);

void buttons_poll(button_events_t *out);

#ifdef __cplusplus
}
#endif
