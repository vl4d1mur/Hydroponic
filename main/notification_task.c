#include "notification_task.h"
#include "blynk_mqtt.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "esp_log.h"

static const char *TAG = "notify";

// Конфигурация
#define QUEUE_SIZE        20      // Максимум сообщений в очереди
#define MESSAGE_MAX_LEN   128     // Максимальная длина одного сообщения
#define LOG_DS_NAME       "Event Log"  // Datastream для журнала событий

// Сообщение в очереди
typedef struct {
    notify_level_t level;
    char text[MESSAGE_MAX_LEN];
} notify_message_t;

static QueueHandle_t s_queue = NULL;

// Форматирование префиксов по уровню важности
static const char *level_prefix(notify_level_t level) {
    switch (level) {
        case NOTIFY_DEBUG:    return "[DBG]";
        case NOTIFY_INFO:     return "[INFO]";
        case NOTIFY_WARNING:  return "[WARN]";
        case NOTIFY_CRITICAL: return "[CRIT]";
        default:              return "[?]";
    }
}

// Получить текущее время в формате HH:MM:SS
static void get_time_string(char *buf, size_t buf_size) {
    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);
    strftime(buf, buf_size, "%H:%M:%S", &timeinfo);
}

// Задача обработки очереди
static void notification_task_func(void *pv) {
    notify_message_t msg;

    ESP_LOGI(TAG, "Задача уведомлений запущена (очередь: %d)", QUEUE_SIZE);

    while (1) {
        // Блокирующее ожидание сообщения из очереди
        if (xQueueReceive(s_queue, &msg, portMAX_DELAY) == pdTRUE) {
            // Форматируем итоговое сообщение: HH:MM:SS [LEVEL] текст
            char time_buf[16];
            get_time_string(time_buf, sizeof(time_buf));

            char final_msg[MESSAGE_MAX_LEN + 32];
            snprintf(final_msg, sizeof(final_msg), "%s %s %s",
                     time_buf, level_prefix(msg.level), msg.text);

            // Логируем локально (всегда, даже если нет связи)
            switch (msg.level) {
                case NOTIFY_DEBUG:    ESP_LOGD(TAG, "%s", msg.text); break;
                case NOTIFY_INFO:     ESP_LOGI(TAG, "%s", msg.text); break;
                case NOTIFY_WARNING:  ESP_LOGW(TAG, "%s", msg.text); break;
                case NOTIFY_CRITICAL: ESP_LOGE(TAG, "%s", msg.text); break;
            }

            // Отправляем в Blynk Terminal только если есть подключение
            // (если нет — сообщение всё равно осталось в локальном логе)
            if (blynk_mqtt_is_connected()) {
                if (msg.level >= NOTIFY_INFO) {
                    blynk_log_event(LOG_DS_NAME, final_msg);
                }
                // Critical — дополнительно отправляем как Blynk event
                if (msg.level == NOTIFY_CRITICAL) {
                    // Используем низкоуровневый MQTT-publish для отправки события
                }
            }
        }
    }
}

// Публичный API
void notification_task_start(void) {
    if (s_queue != NULL) {
        ESP_LOGW(TAG, "Уже запущено");
        return;
    }

    s_queue = xQueueCreate(QUEUE_SIZE, sizeof(notify_message_t));
    if (s_queue == NULL) {
        ESP_LOGE(TAG, "Не удалось создать очередь");
        return;
    }

    xTaskCreate(notification_task_func, "notify", 4096, NULL, 4, NULL);
}

// Внутренняя функция: помещение сообщения в очередь
static void enqueue_message(notify_level_t level, const char *text) {
    if (s_queue == NULL) {
        // Модуль не инициализирован
        ESP_LOGW(TAG, "(not init) %s", text);
        return;
    }

    notify_message_t msg;
    msg.level = level;
    strncpy(msg.text, text, sizeof(msg.text) - 1);
    msg.text[sizeof(msg.text) - 1] = '\0';

    // Неблокирующая отправка с таймаутом 0
    // Если очередь полна — сообщение отбрасывается
    if (xQueueSend(s_queue, &msg, 0) != pdTRUE) {
        ESP_LOGW(TAG, "Очередь переполнена, сообщение отброшено: %s", text);
    }
}

void notify(notify_level_t level, const char *format, ...) {
    char buf[MESSAGE_MAX_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);

    enqueue_message(level, buf);
}

void notify_debug(const char *format, ...) {
    char buf[MESSAGE_MAX_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    enqueue_message(NOTIFY_DEBUG, buf);
}

void notify_info(const char *format, ...) {
    char buf[MESSAGE_MAX_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    enqueue_message(NOTIFY_INFO, buf);
}

void notify_warning(const char *format, ...) {
    char buf[MESSAGE_MAX_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    enqueue_message(NOTIFY_WARNING, buf);
}

void notify_critical(const char *format, ...) {
    char buf[MESSAGE_MAX_LEN];
    va_list args;
    va_start(args, format);
    vsnprintf(buf, sizeof(buf), format, args);
    va_end(args);
    enqueue_message(NOTIFY_CRITICAL, buf);
}

void notify_event(const char *event_code, const char *description) {
    // Сразу шлём в Blynk Cloud как event
    if (blynk_mqtt_is_connected()) {
        blynk_log_event_to_cloud(event_code, description);
    }

    // Также пишем в обычный журнал
    char buf[MESSAGE_MAX_LEN];
    snprintf(buf, sizeof(buf), "[EVENT:%s] %s", event_code, description);
    enqueue_message(NOTIFY_WARNING, buf);
}