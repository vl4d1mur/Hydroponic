#ifndef POLLINATION_TASK_H
#define POLLINATION_TASK_H

#ifdef __cplusplus
extern "C" {
#endif

// Запуск задачи опыления.
void pollination_task_start(void);

// Запрос активации опыления (вызывается из cv_task при подтверждении цветения).
// Если задача уже выполняется - запрос игнорируется.
void pollination_request_start(void);

// Принудительная остановка цикла опыления.
void pollination_request_stop(void);

#ifdef __cplusplus
}
#endif

#endif