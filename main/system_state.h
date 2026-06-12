#ifndef SYSTEM_STATE_H
#define SYSTEM_STATE_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#ifdef __cplusplus
extern "C" {
#endif


// Структура текущего состояния
typedef struct {
    // Показания датчиков
    float current_ph;             // Последнее измеренное значение pH
    int water_level_percent;      // Уровень раствора, %
    time_t last_sensor_update;    // Время последнего обновления

    // Состояния исполнителей
    bool light_on;                // Фитопанель включена
    bool dosing_active;           // Идёт процесс дозирования
    bool circulation_active;      // Циркуляционный насос работает
    bool pollination_active;      // Опыление активно

    // Модуль компьютерного зрения
    bool flowering_detected;      // Цветение подтверждено
    float last_cv_probability;    // Последняя вероятность от модели
    time_t last_cv_inference;     // Время последнего инференса

    // Счётчики и статистика
    uint32_t dosing_cycles_count; // Кол-во циклов дозирования за сессию
    uint32_t dosing_failures;     // Кол-во неуспешных циклов (после 5 попыток)
    bool dosing_blocked;          // Дозирование заблокировано (аварийная ситуация)

    // Связь
    bool blynk_connected;         // Подключение к Blynk Cloud
    bool wifi_connected;          // Подключение к Wi-Fi
} system_state_t;



void system_state_init(void);

// Чтение состояния
float state_get_current_ph(void);
int state_get_water_level(void);
bool state_get_light_on(void);
bool state_get_dosing_active(void);
bool state_get_circulation_active(void);
bool state_get_pollination_active(void);
bool state_get_flowering_detected(void);
float state_get_last_cv_probability(void);
uint32_t state_get_dosing_cycles_count(void);
uint32_t state_get_dosing_failures(void);
bool state_get_dosing_blocked(void);
bool state_get_blynk_connected(void);
bool state_get_wifi_connected(void);

// Получение всей структуры разом
void state_get_all(system_state_t *out);

// Запись состояния (потокобезопасно)
void state_set_current_ph(float value);
void state_set_water_level(int percent);
void state_set_light_on(bool value);
void state_set_dosing_active(bool value);
void state_set_circulation_active(bool value);
void state_set_pollination_active(bool value);
void state_set_flowering_detected(bool value);
void state_set_last_cv_probability(float value);
void state_set_dosing_blocked(bool value);
void state_set_blynk_connected(bool value);
void state_set_wifi_connected(bool value);

// Атомарные операции для счётчиков
void state_increment_dosing_cycles(void);
void state_increment_dosing_failures(void);

// Вывод текущего состояния в лог (для отладки)
void state_print_all(void);

#ifdef __cplusplus
}
#endif

#endif // SYSTEM_STATE_H