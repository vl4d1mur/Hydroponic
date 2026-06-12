#ifndef CV_TASK_H
#define CV_TASK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Запуск задачи компьютерного зрения.
void cv_task_start(void);

// Внешнее управление 
// Запросить однократный тестовый прогон встроенных изображений.
// Используется через debug Virtual Pin V17 (Run CV Test).
void cv_request_test_run(void);

#ifdef __cplusplus
}
#endif

#endif