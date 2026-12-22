#include "buttons.h"

#include <string.h>

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char* TAG = "buttons";

#define DEBOUNCE_TIME_US 25000LL

static const int buttonPins[BTN_COUNT] = {
    [BTN_PAUSE] = PIN_BTN_PAUSE,
    [BTN_MENU] = PIN_BTN_MENU,
    [BTN_LEFT] = PIN_BTN_LEFT,
    [BTN_RIGHT] = PIN_BTN_RIGHT,
};

static const char* buttonLabels[BTN_COUNT] = {
    [BTN_PAUSE] = "PAUSE(SW1)",
    [BTN_MENU] = "MENU(SW2)",
    [BTN_LEFT] = "LEFT(SW3)",
    [BTN_RIGHT] = "RIGHT(SW4)",
};

typedef struct {
    bool rawPressed;
    bool debouncedPressed;
    int64_t lastEdgeUs;
} ButtonState;

static ButtonState btnStates[BTN_COUNT];

esp_err_t initButtons(void) {
    memset(btnStates, 0, sizeof(btnStates));

    uint64_t pinMask = 0;
    for (int i = 0; i < BTN_COUNT; i++) {
        pinMask |= (1ULL << buttonPins[i]);
    }

    gpio_config_t io = {.pin_bit_mask = pinMask,
                        .mode = GPIO_MODE_INPUT,
                        .pull_up_en = GPIO_PULLUP_ENABLE,
                        .pull_down_en = GPIO_PULLDOWN_DISABLE,
                        .intr_type = GPIO_INTR_DISABLE};
    return gpio_config(&io);
}

// read buttons with 25ms debounce
void pollButtons(ButtonInput* input) {
    memset(input, 0, sizeof(*input));
    int64_t nowUs = esp_timer_get_time();

    for (int i = 0; i < BTN_COUNT; i++) {
        bool raw = (gpio_get_level(buttonPins[i]) == 0);
        ButtonState* st = &btnStates[i];

        if (raw != st->rawPressed) {
            st->rawPressed = raw;
            st->lastEdgeUs = nowUs;
        }

        if ((nowUs - st->lastEdgeUs) >= DEBOUNCE_TIME_US &&
            st->debouncedPressed != raw) {
            st->debouncedPressed = raw;
            if (raw) {
                input->justPressed |= BTN_MASK(i);
                ESP_LOGI(TAG, "%s pressed", buttonLabels[i]);
            }
        }

        if (st->debouncedPressed) {
            input->isHeld |= BTN_MASK(i);
        }
    }
}
