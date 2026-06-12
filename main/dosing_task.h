#ifndef DOSING_TASK_H
#define DOSING_TASK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Запуск задачи дозирования.
void dosing_task_start(void);

// Внешнее управление

// Запросить запуск цикла дозирования.
void dosing_request_cycle(void);

// Сбросить аварийную блокировку дозирования
// (после исчерпания 5 попыток дозирование блокируется до явного сброса)
void dosing_reset_block(void);

#ifdef __cplusplus
}
#endif

#endif // DOSING_TASK_H