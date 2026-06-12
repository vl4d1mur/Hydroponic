#include "sensors_hal.h"
#include "config_manager.h"

#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gpio.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_adc/adc_cali.h"
#include "esp_adc/adc_cali_scheme.h"

static const char *TAG = "hal";

#define PH_ADC_GPIO         1   // ADC канал для pH
#define WATER_LEVEL_GPIO    2   // ADC канал для уровня

// GPIO для расходомеров (с прерываниями)
static const gpio_num_t FLOW_GPIOS[FLOW_CHANNEL_COUNT] = {3, 4, 5};

// ADC handles

static adc_oneshot_unit_handle_t s_adc_handle = NULL;
static adc_cali_handle_t s_adc_cali_handle = NULL;
static bool s_adc_calibrated = false;

#define ADC_UNIT       ADC_UNIT_1
#define ADC_ATTEN      ADC_ATTEN_DB_12
#define ADC_BITWIDTH   ADC_BITWIDTH_12

// Каналы ADC для GPIO1 и GPIO2 на ESP32-S3 (ADC1_CH0 и ADC1_CH1)
#define PH_ADC_CHANNEL          ADC_CHANNEL_0  // GPIO1
#define WATER_LEVEL_ADC_CHANNEL ADC_CHANNEL_1  // GPIO2

// Состояние для инъекции (debug)

typedef struct {
    float ph;
    int water_level;
    volatile uint32_t flow_pulses[FLOW_CHANNEL_COUNT];
} injected_state_t;

static injected_state_t s_injected = {
    .ph = 6.0f,
    .water_level = 75,
    .flow_pulses = {0, 0, 0},
};

static SemaphoreHandle_t s_mutex = NULL;

#define LOCK()   xSemaphoreTake(s_mutex, portMAX_DELAY)
#define UNLOCK() xSemaphoreGive(s_mutex)

// =====================================
// ISR для расходомеров
// =====================================

static volatile uint32_t s_real_flow_pulses[FLOW_CHANNEL_COUNT] = {0, 0, 0};

static void IRAM_ATTR flow_isr_handler(void *arg) {
    int channel = (int)arg;
    if (channel >= 0 && channel < FLOW_CHANNEL_COUNT) {
        s_real_flow_pulses[channel]++;
    }
}

// =====================================
// Инициализация
// =====================================

static void init_adc(void) {
    // Создаём unit
    adc_oneshot_unit_init_cfg_t init_cfg = {
        .unit_id = ADC_UNIT,
    };
    esp_err_t err = adc_oneshot_new_unit(&init_cfg, &s_adc_handle);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "Ошибка инициализации ADC: %d", err);
        return;
    }

    // Конфигурируем каналы
    adc_oneshot_chan_cfg_t chan_cfg = {
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH,
    };
    adc_oneshot_config_channel(s_adc_handle, PH_ADC_CHANNEL, &chan_cfg);
    adc_oneshot_config_channel(s_adc_handle, WATER_LEVEL_ADC_CHANNEL, &chan_cfg);

    // Калибровка (если поддерживается)
    adc_cali_curve_fitting_config_t cali_cfg = {
        .unit_id = ADC_UNIT,
        .atten = ADC_ATTEN,
        .bitwidth = ADC_BITWIDTH,
    };
    if (adc_cali_create_scheme_curve_fitting(&cali_cfg, &s_adc_cali_handle) == ESP_OK) {
        s_adc_calibrated = true;
        ESP_LOGI(TAG, "ADC калибровка: curve fitting");
    } else {
        ESP_LOGW(TAG, "ADC калибровка недоступна, будут использоваться сырые значения");
    }
}

static void init_flow_meters(void) {
    // Настройка GPIO для расходомеров
    gpio_config_t io_conf = {
        .intr_type = GPIO_INTR_POSEDGE,  // Прерывание по нарастающему фронту
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
    };

    io_conf.pin_bit_mask = 0;
    for (int i = 0; i < FLOW_CHANNEL_COUNT; i++) {
        io_conf.pin_bit_mask |= (1ULL << FLOW_GPIOS[i]);
    }
    gpio_config(&io_conf);

    esp_err_t err = gpio_install_isr_service(0);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGE(TAG, "Ошибка установки ISR сервиса: %d", err);
        return;
    }

    // Регистрация обработчиков на каждый пин
    for (int i = 0; i < FLOW_CHANNEL_COUNT; i++) {
        gpio_isr_handler_add(FLOW_GPIOS[i], flow_isr_handler, (void *)i);
    }

    ESP_LOGI(TAG, "Расходомеры настроены на GPIO %d, %d, %d",
             FLOW_GPIOS[0], FLOW_GPIOS[1], FLOW_GPIOS[2]);
}

void sensors_hal_init(void) {
    if (s_mutex == NULL) {
        s_mutex = xSemaphoreCreateMutex();
    }

    init_adc();
    init_flow_meters();

    ESP_LOGI(TAG, "HAL инициализирован (debug mode: %s)",
             config_get_debug_test_mode() ? "ON" : "OFF");
}

// Чтение реального pH с датчика
static float read_real_ph(void) {
    int raw = 0;
    esp_err_t err = adc_oneshot_read(s_adc_handle, PH_ADC_CHANNEL, &raw);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "Ошибка чтения ADC pH: %d", err);
        return 0.0f;
    }

    // Усреднение нескольких измерений для подавления шума
    int sum = raw;
    for (int i = 0; i < 9; i++) {
        int sample;
        adc_oneshot_read(s_adc_handle, PH_ADC_CHANNEL, &sample);
        sum += sample;
    }
    int avg = sum / 10;

    // Преобразуем сырое значение в напряжение (мВ)
    int voltage_mv = 0;
    if (s_adc_calibrated) {
        adc_cali_raw_to_voltage(s_adc_cali_handle, avg, &voltage_mv);
    } else {
        // Грубое преобразование без калибровки (12 бит, 3.3В)
        voltage_mv = (avg * 3300) / 4095;
    }

    // Применяем калибровочные коэффициенты из NVS:
    // pH = slope * (voltage_mv / 1000) + offset
    float slope = config_get_ph_cal_slope();
    float offset = config_get_ph_cal_offset();
    float ph = slope * (voltage_mv / 1000.0f) + offset;

    return ph;
}

// Чтение реального уровня раствора
static int read_real_water_level(void) {
    int raw = 0;
    esp_err_t err = adc_oneshot_read(s_adc_handle, WATER_LEVEL_ADC_CHANNEL, &raw);
    if (err != ESP_OK) {
        return 0;
    }

    // Простое линейное преобразование raw → 0..100%
    int percent = (raw * 100) / 4095;
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    return percent;
}


// Публичный API
float sensors_get_ph(void) {
    if (config_get_debug_test_mode()) {
        LOCK();
        float v = s_injected.ph;
        UNLOCK();
        return v;
    }
    return read_real_ph();
}

int sensors_get_water_level(void) {
    if (config_get_debug_test_mode()) {
        LOCK();
        int v = s_injected.water_level;
        UNLOCK();
        return v;
    }
    return read_real_water_level();
}

uint32_t sensors_get_flow_pulses(int channel) {
    if (channel < 0 || channel >= FLOW_CHANNEL_COUNT) return 0;

    if (config_get_debug_test_mode()) {
        LOCK();
        uint32_t v = s_injected.flow_pulses[channel];
        UNLOCK();
        return v;
    }
    return s_real_flow_pulses[channel];
}

void sensors_reset_flow_counter(int channel) {
    if (channel < 0 || channel >= FLOW_CHANNEL_COUNT) return;

    if (config_get_debug_test_mode()) {
        LOCK();
        s_injected.flow_pulses[channel] = 0;
        UNLOCK();
    } else {
        s_real_flow_pulses[channel] = 0;
    }
}

// Инъекция
void sensors_inject_ph(float value) {
    LOCK();
    s_injected.ph = value;
    UNLOCK();
    ESP_LOGI(TAG, "[INJECT] pH = %.2f", value);
}

void sensors_inject_water_level(int percent) {
    if (percent < 0) percent = 0;
    if (percent > 100) percent = 100;
    LOCK();
    s_injected.water_level = percent;
    UNLOCK();
    ESP_LOGI(TAG, "[INJECT] water_level = %d%%", percent);
}

void sensors_inject_flow_pulse(int channel) {
    if (channel < 0 || channel >= FLOW_CHANNEL_COUNT) return;
    LOCK();
    s_injected.flow_pulses[channel]++;
    uint32_t total = s_injected.flow_pulses[channel];
    UNLOCK();
    ESP_LOGI(TAG, "[INJECT] flow_pulse[%d] = %lu", channel, (unsigned long)total);
}

// Добавляет несколько импульсов разом
void sensors_inject_flow_pulses_batch(int channel, uint32_t count) {
    if (channel < 0 || channel >= FLOW_CHANNEL_COUNT) return;
    if (count == 0) return;

    LOCK();
    s_injected.flow_pulses[channel] += count;
    uint32_t total = s_injected.flow_pulses[channel];
    UNLOCK();

    ESP_LOGI(TAG, "[INJECT] flow_pulses[%d] += %lu (total=%lu)",
             channel, (unsigned long)count, (unsigned long)total);
}