#include "system_state.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "state";

static system_state_t s_state = {0};
static SemaphoreHandle_t s_mutex = NULL;

#define LOCK()   xSemaphoreTake(s_mutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_mutex)

// =====================================
// Lifecycle
// =====================================

void system_state_init(void) {
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
    }
    memset(&s_state, 0, sizeof(system_state_t));
    ESP_LOGI(TAG, "Состояние системы инициализировано");
}

// =====================================
// Геттеры
// =====================================

float state_get_current_ph(void) {
    LOCK();
    float v = s_state.current_ph;
    UNLOCK();
    return v;
}

int state_get_water_level(void) {
    LOCK();
    int v = s_state.water_level_percent;
    UNLOCK();
    return v;
}

bool state_get_light_on(void) {
    LOCK();
    bool v = s_state.light_on;
    UNLOCK();
    return v;
}

bool state_get_dosing_active(void) {
    LOCK();
    bool v = s_state.dosing_active;
    UNLOCK();
    return v;
}

bool state_get_circulation_active(void) {
    LOCK();
    bool v = s_state.circulation_active;
    UNLOCK();
    return v;
}

bool state_get_pollination_active(void) {
    LOCK();
    bool v = s_state.pollination_active;
    UNLOCK();
    return v;
}

bool state_get_flowering_detected(void) {
    LOCK();
    bool v = s_state.flowering_detected;
    UNLOCK();
    return v;
}

float state_get_last_cv_probability(void) {
    LOCK();
    float v = s_state.last_cv_probability;
    UNLOCK();
    return v;
}

uint32_t state_get_dosing_cycles_count(void) {
    LOCK();
    uint32_t v = s_state.dosing_cycles_count;
    UNLOCK();
    return v;
}

uint32_t state_get_dosing_failures(void) {
    LOCK();
    uint32_t v = s_state.dosing_failures;
    UNLOCK();
    return v;
}

bool state_get_dosing_blocked(void) {
    LOCK();
    bool v = s_state.dosing_blocked;
    UNLOCK();
    return v;
}

bool state_get_blynk_connected(void) {
    LOCK();
    bool v = s_state.blynk_connected;
    UNLOCK();
    return v;
}

bool state_get_wifi_connected(void) {
    LOCK();
    bool v = s_state.wifi_connected;
    UNLOCK();
    return v;
}

void state_get_all(system_state_t *out) {
    if (!out) return;
    LOCK();
    memcpy(out, &s_state, sizeof(system_state_t));
    UNLOCK();
}

// =====================================
// Сеттеры
// =====================================

void state_set_current_ph(float value) {
    LOCK();
    s_state.current_ph = value;
    s_state.last_sensor_update = time(NULL);
    UNLOCK();
}

void state_set_water_level(int percent) {
    LOCK();
    s_state.water_level_percent = percent;
    s_state.last_sensor_update = time(NULL);
    UNLOCK();
}

void state_set_light_on(bool value) {
    LOCK();
    s_state.light_on = value;
    UNLOCK();
}

void state_set_dosing_active(bool value) {
    LOCK();
    s_state.dosing_active = value;
    UNLOCK();
}

void state_set_circulation_active(bool value) {
    LOCK();
    s_state.circulation_active = value;
    UNLOCK();
}

void state_set_pollination_active(bool value) {
    LOCK();
    s_state.pollination_active = value;
    UNLOCK();
}

void state_set_flowering_detected(bool value) {
    LOCK();
    s_state.flowering_detected = value;
    UNLOCK();
}

void state_set_last_cv_probability(float value) {
    LOCK();
    s_state.last_cv_probability = value;
    s_state.last_cv_inference = time(NULL);
    UNLOCK();
}

void state_set_dosing_blocked(bool value) {
    LOCK();
    s_state.dosing_blocked = value;
    UNLOCK();
}

void state_set_blynk_connected(bool value) {
    LOCK();
    s_state.blynk_connected = value;
    UNLOCK();
}

void state_set_wifi_connected(bool value) {
    LOCK();
    s_state.wifi_connected = value;
    UNLOCK();
}

void state_increment_dosing_cycles(void) {
    LOCK();
    s_state.dosing_cycles_count++;
    UNLOCK();
}

void state_increment_dosing_failures(void) {
    LOCK();
    s_state.dosing_failures++;
    UNLOCK();
}

// =====================================
// Утилиты
// =====================================

void state_print_all(void) {
    system_state_t s;
    state_get_all(&s);

    ESP_LOGI(TAG, "=== Текущее состояние системы ===");
    ESP_LOGI(TAG, "  current_ph        = %.2f", s.current_ph);
    ESP_LOGI(TAG, "  water_level       = %d%%", s.water_level_percent);
    ESP_LOGI(TAG, "  light_on          = %s", s.light_on ? "ON" : "OFF");
    ESP_LOGI(TAG, "  dosing_active     = %s", s.dosing_active ? "YES" : "NO");
    ESP_LOGI(TAG, "  circulation       = %s", s.circulation_active ? "ON" : "OFF");
    ESP_LOGI(TAG, "  pollination       = %s", s.pollination_active ? "ON" : "OFF");
    ESP_LOGI(TAG, "  flowering         = %s (p=%.3f)",
             s.flowering_detected ? "DETECTED" : "no",
             s.last_cv_probability);
    ESP_LOGI(TAG, "  dosing_cycles     = %lu (failures: %lu)",
             (unsigned long)s.dosing_cycles_count,
             (unsigned long)s.dosing_failures);
    ESP_LOGI(TAG, "  dosing_blocked    = %s", s.dosing_blocked ? "YES" : "NO");
    ESP_LOGI(TAG, "  blynk_connected   = %s", s.blynk_connected ? "YES" : "NO");
    ESP_LOGI(TAG, "  wifi_connected    = %s", s.wifi_connected ? "YES" : "NO");
    ESP_LOGI(TAG, "==================================");
}