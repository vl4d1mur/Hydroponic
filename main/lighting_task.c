#include "lighting_task.h"
#include "config_manager.h"
#include "system_state.h"
#include "blynk_mqtt.h"
#include "notification_task.h"

#include <stdio.h>
#include <time.h>
#include <sys/time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_sntp.h"
#include "driver/gpio.h"

static const char *TAG = "light";

// Конфигурация
#define LIGHT_GPIO          10           // GPIO фитопанели
#define CHECK_INTERVAL_SEC  60           // Период проверки расписания
#define TIMEZONE_OFFSET_HOURS 5          // UTC+5 (Екатеринбург)

// Внутренние функции
// Синхронизация времени с NTP
static void sync_time_with_ntp(void) {
    ESP_LOGI(TAG, "Запуск синхронизации времени по NTP...");

    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_setservername(1, "time.google.com");
    esp_sntp_init();

    // Ждём успешной синхронизации до 30 секунд
    int retry = 0;
    const int max_retry = 30;
    while (esp_sntp_get_sync_status() == SNTP_SYNC_STATUS_RESET && retry < max_retry) {
        ESP_LOGI(TAG, "Ожидание NTP... (%d/%d)", retry, max_retry);
        vTaskDelay(pdMS_TO_TICKS(1000));
        retry++;
    }

    if (retry >= max_retry) {
        ESP_LOGW(TAG, "NTP не синхронизировано, расписание освещения будет неточным");
        return;
    }

    // Устанавливаем часовой пояс
    char tz[16];
    snprintf(tz, sizeof(tz), "UTC-%d", TIMEZONE_OFFSET_HOURS);
    setenv("TZ", tz, 1);
    tzset();

    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &timeinfo);
    ESP_LOGI(TAG, "Время синхронизировано: %s (UTC+%d)", buf, TIMEZONE_OFFSET_HOURS);
}

// Определяет, должна ли фитопанель сейчас быть включена
// Возвращает true, если текущее время попадает в активный интервал
static bool should_light_be_on(int light_hours) {
    if (light_hours <= 0) return false;
    if (light_hours >= 24) return true;

    time_t now;
    struct tm timeinfo;
    time(&now);
    localtime_r(&now, &timeinfo);

    int current_hour = timeinfo.tm_hour;
    int current_min = timeinfo.tm_min;

    // Центрируем активный интервал на полдень (12:00)
    // light_hours=14: 05:00 - 19:00
    // light_hours=10: 07:00 - 17:00
    int half = light_hours / 2;
    int start_hour = 12 - half;
    int end_hour = 12 + half + (light_hours % 2); // нечётные часы — дополнительно после полудня

    // Текущее время в минутах от полуночи
    int now_minutes = current_hour * 60 + current_min;
    int start_minutes = start_hour * 60;
    int end_minutes = end_hour * 60;

    return (now_minutes >= start_minutes && now_minutes < end_minutes);
}

// Управление GPIO фитопанели
static void set_light_gpio(bool on) {
    gpio_set_level(LIGHT_GPIO, on ? 1 : 0);
}

// Инициализация GPIO для фитопанели
static void init_light_gpio(void) {
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = (1ULL << LIGHT_GPIO),
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .pull_up_en = GPIO_PULLUP_DISABLE,
    };
    gpio_config(&io_conf);
    set_light_gpio(false);  // По умолчанию выключено
    ESP_LOGI(TAG, "Фитопанель: GPIO %d, инициализирована (выключена)", LIGHT_GPIO);
}

// Задача
static void lighting_task_func(void *pv) {
    ESP_LOGI(TAG, "Задача управления освещением запущена");

    // Синхронизация времени по NTP
    sync_time_with_ntp();

    // Инициализация GPIO
    init_light_gpio();

    bool last_state = false;  // Текущее состояние фитопанели
    bool first_iteration = true;

    while (1) {
        int light_hours = config_get_light_hours();
        bool should_be_on = should_light_be_on(light_hours);

        // Изменение состояния — переключаем GPIO и логируем
        if (should_be_on != last_state || first_iteration) {
            set_light_gpio(should_be_on);
            state_set_light_on(should_be_on);

            // Определяем активный интервал для информативного сообщения
            int half = light_hours / 2;
            int start_h = 12 - half;
            int end_h = 12 + half + (light_hours % 2);

            char log_msg[96];
            notify_info("Фитопанель %s (расписание: %02d:00-%02d:00, %d ч/сут)",
            should_be_on ? "ON" : "OFF",
            start_h, end_h, light_hours);

            ESP_LOGI(TAG, "Фитопанель %s (расписание %02d:00-%02d:00, длительность %d ч)",
                     should_be_on ? "ВКЛЮЧЕНА" : "ВЫКЛЮЧЕНА",
                     start_h, end_h, light_hours);

            last_state = should_be_on;
            first_iteration = false;
        }

        vTaskDelay(pdMS_TO_TICKS(CHECK_INTERVAL_SEC * 1000));
    }
}

// Публичный API
void lighting_task_start(void) {
    xTaskCreate(lighting_task_func, "lighting", 4096, NULL, 3, NULL);
}