#include "sensors_task.h"
#include "sensors_hal.h"
#include "config_manager.h"
#include "system_state.h"
#include "dosing_task.h"
#include "notification_task.h"

#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"

static const char *TAG = "sensors";

// Период опроса датчиков
#define SENSORS_POLL_INTERVAL_SEC  5

// Минимальный интервал между триггерами дозирования
#define DOSING_TRIGGER_COOLDOWN_SEC  30


// Задача
static void sensors_task_func(void *pv) {
    notify_info("Задача опроса датчиков запущена");

    uint32_t last_dosing_trigger_sec = 0;
    bool last_water_low = false;  // Чтобы не спамить событием
    int counter = 0;

    while (1) {
        // Чтение датчиков через HAL
        float ph = sensors_get_ph();
        int water = sensors_get_water_level();

        // Запись в общее состояние
        state_set_current_ph(ph);
        state_set_water_level(water);

        counter++;

        // Локальный лог
        ESP_LOGD(TAG, "#%d pH=%.2f water=%d%%", counter, ph, water);

        // Проверка уровня раствора
        int water_critical = config_get_water_level_critical();
        bool water_low_now = (water < water_critical);

        if (water_low_now && !last_water_low) {
            // Уровень только что упал ниже критического
            char msg[64];
            snprintf(msg, sizeof(msg), "Уровень: %d%% (порог %d%%)",
                     water, water_critical);
            notify_event("low_water", msg);
        }
        else if (!water_low_now && last_water_low) {
            // Уровень восстановился
            notify_info("Уровень раствора восстановлен: %d%%", water);
        }
        last_water_low = water_low_now;

        // Триггер дозирования при отклонении pH
        float target = config_get_target_ph();
        float tolerance = config_get_ph_tolerance();
        bool ph_out_of_range = (fabsf(ph - target) > tolerance);

        // Не триггерим, если:
        // - pH в норме
        // - уже идёт дозирование
        // - дозирование заблокировано
        // - уровень раствора критически низкий
        // - триггер уже был недавно (cooldown)
        uint32_t now_sec = (uint32_t)(xTaskGetTickCount() * portTICK_PERIOD_MS / 1000);
        bool cooldown_passed = (now_sec - last_dosing_trigger_sec) >= DOSING_TRIGGER_COOLDOWN_SEC;

        if (ph_out_of_range
            && !state_get_dosing_active()
            && !state_get_dosing_blocked()
            && !water_low_now
            && cooldown_passed)
        {
            ESP_LOGI(TAG, "Отклонение pH: %.2f vs %.2f ± %.2f → запрос дозирования",
                     ph, target, tolerance);
            dosing_request_cycle();
            last_dosing_trigger_sec = now_sec;
        }

        vTaskDelay(pdMS_TO_TICKS(SENSORS_POLL_INTERVAL_SEC * 1000));
    }
}

// Публичный API

void sensors_task_start(void) {
    xTaskCreate(sensors_task_func, "sensors", 4096, NULL, 5, NULL);
}