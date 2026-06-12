#ifndef NOTIFICATION_TASK_H
#define NOTIFICATION_TASK_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

// Уровни важности
typedef enum {
    NOTIFY_DEBUG = 0,    // Отладочная информация (только в журнал, низкий приоритет)
    NOTIFY_INFO,         // Штатное событие (в журнал)
    NOTIFY_WARNING,      // Предупреждение (в журнал + visible)
    NOTIFY_CRITICAL,     // Авария (в журнал + push-уведомление)
} notify_level_t;

// Запуск модуля. Создаёт очередь и задачу обработки.
void notification_task_start(void);


// Отправка уведомлений
void notify(notify_level_t level, const char *format, ...);
void notify_debug(const char *format, ...);
void notify_info(const char *format, ...);
void notify_warning(const char *format, ...);
void notify_critical(const char *format, ...);

// Blynk эвенты
void notify_event(const char *event_code, const char *description);

#ifdef __cplusplus
}
#endif

#endif