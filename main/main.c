#include "buttons.h"
#include "display.h"
#include "esp_err.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "snake.h"

static const char* TAG = "main";

#define FRAME_TIME_MS 20

void app_main(void) {
    ESP_LOGI(TAG, "Starting Snake console");

    ESP_ERROR_CHECK(initDisplay());
    ESP_ERROR_CHECK(initButtons());
    initGame();

    TickType_t lastWake = xTaskGetTickCount();
    const TickType_t frameTicks = pdMS_TO_TICKS(FRAME_TIME_MS);

    // 50hz main loop
    while (1) {
        ButtonInput input;
        pollButtons(&input);
        updateGame(FRAME_TIME_MS, &input);

        vTaskDelayUntil(&lastWake, frameTicks);
    }
}
