#ifndef CONFIG_MANAGER_H
#define CONFIG_MANAGER_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Структура настроек системы
typedef struct {
    // Параметры pH
    float target_ph;          // Целевое значение pH (по умолчанию 6.0)
    float ph_tolerance;       // Допустимое отклонение pH (по умолчанию 0.2)
    float ph_cal_slope;       // Калибровочный коэффициент (наклон)
    float ph_cal_offset;      // Калибровочный коэффициент (смещение)

    // Параметры расходомеров (мл на 1 импульс)
    float flow_ml_per_pulse[3];  // [0] - pH Up, [1] - pH Down, [2] - удобрения

    // Параметры освещения
    int light_hours;          // Длительность освещения, ч (8-18, по умолчанию 14)

    // Параметры бака
    int tank_volume_ml;       // Объём бака в мл (по умолчанию 5000)
    int water_level_critical; // Критический уровень раствора, % (по умолчанию 20)

    // Режим работы
    bool debug_test_mode;     // Программная верификация (по умолчанию true)
} system_config_t;

// Инициализация модуля.
// При первом запуске записывает значения по умолчанию.
// При последующих запусках загружает сохранённые значения из NVS.
void config_manager_init(void);

// Чтение настроек
float config_get_target_ph(void);
float config_get_ph_tolerance(void);
float config_get_ph_cal_slope(void);
float config_get_ph_cal_offset(void);
float config_get_flow_ml_per_pulse(int channel);
int config_get_light_hours(void);
int config_get_tank_volume_ml(void);
int config_get_water_level_critical(void);
bool config_get_debug_test_mode(void);

// Получение всей структуры разом
void config_get_all(system_config_t *out);

// Запись настроек (потокобезопасно, с сохранением в NVS)
// Возвращают true, если значение принято и сохранено;
// false — если значение вне допустимого диапазона
bool config_set_target_ph(float value);
bool config_set_ph_tolerance(float value);
bool config_set_ph_cal_slope(float value);
bool config_set_ph_cal_offset(float value);
bool config_set_flow_ml_per_pulse(int channel, float value);
bool config_set_light_hours(int value);
bool config_set_tank_volume_ml(int value);
bool config_set_water_level_critical(int value);
bool config_set_debug_test_mode(bool value);

// Утилиты

// Сброс всех настроек к значениям по умолчанию (factory reset)
void config_reset_to_defaults(void);

// Вывод текущих настроек в лог (для отладки)
void config_print_all(void);

#ifdef __cplusplus
}
#endif

#endif 