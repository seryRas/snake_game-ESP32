#include "buttons.h"

#include "driver/gpio.h"
#include "esp_timer.h"
#include "esp_log.h"

#include <string.h>

static const char *TAG = "buttons";

#define DEBOUNCE_US     25000LL

static const int s_btn_gpio[BTN_COUNT] = {
    [BTN_PAUSE] = BTN_GPIO_PAUSE,
    [BTN_MENU]  = BTN_GPIO_MENU,
    [BTN_LEFT]  = BTN_GPIO_LEFT,
    [BTN_RIGHT] = BTN_GPIO_RIGHT,
};

static const char *s_btn_name[BTN_COUNT] = {
    [BTN_PAUSE] = "PAUSE(SW1)",
    [BTN_MENU]  = "MENU(SW2)",
    [BTN_LEFT]  = "LEFT(SW3)",
    [BTN_RIGHT] = "RIGHT(SW4)",
};

typedef struct {
    bool raw_state;
    bool stable_state;
    int64_t last_change_us;
} btn_state_t;

static btn_state_t s_state[BTN_COUNT];

esp_err_t buttons_init(void) {
    memset(s_state, 0, sizeof(s_state));

    uint64_t mask = 0;
    for (int i = 0; i < BTN_COUNT; ++i) {
        mask |= (1ULL << s_btn_gpio[i]);
    }

    gpio_config_t io = {
        .pin_bit_mask = mask,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE
    };
    return gpio_config(&io);
}

void buttons_poll(button_events_t *out) {
    memset(out, 0, sizeof(*out));

    const int64_t now = esp_timer_get_time();

    for (int i = 0; i < BTN_COUNT; ++i) {

        bool raw = (gpio_get_level(s_btn_gpio[i]) == 0);
        btn_state_t *st = &s_state[i];

        if (raw != st->raw_state) {
            st->raw_state = raw;
            st->last_change_us = now;
        }

        if ((now - st->last_change_us) >= DEBOUNCE_US && st->stable_state != raw) {
            st->stable_state = raw;
            if (raw) {
                out->pressed_mask |= BTN_BIT(i);
                ESP_LOGI(TAG, "Pressed %s (GPIO%d)", s_btn_name[i], s_btn_gpio[i]);
            }
        }

        if (st->stable_state) {
            out->held_mask |= BTN_BIT(i);
        }
    }
}
