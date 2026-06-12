#ifndef SENSORS_HAL_H
#define SENSORS_HAL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Каналы расходомеров (для удобства)
#define FLOW_CHANNEL_PH_UP    0
#define FLOW_CHANNEL_PH_DOWN  1
#define FLOW_CHANNEL_NUTRIENT 2
#define FLOW_CHANNEL_COUNT    3


// Инициализация HAL.
void sensors_hal_init(void);

// Чтение датчиков (унифицированный API)
// Возвращает значение либо с реального датчика, либо инъецированное
// в зависимости от config_get_debug_test_mode()
float sensors_get_ph(void);

// Получить уровень раствора в процентах (0-100)
int sensors_get_water_level(void);

// Получить количество импульсов расходомера для канала
uint32_t sensors_get_flow_pulses(int channel);

// Сбросить счётчик импульсов расходомера (вызывается перед началом дозирования)
void sensors_reset_flow_counter(int channel);


// Инъекция значений (для debug-режима)
void sensors_inject_ph(float value);
void sensors_inject_water_level(int percent);
void sensors_inject_flow_pulse(int channel); // Имитирует один импульс расходомера
void sensors_inject_flow_pulses_batch(int channel, uint32_t count); // Имитирует множество импульсов


#ifdef __cplusplus
}
#endif

#endif