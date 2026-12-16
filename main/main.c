#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_err.h"
#include "esp_log.h"

#include "display.h"
#include "buttons.h"
#include "snake.h"

static const char *TAG = "main";

#define TICK_PERIOD_MS  20

void app_main(void) {
    ESP_LOGI(TAG, "Starting IMP Snake Console...");

    ESP_ERROR_CHECK(display_init());
    ESP_ERROR_CHECK(buttons_init());
    snake_init();

    TickType_t last_wake = xTaskGetTickCount();
    const TickType_t period_ticks = pdMS_TO_TICKS(TICK_PERIOD_MS);

    while (1) {
        button_events_t ev;
        buttons_poll(&ev);
        snake_tick(TICK_PERIOD_MS, &ev);

        vTaskDelayUntil(&last_wake, period_ticks);
    }
}
