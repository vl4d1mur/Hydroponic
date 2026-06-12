#include "config_manager.h"

#include <string.h>
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *TAG = "config";
static const char *NVS_NAMESPACE = "hydroponics";

// структура настроек в RAM
static system_config_t s_config;
static SemaphoreHandle_t s_mutex = NULL;

// Значения по умолчанию

static const system_config_t DEFAULTS = {
    .target_ph = 6.0f,
    .ph_tolerance = 0.2f,
    .ph_cal_slope = 1.0f,
    .ph_cal_offset = 0.0f,
    .flow_ml_per_pulse = {0.5f, 0.5f, 0.5f},
    .light_hours = 14,
    .tank_volume_ml = 5000,
    .water_level_critical = 20,
    .debug_test_mode = true,
};

// Внутренние функции NVS

// Запись blob в NVS (NVS не поддерживает float, храним как blob)
static esp_err_t nvs_set_float(nvs_handle_t handle, const char *key, float value) {
    return nvs_set_blob(handle, key, &value, sizeof(float));
}

static esp_err_t nvs_get_float(nvs_handle_t handle, const char *key, float *value) {
    size_t size = sizeof(float);
    return nvs_get_blob(handle, key, value, &size);
}

// Загрузка одного значения с подстановкой default при отсутствии
static void load_or_default_float(nvs_handle_t handle, const char *key,
                                   float *target, float default_value) {
    if (nvs_get_float(handle, key, target) != ESP_OK) {
        *target = default_value;
    }
}

static void load_or_default_int(nvs_handle_t handle, const char *key,
                                 int32_t *target, int32_t default_value) {
    if (nvs_get_i32(handle, key, target) != ESP_OK) {
        *target = default_value;
    }
}

static void load_or_default_u8(nvs_handle_t handle, const char *key,
                                uint8_t *target, uint8_t default_value) {
    if (nvs_get_u8(handle, key, target) != ESP_OK) {
        *target = default_value;
    }
}

// Загрузка и сохранение

// Загрузка всех настроек из NVS в RAM
static void load_from_nvs(void) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READONLY, &handle);

    if (err != ESP_OK) {
        // Namespace ещё не создан — default
        ESP_LOGW(TAG, "NVS namespace не найден, применяются значения по умолчанию");
        memcpy(&s_config, &DEFAULTS, sizeof(system_config_t));
        return;
    }

    // pH параметры
    load_or_default_float(handle, "target_ph", &s_config.target_ph, DEFAULTS.target_ph);
    load_or_default_float(handle, "ph_tol", &s_config.ph_tolerance, DEFAULTS.ph_tolerance);
    load_or_default_float(handle, "ph_slope", &s_config.ph_cal_slope, DEFAULTS.ph_cal_slope);
    load_or_default_float(handle, "ph_offset", &s_config.ph_cal_offset, DEFAULTS.ph_cal_offset);

    // Расходомеры
    load_or_default_float(handle, "flow_0", &s_config.flow_ml_per_pulse[0], DEFAULTS.flow_ml_per_pulse[0]);
    load_or_default_float(handle, "flow_1", &s_config.flow_ml_per_pulse[1], DEFAULTS.flow_ml_per_pulse[1]);
    load_or_default_float(handle, "flow_2", &s_config.flow_ml_per_pulse[2], DEFAULTS.flow_ml_per_pulse[2]);

    int32_t tmp;
    load_or_default_int(handle, "light_h", &tmp, DEFAULTS.light_hours);
    s_config.light_hours = tmp;

    load_or_default_int(handle, "tank_ml", &tmp, DEFAULTS.tank_volume_ml);
    s_config.tank_volume_ml = tmp;

    load_or_default_int(handle, "water_crit", &tmp, DEFAULTS.water_level_critical);
    s_config.water_level_critical = tmp;

    // Режим debug
    uint8_t debug_u8;
    load_or_default_u8(handle, "debug_mode", &debug_u8, DEFAULTS.debug_test_mode ? 1 : 0);
    s_config.debug_test_mode = (debug_u8 != 0);

    nvs_close(handle);
}

// Запись одного значения в NVS
static esp_err_t save_float_to_nvs(const char *key, float value) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_float(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}

static esp_err_t save_int_to_nvs(const char *key, int32_t value) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_i32(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}

static esp_err_t save_u8_to_nvs(const char *key, uint8_t value) {
    nvs_handle_t handle;
    esp_err_t err = nvs_open(NVS_NAMESPACE, NVS_READWRITE, &handle);
    if (err != ESP_OK) return err;

    err = nvs_set_u8(handle, key, value);
    if (err == ESP_OK) err = nvs_commit(handle);

    nvs_close(handle);
    return err;
}

// Lifecycle

void config_manager_init(void) {
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
    }

    load_from_nvs();
    config_print_all();
}

// Геттеры (через мьютекс)

#define LOCK()   xSemaphoreTake(s_mutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_mutex)

float config_get_target_ph(void) {
    LOCK();
    float v = s_config.target_ph;
    UNLOCK();
    return v;
}

float config_get_ph_tolerance(void) {
    LOCK();
    float v = s_config.ph_tolerance;
    UNLOCK();
    return v;
}

float config_get_ph_cal_slope(void) {
    LOCK();
    float v = s_config.ph_cal_slope;
    UNLOCK();
    return v;
}

float config_get_ph_cal_offset(void) {
    LOCK();
    float v = s_config.ph_cal_offset;
    UNLOCK();
    return v;
}

float config_get_flow_ml_per_pulse(int channel) {
    if (channel < 0 || channel >= 3) return 0.0f;
    LOCK();
    float v = s_config.flow_ml_per_pulse[channel];
    UNLOCK();
    return v;
}

int config_get_light_hours(void) {
    LOCK();
    int v = s_config.light_hours;
    UNLOCK();
    return v;
}

int config_get_tank_volume_ml(void) {
    LOCK();
    int v = s_config.tank_volume_ml;
    UNLOCK();
    return v;
}

int config_get_water_level_critical(void) {
    LOCK();
    int v = s_config.water_level_critical;
    UNLOCK();
    return v;
}

bool config_get_debug_test_mode(void) {
    LOCK();
    bool v = s_config.debug_test_mode;
    UNLOCK();
    return v;
}

void config_get_all(system_config_t *out) {
    if (!out) return;
    LOCK();
    memcpy(out, &s_config, sizeof(system_config_t));
    UNLOCK();
}

// Сеттеры (с валидацией и записью в NVS)

bool config_set_target_ph(float value) {
    if (value < 4.0f || value > 9.0f) {
        ESP_LOGW(TAG, "target_ph %.2f вне диапазона [4.0, 9.0]", value);
        return false;
    }
    LOCK();
    s_config.target_ph = value;
    UNLOCK();
    save_float_to_nvs("target_ph", value);
    ESP_LOGI(TAG, "target_ph установлено: %.2f", value);
    return true;
}

bool config_set_ph_tolerance(float value) {
    if (value < 0.05f || value > 1.0f) {
        ESP_LOGW(TAG, "ph_tolerance %.2f вне диапазона [0.05, 1.0]", value);
        return false;
    }
    LOCK();
    s_config.ph_tolerance = value;
    UNLOCK();
    save_float_to_nvs("ph_tol", value);
    ESP_LOGI(TAG, "ph_tolerance установлено: %.2f", value);
    return true;
}

bool config_set_ph_cal_slope(float value) {
    if (value < 0.1f || value > 10.0f) return false;
    LOCK();
    s_config.ph_cal_slope = value;
    UNLOCK();
    save_float_to_nvs("ph_slope", value);
    return true;
}

bool config_set_ph_cal_offset(float value) {
    if (value < -10.0f || value > 10.0f) return false;
    LOCK();
    s_config.ph_cal_offset = value;
    UNLOCK();
    save_float_to_nvs("ph_offset", value);
    return true;
}

bool config_set_flow_ml_per_pulse(int channel, float value) {
    if (channel < 0 || channel >= 3) return false;
    if (value < 0.01f || value > 100.0f) return false;
    LOCK();
    s_config.flow_ml_per_pulse[channel] = value;
    UNLOCK();
    char key[16];
    snprintf(key, sizeof(key), "flow_%d", channel);
    save_float_to_nvs(key, value);
    return true;
}

bool config_set_light_hours(int value) {
    if (value < 1 || value > 24) {
        ESP_LOGW(TAG, "light_hours %d вне диапазона [1, 24]", value);
        return false;
    }
    LOCK();
    s_config.light_hours = value;
    UNLOCK();
    save_int_to_nvs("light_h", value);
    ESP_LOGI(TAG, "light_hours установлено: %d ч", value);
    return true;
}

bool config_set_tank_volume_ml(int value) {
    if (value < 100 || value > 100000) return false;
    LOCK();
    s_config.tank_volume_ml = value;
    UNLOCK();
    save_int_to_nvs("tank_ml", value);
    return true;
}

bool config_set_water_level_critical(int value) {
    if (value < 0 || value > 100) return false;
    LOCK();
    s_config.water_level_critical = value;
    UNLOCK();
    save_int_to_nvs("water_crit", value);
    return true;
}

bool config_set_debug_test_mode(bool value) {
    LOCK();
    s_config.debug_test_mode = value;
    UNLOCK();
    save_u8_to_nvs("debug_mode", value ? 1 : 0);
    ESP_LOGI(TAG, "debug_test_mode установлено: %s", value ? "ON" : "OFF");
    return true;
}

// Утилиты


void config_reset_to_defaults(void) {
    LOCK();
    memcpy(&s_config, &DEFAULTS, sizeof(system_config_t));
    UNLOCK();

    // Записываем все значения обратно в NVS
    save_float_to_nvs("target_ph", DEFAULTS.target_ph);
    save_float_to_nvs("ph_tol", DEFAULTS.ph_tolerance);
    save_float_to_nvs("ph_slope", DEFAULTS.ph_cal_slope);
    save_float_to_nvs("ph_offset", DEFAULTS.ph_cal_offset);
    save_float_to_nvs("flow_0", DEFAULTS.flow_ml_per_pulse[0]);
    save_float_to_nvs("flow_1", DEFAULTS.flow_ml_per_pulse[1]);
    save_float_to_nvs("flow_2", DEFAULTS.flow_ml_per_pulse[2]);
    save_int_to_nvs("light_h", DEFAULTS.light_hours);
    save_int_to_nvs("tank_ml", DEFAULTS.tank_volume_ml);
    save_int_to_nvs("water_crit", DEFAULTS.water_level_critical);
    save_u8_to_nvs("debug_mode", DEFAULTS.debug_test_mode ? 1 : 0);

    ESP_LOGI(TAG, "Настройки сброшены к значениям по умолчанию");
}

void config_print_all(void) {
    system_config_t cfg;
    config_get_all(&cfg);

    ESP_LOGI(TAG, "=== Текущие настройки системы ===");
    ESP_LOGI(TAG, "  target_ph        = %.2f", cfg.target_ph);
    ESP_LOGI(TAG, "  ph_tolerance     = %.2f", cfg.ph_tolerance);
    ESP_LOGI(TAG, "  ph_cal_slope     = %.3f", cfg.ph_cal_slope);
    ESP_LOGI(TAG, "  ph_cal_offset    = %.3f", cfg.ph_cal_offset);
    ESP_LOGI(TAG, "  flow_ml_per_pulse = [%.3f, %.3f, %.3f]",
             cfg.flow_ml_per_pulse[0], cfg.flow_ml_per_pulse[1], cfg.flow_ml_per_pulse[2]);
    ESP_LOGI(TAG, "  light_hours      = %d", cfg.light_hours);
    ESP_LOGI(TAG, "  tank_volume_ml   = %d", cfg.tank_volume_ml);
    ESP_LOGI(TAG, "  water_critical   = %d%%", cfg.water_level_critical);
    ESP_LOGI(TAG, "  debug_test_mode  = %s", cfg.debug_test_mode ? "ON" : "OFF");
    ESP_LOGI(TAG, "==================================");
}