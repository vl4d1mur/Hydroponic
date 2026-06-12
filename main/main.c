#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <math.h>

#include "dosing_task.h"
#include "lighting_task.h"
#include "notification_task.h"
#include "sensors_task.h"
#include "cv_task.h"
#include "pollination_task.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"
#include "esp_system.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "nvs_flash.h"
#include "esp_netif.h"

#include "secrets.h"
#include "blynk_mqtt.h"
#include "config_manager.h"
#include "system_state.h"
#include "sensors_hal.h"

static const char *TAG = "main";

static EventGroupHandle_t s_wifi_event_group;
extern void blynk_mqtt_force_disconnect(void);
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static int s_retry_num = 0;
#define MAX_RETRY 10

#define TELEMETRY_INTERVAL_SEC  15

// Wi-Fi (без изменений)
static void wifi_event_handler(void *arg, esp_event_base_t event_base,
                                int32_t event_id, void *event_data) {
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        esp_wifi_connect();
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
    state_set_wifi_connected(false);
    if (s_retry_num < MAX_RETRY) {
        esp_wifi_connect();
        s_retry_num++;
    } else {
        ESP_LOGE(TAG, "Wi-Fi: превышено число попыток, перезагрузка через 5 сек...");
        vTaskDelay(pdMS_TO_TICKS(5000));
        esp_restart();
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        ESP_LOGI(TAG, "Получен IP: " IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        state_set_wifi_connected(true);
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_init_sta(void) {
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    wifi_config_t wifi_config = {
        .sta = {
            .ssid = WIFI_SSID,
            .password = WIFI_PASSWORD,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
        },
    };
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &wifi_config));
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "Подключение к Wi-Fi: %s...", WIFI_SSID);
}

// Blynk callbacks с роутингом
static void on_ds_received(const char *ds_name, const char *value) {
    ESP_LOGI(TAG, "[Blynk] %s = %s", ds_name, value);

    if (strcmp(ds_name, "Target pH") == 0) {
        float ph = strtof(value, NULL);
        if (config_set_target_ph(ph)) {
            notify_info("Целевой pH: %.2f", ph);
        }
    }
    else if (strcmp(ds_name, "Light Hours") == 0) {
        int hours = atoi(value);
        if (config_set_light_hours(hours)) {
            notify_info("Длительность освещения: %d ч", hours);
        }
    }
    else if (strcmp(ds_name, "Debug Mode") == 0) {
        bool debug = (atoi(value) != 0);
        config_set_debug_test_mode(debug);
        notify_info("Debug mode: %s", debug ? "ON" : "OFF");
    }
    else if (strcmp(ds_name, "Inject pH") == 0) {
        float ph = strtof(value, NULL);
        sensors_inject_ph(ph);
        notify_info("[INJECT] pH = %.2f", ph);
    }
    else if (strcmp(ds_name, "Inject Water Level") == 0) {
        int level = atoi(value);
        sensors_inject_water_level(level);
        notify_info("[INJECT] water_level = %d%%", level);
    }
    else if (strcmp(ds_name, "Flow Pulse pH Up") == 0) {
        if (atoi(value) != 0) {
            sensors_inject_flow_pulse(FLOW_CHANNEL_PH_UP);
            notify_info("[INJECT] flow pulse pH Up");
        }
    }
    else if (strcmp(ds_name, "Flow Pulse pH Down") == 0) {
        if (atoi(value) != 0) {
            sensors_inject_flow_pulse(FLOW_CHANNEL_PH_DOWN);
            notify_info("[INJECT] flow pulse pH Down");
        }
    }
    else if (strcmp(ds_name, "Flow Pulse Nutrients") == 0) {
        if (atoi(value) != 0) {
            sensors_inject_flow_pulse(FLOW_CHANNEL_NUTRIENT);
            notify_info("[INJECT] flow pulse Nutrients");
        }
    }
    else if (strcmp(ds_name, "Bulk Flow pH Up") == 0) {
        uint32_t count = (uint32_t)strtoul(value, NULL, 10);
        if (count > 0) {
            sensors_inject_flow_pulses_batch(FLOW_CHANNEL_PH_UP, count);
            notify_info("[INJECT] +%lu pulses pH Up", (unsigned long)count);
        }
    }
    else if (strcmp(ds_name, "Bulk Flow pH Down") == 0) {
        uint32_t count = (uint32_t)strtoul(value, NULL, 10);
        if (count > 0) {
            sensors_inject_flow_pulses_batch(FLOW_CHANNEL_PH_DOWN, count);
            notify_info("[INJECT] +%lu pulses pH Down", (unsigned long)count);
        }
    }
    else if (strcmp(ds_name, "Bulk Flow Nutrients") == 0) {
        uint32_t count = (uint32_t)strtoul(value, NULL, 10);
        if (count > 0) {
            sensors_inject_flow_pulses_batch(FLOW_CHANNEL_NUTRIENT, count);
            notify_info("[INJECT] +%lu pulses Nutrients", (unsigned long)count);
        }
    }
    else if (strcmp(ds_name, "Reset Dosing Block") == 0) {
        if (atoi(value) != 0) {
            dosing_reset_block();
        }
    }
    else if (strcmp(ds_name, "Run CV Test") == 0) {
        if (atoi(value) != 0) {
            cv_request_test_run();
        }
    }
    else if (strcmp(ds_name, "Force Pollination") == 0) {
        if (atoi(value) != 0) {
            notify_info("Принудительный запуск опыления");
            pollination_request_start();
        }
    }
    else if (strcmp(ds_name, "Stop Pollination") == 0) {
        if (atoi(value) != 0) {
            notify_info("Запрос остановки опыления");
            pollination_request_stop();
        }
    }
}

static void on_blynk_status_change(bool connected) {
    state_set_blynk_connected(connected);
    if (connected) {
        ESP_LOGI(TAG, "Blynk Cloud: ONLINE");
    } else {
        ESP_LOGW(TAG, "Blynk Cloud: OFFLINE");
    }
}

// Опрос датчиков
static void telemetry_task(void *pv) {
    int counter = 0;

    while (1) {
        if (state_get_blynk_connected()) {
            // Читаем из state (уже обновлённого sensors_task)
            float ph = state_get_current_ph();
            int water = state_get_water_level();

            // Публикуем в Blynk
            blynk_publish_float("Current pH", ph, 2);
            blynk_publish_int("Water Level", water);

            counter++;
            ESP_LOGI(TAG, "Telemetry #%d: pH=%.2f water=%d%% heap=%lu",
                     counter, ph, water,
                     (unsigned long)esp_get_free_heap_size());

            // Полное состояние раз в минуту
            if (counter % 4 == 0) {
                state_print_all();
            }
        }

        vTaskDelay(pdMS_TO_TICKS(TELEMETRY_INTERVAL_SEC * 1000));
    }
}

// Main
void app_main(void) {
    ESP_LOGI(TAG, "=== Hydroponics Firmware ===");
    ESP_LOGI(TAG, "Версия ESP-IDF: %s", esp_get_idf_version());

    esp_log_level_set("wifi", ESP_LOG_WARN);
    esp_log_level_set("wifi_init", ESP_LOG_WARN);

    // NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    // State
    system_state_init();

    // Config
    config_manager_init();

    // HAL — требует config_manager (читает debug_mode и калибровки)
    sensors_hal_init();

    // Wi-Fi
    wifi_init_sta();
    EventBits_t bits = xEventGroupWaitBits(
        s_wifi_event_group,
        WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
        pdFALSE, pdFALSE, portMAX_DELAY);

    if (!(bits & WIFI_CONNECTED_BIT)) {
        ESP_LOGE(TAG, "Не удалось подключиться к Wi-Fi");
        return;
    }

    // Blynk MQTT
    blynk_mqtt_init(on_ds_received, on_blynk_status_change);
    // Notification task
    notification_task_start();

    // Запуск Sensor task
    sensors_task_start();
    // Запуск Lighting task
    lighting_task_start();
    
    // Запуск Dosing task
    dosing_task_start();

    // Pollination
    pollination_task_start();

    // CV
    cv_task_start();

    // Телеметрия
    xTaskCreatePinnedToCore(telemetry_task, "telemetry", 4096, NULL, 5, NULL, 1);

    ESP_LOGI(TAG, "Инициализация завершена");
}