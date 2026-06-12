#ifndef BLYNK_MQTT_H
#define BLYNK_MQTT_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

// Тип коллбэка для входящих datastream-сообщений
// Вызывается, когда пользователь меняет значение в Blynk-приложении
// ds_name — имя datastream (например, "Target pH")
// value   — значение в виде строки
typedef void (*blynk_ds_callback_t)(const char *ds_name, const char *value);

// Тип коллбэка для смены статуса подключения
typedef void (*blynk_status_callback_t)(bool connected);

// Инициализация и запуск Blynk MQTT клиента
// Нужно вызывать после успешного подключения к Wi-Fi
void blynk_mqtt_init(blynk_ds_callback_t ds_cb, blynk_status_callback_t status_cb);

// Возвращает true, если соединение с Blynk Cloud установлено
bool blynk_mqtt_is_connected(void);

void blynk_mqtt_force_disconnect(void);

// Публикация значений в datastream
void blynk_publish_float(const char *ds_name, float value, int decimals);
void blynk_publish_int(const char *ds_name, int value);
void blynk_publish_string(const char *ds_name, const char *value);

// Отправка сообщения в журнал событий (Terminal-виджет на V4)
void blynk_log_event(const char *log_ds_name, const char *message);

#ifdef __cplusplus
}
#endif

void blynk_log_event_to_cloud(const char *event_code, const char *description);

#endif