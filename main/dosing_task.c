#include "dosing_task.h"
#include "config_manager.h"
#include "system_state.h"
#include "sensors_hal.h"
#include "notification_task.h"

#include <stdio.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "driver/gpio.h"

static const char *TAG = "dosing";

// Конфигурация GPIO
#define PUMP_PH_UP_GPIO        6   // Насос подачи раствора для повышения pH
#define PUMP_PH_DOWN_GPIO      7   // Насос подачи раствора для понижения pH
#define PUMP_NUTRIENTS_GPIO    8   // Насос подачи удобрений (пока не используется)
#define PUMP_CIRCULATION_GPIO  9   // Циркуляционный насос

// Параметры алгоритма
#define MAX_RETRY_ATTEMPTS    5      // Максимум попыток коррекции
#define DOSING_COEFFICIENT    0.7f   // Подаём 70% от расчётной дозы
#define CIRCULATION_TIME_SEC  120    // Время циркуляции и стабилизации (2 минуты)
#define PUMP_TIMEOUT_SEC      30     // Защитный таймаут на одну подачу (не дольше 30 сек)
#define POLL_INTERVAL_MS      100    // Период опроса счётчика расходомера

// Внутреннее состояние
static SemaphoreHandle_t s_trigger_sem = NULL;  // Семафор для пробуждения задачи

// Управление насосами
typedef enum {
    DIRECTION_UP,    // Повысить pH (подать pH Up раствор)
    DIRECTION_DOWN,  // Понизить pH (подать pH Down раствор)
} dose_direction_t;

static void pump_set(int gpio, bool on) {
    gpio_set_level(gpio, on ? 1 : 0);
}

static int pump_gpio_for_direction(dose_direction_t dir) {
    return (dir == DIRECTION_UP) ? PUMP_PH_UP_GPIO : PUMP_PH_DOWN_GPIO;
}

static int flow_channel_for_direction(dose_direction_t dir) {
    return (dir == DIRECTION_UP) ? FLOW_CHANNEL_PH_UP : FLOW_CHANNEL_PH_DOWN;
}

static const char *direction_name(dose_direction_t dir) {
    return (dir == DIRECTION_UP) ? "pH Up" : "pH Down";
}

// Инициализация GPIO насосов
static void init_pump_gpio(void) {
    uint64_t pin_mask = (1ULL << PUMP_PH_UP_GPIO) |
                        (1ULL << PUMP_PH_DOWN_GPIO) |
                        (1ULL << PUMP_NUTRIENTS_GPIO) |
                        (1ULL << PUMP_CIRCULATION_GPIO);

    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = pin_mask,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&io_conf);

    // Выключаем все насосы при старте
    pump_set(PUMP_PH_UP_GPIO, false);
    pump_set(PUMP_PH_DOWN_GPIO, false);
    pump_set(PUMP_NUTRIENTS_GPIO, false);
    pump_set(PUMP_CIRCULATION_GPIO, false);

    ESP_LOGI(TAG, "Насосы инициализированы (GPIO %d, %d, %d, %d)",
             PUMP_PH_UP_GPIO, PUMP_PH_DOWN_GPIO,
             PUMP_NUTRIENTS_GPIO, PUMP_CIRCULATION_GPIO);
}

// Подача дозы с контролем по расходомеру
// Возвращает true, если подано нужное количество мл.
// Возвращает false при таймауте (защита от неисправности насоса/расходомера).
static bool perform_dosing(dose_direction_t dir, float target_ml) {
    int gpio = pump_gpio_for_direction(dir);
    int flow_ch = flow_channel_for_direction(dir);
    float ml_per_pulse = config_get_flow_ml_per_pulse(flow_ch);

    if (ml_per_pulse <= 0.0f) {
        notify_warning("Калибровка расходомера канала %d некорректна", flow_ch);
        return false;
    }

    // Сколько импульсов нужно набрать
    uint32_t target_pulses = (uint32_t)(target_ml / ml_per_pulse + 0.5f);

    notify_info("Дозирование %s: цель %.2f мл (~%lu имп.)",
                direction_name(dir), target_ml, (unsigned long)target_pulses);

    // Сбрасываем счётчик и включаем насос
    sensors_reset_flow_counter(flow_ch);
    state_set_dosing_active(true);
    pump_set(gpio, true);

    // Опрашиваем счётчик
    const int max_iterations = (PUMP_TIMEOUT_SEC * 1000) / POLL_INTERVAL_MS;
    int iteration = 0;
    uint32_t pulses = 0;

    while (iteration < max_iterations) {
        vTaskDelay(pdMS_TO_TICKS(POLL_INTERVAL_MS));
        pulses = sensors_get_flow_pulses(flow_ch);

        if (pulses >= target_pulses) {
            break;
        }
        iteration++;
    }

    // Выключаем насос
    pump_set(gpio, false);
    state_set_dosing_active(false);

    float actual_ml = pulses * ml_per_pulse;

    if (iteration >= max_iterations) {
        notify_warning("Таймаут подачи %s: %.2f мл из %.2f (имп.: %lu)",
                       direction_name(dir), actual_ml, target_ml,
                       (unsigned long)pulses);
        return false;
    }

    notify_info("Подано %.2f мл %s (имп.: %lu)",
                actual_ml, direction_name(dir), (unsigned long)pulses);
    return true;
}

// Циркуляция и стабилизация
static void perform_circulation(int seconds) {
    notify_info("Циркуляция %d сек для стабилизации...", seconds);

    state_set_circulation_active(true);
    pump_set(PUMP_CIRCULATION_GPIO, true);

    vTaskDelay(pdMS_TO_TICKS(seconds * 1000));

    pump_set(PUMP_CIRCULATION_GPIO, false);
    state_set_circulation_active(false);
}

// Расчёт объёма дозы
//
// Базовая формула:
//   doza_ml = tank_volume_ml * (delta / 14) * DOSING_COEFFICIENT
//
// Где:
//   delta — модуль отклонения pH от цели
//   14 — полный диапазон шкалы pH (0..14)
//   DOSING_COEFFICIENT — 0.7, чтобы не перерегулировать
//
// Эта формула — рабочее эмпирическое приближение.
// Реальный объём зависит от буферных свойств раствора.

static float calculate_dose_ml(float ph_current, float ph_target) {
    float delta = fabsf(ph_current - ph_target);
    int tank_ml = config_get_tank_volume_ml();

    float dose = (float)tank_ml * (delta / 14.0f) * DOSING_COEFFICIENT;

    // Ограничиваем
    if (dose < 0.5f) dose = 0.5f;       // Минимум 0.5 мл (одна капля)
    if (dose > 50.0f) dose = 50.0f;     // Максимум 50 мл за раз (защита)

    return dose;
}

// Основной цикл коррекции
static void execute_correction_cycle(void) {
    // Проверка блокировки
    if (state_get_dosing_blocked()) {
        notify_warning("Дозирование заблокировано (аварийное состояние)");
        return;
    }

    state_increment_dosing_cycles();

    // Начальное измерение
    float ph = sensors_get_ph();
    float target = config_get_target_ph();
    float tolerance = config_get_ph_tolerance();

    notify_info("Старт коррекции: pH=%.2f, цель=%.2f ± %.2f",
                ph, target, tolerance);

    // Проверка отклонения (Activity-диаграмма, первый ромб)
    if (fabsf(ph - target) <= tolerance) {
        notify_info("pH в норме, коррекция не требуется");
        return;
    }

    // Цикл попыток с защитой от зацикливания
    int attempts = 0;
    while (attempts < MAX_RETRY_ATTEMPTS) {
        attempts++;
        ph = sensors_get_ph();

        // Проверка нормы перед попыткой
        if (fabsf(ph - target) <= tolerance) {
            notify_info("pH в норме (попытка %d/%d)", attempts, MAX_RETRY_ATTEMPTS);
            return;
        }

        // Определение направления коррекции
        dose_direction_t dir = (ph > target) ? DIRECTION_DOWN : DIRECTION_UP;

        // Расчёт дозы (70% от отклонения)
        float dose_ml = calculate_dose_ml(ph, target);

        notify_info("Попытка %d/%d: pH=%.2f, направление %s, доза %.2f мл",
                    attempts, MAX_RETRY_ATTEMPTS, ph,
                    direction_name(dir), dose_ml);

        // Подача дозы с обратной связью
        bool ok = perform_dosing(dir, dose_ml);
        if (!ok) {
            notify_warning("Подача не завершена, прекращение цикла");
            break;
        }

        // Циркуляция и стабилизация
        perform_circulation(CIRCULATION_TIME_SEC);

        // Контрольное измерение в начале следующей итерации цикла
    }

    // Финальная проверка
    ph = sensors_get_ph();
    if (fabsf(ph - target) <= tolerance) {
        notify_info("Коррекция успешна (попыток: %d, итог pH=%.2f)", attempts, ph);
    } else {
        // 8. Авария: исчерпан лимит попыток
        state_increment_dosing_failures();
        state_set_dosing_blocked(true);

        char detail[96];
        snprintf(detail, sizeof(detail),
                 "Целевой pH %.2f не достигнут за %d попыток (текущий: %.2f)",
                 target, MAX_RETRY_ATTEMPTS, ph);
        notify_event("dosing_failed", detail);
    }
}

// Задача
static void dosing_task_func(void *pv) {
    init_pump_gpio();
    notify_info("Задача дозирования запущена");

    while (1) {
        // Спим до получения сигнала о необходимости коррекции
        if (xSemaphoreTake(s_trigger_sem, portMAX_DELAY) == pdTRUE) {
            execute_correction_cycle();
        }
    }
}

// Публичный API
void dosing_task_start(void) {
    s_trigger_sem = xSemaphoreCreateBinary();
    if (s_trigger_sem == NULL) {
        ESP_LOGE(TAG, "Не удалось создать семафор");
        return;
    }

    xTaskCreate(dosing_task_func, "dosing", 6144, NULL, 3, NULL);
}

void dosing_request_cycle(void) {
    if (s_trigger_sem != NULL) {
        xSemaphoreGive(s_trigger_sem);
    }
}

void dosing_reset_block(void) {
    state_set_dosing_blocked(false);
    notify_info("Аварийная блокировка дозирования сброшена");
}