#include "blynk_mqtt.h"
#include "secrets.h"

#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "esp_crt_bundle.h"
#include "esp_event.h"
#include "esp_system.h"
#include "esp_app_desc.h"
#include "mqtt_client.h"
#include "freertos/semphr.h"

static const char *TAG = "blynk_mqtt";

static esp_mqtt_client_handle_t s_client = NULL;
static blynk_ds_callback_t s_ds_cb = NULL;
static blynk_status_callback_t s_status_cb = NULL;
static bool s_connected = false;
static SemaphoreHandle_t s_connected_mutex = NULL;

static void set_connected(bool val) {
    if (s_connected_mutex) xSemaphoreTake(s_connected_mutex, portMAX_DELAY);
    s_connected = val;
    if (s_connected_mutex) xSemaphoreGive(s_connected_mutex);
}

// Внутренние функции

// Отправка info/mcu сообщения о прошивке (требование Blynk Cloud)
static void send_info_message(void) {
    const esp_app_desc_t *app_desc = esp_app_get_description();
    char info[256];
    snprintf(info, sizeof(info),
        "{\"tmpl\":\"%s\",\"ver\":\"%s\",\"build\":\"%s\",\"type\":\"%s\",\"rxbuff\":1024}",
        BLYNK_TEMPLATE_ID,
        app_desc->version,
        app_desc->date,
        BLYNK_TEMPLATE_ID);

    esp_mqtt_client_publish(s_client, "info/mcu", info, 0, 0, 0);
    ESP_LOGI(TAG, "Sent info/mcu: %s", info);
}

// Обработка входящего сообщения от Blynk
static void handle_incoming_message(const char *topic, int topic_len,
                                     const char *data, int data_len) {
    // Проверяем, что это datastream-сообщение
    const char *prefix = "downlink/ds/";
    size_t prefix_len = strlen(prefix);

    if (topic_len <= (int)prefix_len || strncmp(topic, prefix, prefix_len) != 0) {
        // Просто логируем
        ESP_LOGD(TAG, "Other downlink: %.*s = %.*s", topic_len, topic, data_len, data);
        return;
    }

    // Извлекаем имя datastream и значение
    char ds_name[64] = {0};
    char value[128] = {0};

    int name_len = topic_len - prefix_len;
    if (name_len >= (int)sizeof(ds_name)) name_len = sizeof(ds_name) - 1;
    memcpy(ds_name, topic + prefix_len, name_len);

    int val_len = data_len;
    if (val_len >= (int)sizeof(value)) val_len = sizeof(value) - 1;
    memcpy(value, data, val_len);

    ESP_LOGI(TAG, "DS update: %s = %s", ds_name, value);

    // Вызываем пользовательский коллбэк
    if (s_ds_cb) {
        s_ds_cb(ds_name, value);
    }
}

// Обработчик событий MQTT
static void mqtt_event_handler(void *handler_args, esp_event_base_t base,
                               int32_t event_id, void *event_data) {
    esp_mqtt_event_handle_t event = event_data;

    switch ((esp_mqtt_event_id_t)event_id) {
    case MQTT_EVENT_CONNECTED:
        ESP_LOGI(TAG, "Подключено к Blynk Cloud: %s:%d", BLYNK_SERVER, BLYNK_PORT);
        set_connected(true);
        // Подписываемся на все входящие сообщения
        esp_mqtt_client_subscribe(s_client, "downlink/#", 0);
        // Отправляем info-сообщение
        send_info_message();
        // Сообщаем приложению
        if (s_status_cb) s_status_cb(true);
        break;

    case MQTT_EVENT_DISCONNECTED:
        ESP_LOGW(TAG, "Отключение от Blynk Cloud");
        set_connected(false);
        if (s_status_cb) s_status_cb(false);
        break;

    case MQTT_EVENT_SUBSCRIBED:
        ESP_LOGI(TAG, "Подписка установлена (msg_id=%d)", event->msg_id);
        break;

    case MQTT_EVENT_DATA:
        handle_incoming_message(event->topic, event->topic_len,
                                event->data, event->data_len);
        break;

    case MQTT_EVENT_ERROR:
        ESP_LOGE(TAG, "MQTT error");
        if (event->error_handle->error_type == MQTT_ERROR_TYPE_TCP_TRANSPORT) {
            ESP_LOGE(TAG, "  Last errno string (%s)",
                strerror(event->error_handle->esp_transport_sock_errno));
        }
        break;

    default:
        break;
    }
}

// Uptime (попытка сделать нормальное mqtt соединение без разрывов)
static void mqtt_ping_task(void *pv) {
    vTaskDelay(pdMS_TO_TICKS(10000)); // ждём первичного подключения

    while (1) {
        if (s_client && blynk_mqtt_is_connected()) {
            uint32_t uptime_sec = xTaskGetTickCount() * portTICK_PERIOD_MS / 1000;
            char buf[16];
            snprintf(buf, sizeof(buf), "%lu", (unsigned long)uptime_sec);
            esp_mqtt_client_publish(s_client, "ds/Uptime", buf, 0, 0, 0);
            ESP_LOGD(TAG, "Uptime ping: %s сек", buf);
        }
        vTaskDelay(pdMS_TO_TICKS(30000));
    }
}

// Публичный API
void blynk_mqtt_init(blynk_ds_callback_t ds_cb, blynk_status_callback_t status_cb) {
    s_ds_cb = ds_cb;
    s_status_cb = status_cb;

    s_connected_mutex = xSemaphoreCreateMutex();
    // URI вида mqtts://device:TOKEN@ny3.blynk.cloud:8883
    char uri[256];
    snprintf(uri, sizeof(uri), "mqtts://%s:%d", BLYNK_SERVER, BLYNK_PORT);

    esp_mqtt_client_config_t mqtt_cfg = {
        .broker.address.uri = uri,
        .credentials.username = "device",
        .credentials.authentication.password = BLYNK_AUTH_TOKEN,
        .credentials.client_id = "",  // Пустой ClientID разрешён Blynk
        .session.keepalive = 45,
        .network.timeout_ms = 10000,
        .network.reconnect_timeout_ms = 5000, 
        .broker.verification.crt_bundle_attach = esp_crt_bundle_attach,  // встроенные CA
    };

    s_client = esp_mqtt_client_init(&mqtt_cfg);
    if (!s_client) {
        ESP_LOGE(TAG, "Не удалось создать MQTT клиент");
        return;
    }

    esp_mqtt_client_register_event(s_client, ESP_EVENT_ANY_ID,
                                    mqtt_event_handler, NULL);
    esp_mqtt_client_start(s_client);
    xTaskCreate(mqtt_ping_task, "mqtt_ping", 2048, NULL, 3, NULL);
    ESP_LOGI(TAG, "MQTT клиент запущен, подключение к %s", uri);
}

bool blynk_mqtt_is_connected(void) {
    if (!s_connected_mutex) return false;
    xSemaphoreTake(s_connected_mutex, portMAX_DELAY);
    bool val = s_connected;
    xSemaphoreGive(s_connected_mutex);
    return val;
}

// Публикация во временный буфер и отправка в Blynk
static void publish_to_ds(const char *ds_name, const char *value) {
    if (!s_connected || !s_client) {
        return;
    }

    char topic[128];
    snprintf(topic, sizeof(topic), "ds/%s", ds_name);
    esp_mqtt_client_publish(s_client, topic, value, 0, 0, 0);
}

void blynk_publish_float(const char *ds_name, float value, int decimals) {
    char value_str[32];
    snprintf(value_str, sizeof(value_str), "%.*f", decimals, value);
    publish_to_ds(ds_name, value_str);
}

void blynk_publish_int(const char *ds_name, int value) {
    char value_str[16];
    snprintf(value_str, sizeof(value_str), "%d", value);
    publish_to_ds(ds_name, value_str);
}

void blynk_publish_string(const char *ds_name, const char *value) {
    publish_to_ds(ds_name, value);
}

void blynk_log_event(const char *log_ds_name, const char *message) {
    publish_to_ds(log_ds_name, message);
}

void blynk_log_event_to_cloud(const char *event_code, const char *description) {
    if (!s_connected || !s_client) {
        return;
    }

    char topic[128];
    snprintf(topic, sizeof(topic), "event/%s", event_code);

    const char *payload = (description != NULL) ? description : "";
    esp_mqtt_client_publish(s_client, topic, payload, 0, 0, 0);

    ESP_LOGI(TAG, "Event отправлено: %s = %s", event_code, payload);
}

void blynk_mqtt_force_disconnect(void) {
    set_connected(false);
    ESP_LOGW(TAG, "Соединение принудительно сброшено (Wi-Fi lost)");
}