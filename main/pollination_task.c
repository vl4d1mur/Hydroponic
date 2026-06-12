#include "pollination_task.h"
#include "system_state.h"
#include "notification_task.h"

#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "driver/gpio.h"
#include "driver/ledc.h"

static const char *TAG = "pollination";

// Конфигурация
#define FAN_GPIO              11

// Параметры импульсного режима
#define FAN_ON_DURATION_SEC   30      // Сколько секунд вентилятор работает
#define FAN_OFF_DURATION_SEC  600     // Пауза между импульсами (10 минут)
#define POLLINATION_CYCLES    6       // Сколько импульсов делать (общее время ~60 минут)

// Параметры PWM
#define FAN_PWM_CHANNEL       LEDC_CHANNEL_0
#define FAN_PWM_TIMER         LEDC_TIMER_0
#define FAN_PWM_MODE          LEDC_LOW_SPEED_MODE
#define FAN_PWM_DUTY_RES      LEDC_TIMER_8_BIT
#define FAN_PWM_FREQ_HZ       25000    // 25 кГц
#define FAN_PWM_DUTY_PERCENT  60       // 60% мощности

// Внутреннее состояние
static SemaphoreHandle_t s_trigger_sem = NULL;
static volatile bool s_stop_requested = false;
static volatile bool s_active = false;

// Управление вентилятором через PWM
static void init_fan_pwm(void) {
    // Настройка таймера
    ledc_timer_config_t timer_cfg = {
        .speed_mode = FAN_PWM_MODE,
        .timer_num = FAN_PWM_TIMER,
        .duty_resolution = FAN_PWM_DUTY_RES,
        .freq_hz = FAN_PWM_FREQ_HZ,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ledc_timer_config(&timer_cfg);

    // Настройка канала
    ledc_channel_config_t channel_cfg = {
        .speed_mode = FAN_PWM_MODE,
        .channel = FAN_PWM_CHANNEL,
        .timer_sel = FAN_PWM_TIMER,
        .intr_type = LEDC_INTR_DISABLE,
        .gpio_num = FAN_GPIO,
        .duty = 0,
        .hpoint = 0,
    };
    ledc_channel_config(&channel_cfg);

    ESP_LOGI(TAG, "Вентилятор PWM настроен: GPIO %d, частота %d Гц",
             FAN_GPIO, FAN_PWM_FREQ_HZ);
}

static void fan_set_duty(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    uint32_t duty = (percent * 255) / 100;
    ledc_set_duty(FAN_PWM_MODE, FAN_PWM_CHANNEL, duty);
    ledc_update_duty(FAN_PWM_MODE, FAN_PWM_CHANNEL);
}

static void fan_on(void) {
    fan_set_duty(FAN_PWM_DUTY_PERCENT);
    state_set_pollination_active(true);
}

static void fan_off(void) {
    fan_set_duty(0);
    state_set_pollination_active(false);
}

// Импульсный цикл опыления
static void execute_pollination_cycle(void) {
    s_active = true;
    s_stop_requested = false;

    notify_event("flowering_detected",
                 "Активирован цикл опыления (импульсный режим)");

    for (int cycle = 1; cycle <= POLLINATION_CYCLES; cycle++) {
        if (s_stop_requested) {
            notify_info("Опыление прервано (цикл %d/%d)",
                        cycle - 1, POLLINATION_CYCLES);
            break;
        }

        // Фаза ON
        notify_info("Опыление: импульс %d/%d (вентилятор ON, %d сек)",
                    cycle, POLLINATION_CYCLES, FAN_ON_DURATION_SEC);
        fan_on();

        // Ждём с проверкой стоп-флага каждую секунду
        for (int i = 0; i < FAN_ON_DURATION_SEC; i++) {
            if (s_stop_requested) break;
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        fan_off();

        if (s_stop_requested) break;
        if (cycle == POLLINATION_CYCLES) break;  // последний импульс

        // Фаза OFF (пауза между импульсами)
        notify_info("Опыление: пауза %d сек до следующего импульса",
                    FAN_OFF_DURATION_SEC);
        for (int i = 0; i < FAN_OFF_DURATION_SEC; i++) {
            if (s_stop_requested) break;
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
    }

    fan_off();
    s_active = false;
    notify_info("Цикл опыления завершён");
}

// Задача
static void pollination_task_func(void *pv) {
    init_fan_pwm();
    notify_info("Задача опыления запущена");

    while (1) {
        if (xSemaphoreTake(s_trigger_sem, portMAX_DELAY) == pdTRUE) {
            if (!s_active) {
                execute_pollination_cycle();
            } else {
                ESP_LOGW(TAG, "Запрос проигнорирован: цикл уже активен");
            }
        }
    }
}

// Публичный API
void pollination_task_start(void) {
    s_trigger_sem = xSemaphoreCreateBinary();
    if (s_trigger_sem == NULL) {
        ESP_LOGE(TAG, "Не удалось создать семафор");
        return;
    }

    xTaskCreatePinnedToCore(pollination_task_func, "pollination", 4096, NULL, 4, NULL, 1);
}

void pollination_request_start(void) {
    if (s_trigger_sem != NULL) {
        xSemaphoreGive(s_trigger_sem);
    }
}

void pollination_request_stop(void) {
    s_stop_requested = true;
}