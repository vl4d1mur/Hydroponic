#include "cv_task.h"
#include "system_state.h"
#include "notification_task.h"
#include "pollination_task.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"

// JPEG decoder
#include "jpeg_decoder.h"

// TensorFlow Lite Micro
#include "tensorflow/lite/micro/micro_interpreter.h"
#include "tensorflow/lite/micro/micro_log.h"
#include "tensorflow/lite/micro/micro_mutable_op_resolver.h"
#include "tensorflow/lite/schema/schema_generated.h"

static const char *TAG = "cv";

#define INFERENCE_INTERVAL_SEC  60
// Параметры модели
#define MODEL_INPUT_WIDTH   96
#define MODEL_INPUT_HEIGHT  96
#define MODEL_INPUT_CHANNELS 3

// Максимальное разрешение JPEG для декодирования
#define MAX_JPEG_WIDTH      1024
#define MAX_JPEG_HEIGHT     1024

// Встроенные данные
extern const uint8_t _binary_model_tflite_start[] asm("_binary_model_tflite_start");
extern const uint8_t _binary_model_tflite_end[]   asm("_binary_model_tflite_end");

extern const uint8_t _binary_test_flowering_1_jpg_start[] asm("_binary_test_flowering_1_jpg_start");
extern const uint8_t _binary_test_flowering_1_jpg_end[]   asm("_binary_test_flowering_1_jpg_end");

extern const uint8_t _binary_test_flowering_2_jpg_start[] asm("_binary_test_flowering_2_jpg_start");
extern const uint8_t _binary_test_flowering_2_jpg_end[]   asm("_binary_test_flowering_2_jpg_end");

extern const uint8_t _binary_test_non_flowering_1_jpg_start[] asm("_binary_test_non_flowering_1_jpg_start");
extern const uint8_t _binary_test_non_flowering_1_jpg_end[]   asm("_binary_test_non_flowering_1_jpg_end");

extern const uint8_t _binary_test_non_flowering_2_jpg_start[] asm("_binary_test_non_flowering_2_jpg_start");
extern const uint8_t _binary_test_non_flowering_2_jpg_end[]   asm("_binary_test_non_flowering_2_jpg_end");

// Структура тестового изображения
typedef struct {
    const char *name;
    const uint8_t *data;
    size_t size;
    bool expected_flowering;
} test_image_t;

static test_image_t test_images[4] = {};

static void init_test_images(void) {
    test_images[0].name = "flowering_1";
    test_images[0].data = _binary_test_flowering_1_jpg_start;
    test_images[0].size = _binary_test_flowering_1_jpg_end - _binary_test_flowering_1_jpg_start;
    test_images[0].expected_flowering = true;

    test_images[1].name = "flowering_2";
    test_images[1].data = _binary_test_flowering_2_jpg_start;
    test_images[1].size = _binary_test_flowering_2_jpg_end - _binary_test_flowering_2_jpg_start;
    test_images[1].expected_flowering = true;

    test_images[2].name = "non_flowering_1";
    test_images[2].data = _binary_test_non_flowering_1_jpg_start;
    test_images[2].size = _binary_test_non_flowering_1_jpg_end - _binary_test_non_flowering_1_jpg_start;
    test_images[2].expected_flowering = false;

    test_images[3].name = "non_flowering_2";
    test_images[3].data = _binary_test_non_flowering_2_jpg_start;
    test_images[3].size = _binary_test_non_flowering_2_jpg_end - _binary_test_non_flowering_2_jpg_start;
    test_images[3].expected_flowering = false;
}

// TFLite globals
#define TENSOR_ARENA_SIZE (400 * 1024)

static uint8_t *tensor_arena = NULL;
static const tflite::Model *model = NULL;
static tflite::MicroInterpreter *interpreter = NULL;
static TfLiteTensor *input_tensor = NULL;
static TfLiteTensor *output_tensor = NULL;

// Промежуточный буфер для декодированного JPEG (в PSRAM)
static uint8_t *jpeg_buffer = NULL;

// Семафор для запроса теста
static SemaphoreHandle_t s_test_request = NULL;

#define SLIDING_WINDOW_SIZE     7
#define FLOWERING_THRESHOLD     5      // 5 из 7 кадров
#define FLOWERING_CONFIDENCE    0.85f   // Порог уверенности модели (< 0.85 = flowering)

static bool sliding_window[SLIDING_WINDOW_SIZE] = {false};
static int sliding_window_index = 0;
static int sliding_window_count = 0;  // сколько раз заполнили

// Инициализация TFLite
static bool init_tflite(void) {
    tensor_arena = (uint8_t *)heap_caps_malloc(TENSOR_ARENA_SIZE, MALLOC_CAP_SPIRAM);
    if (tensor_arena == NULL) {
        ESP_LOGE(TAG, "Не удалось выделить %d байт в PSRAM для tensor arena", TENSOR_ARENA_SIZE);
        return false;
    }
    ESP_LOGI(TAG, "Tensor arena: %d КБ выделено в PSRAM", TENSOR_ARENA_SIZE / 1024);

    model = tflite::GetModel(_binary_model_tflite_start);
    if (model->version() != TFLITE_SCHEMA_VERSION) {
        ESP_LOGE(TAG, "Несовместимая версия модели");
        return false;
    }
    size_t model_size = _binary_model_tflite_end - _binary_model_tflite_start;
    ESP_LOGI(TAG, "Модель загружена: %u байт", (unsigned int)model_size);

    static tflite::MicroMutableOpResolver<14> resolver;
    resolver.AddConv2D();
    resolver.AddDepthwiseConv2D();
    resolver.AddAdd();
    resolver.AddPad();
    resolver.AddMean();
    resolver.AddSoftmax();
    resolver.AddFullyConnected();
    resolver.AddReshape();
    resolver.AddQuantize();
    resolver.AddDequantize();
    resolver.AddMul();
    resolver.AddSub();
    resolver.AddLogistic();
    resolver.AddRelu6();

    static tflite::MicroInterpreter static_interpreter(
        model, resolver, tensor_arena, TENSOR_ARENA_SIZE);
    interpreter = &static_interpreter;

    TfLiteStatus alloc_status = interpreter->AllocateTensors();
    if (alloc_status != kTfLiteOk) {
        ESP_LOGE(TAG, "AllocateTensors() failed: %d", alloc_status);
        return false;
    }

    input_tensor = interpreter->input(0);
    output_tensor = interpreter->output(0);

    ESP_LOGI(TAG, "Input quant: scale=%.6f zero_point=%d",
             input_tensor->params.scale, input_tensor->params.zero_point);
    ESP_LOGI(TAG, "Output quant: scale=%.6f zero_point=%d",
             output_tensor->params.scale, output_tensor->params.zero_point);
    ESP_LOGI(TAG, "Tensor arena использовано: %u/%d КБ",
             (unsigned int)(interpreter->arena_used_bytes() / 1024),
             TENSOR_ARENA_SIZE / 1024);

    // Выделение буфера для JPEG декодирования
    size_t jpeg_buf_size = MAX_JPEG_WIDTH * MAX_JPEG_HEIGHT * 3;
    jpeg_buffer = (uint8_t *)heap_caps_malloc(jpeg_buf_size, MALLOC_CAP_SPIRAM);
    if (jpeg_buffer == NULL) {
        ESP_LOGE(TAG, "Не удалось выделить %u байт для JPEG буфера", (unsigned int)jpeg_buf_size);
        return false;
    }
    ESP_LOGI(TAG, "JPEG buffer: %u КБ выделено в PSRAM", (unsigned int)(jpeg_buf_size / 1024));

    return true;
}

// Декодирование JPEG → RGB888
// Декодирует JPEG из источника в jpeg_buffer.
// Возвращает реальные размеры изображения через out_w, out_h.
// Возвращает true при успехе.
static bool decode_jpeg(const uint8_t *src, size_t src_size,
                        int *out_w, int *out_h) {
    esp_jpeg_image_cfg_t cfg = {};
    cfg.indata = (uint8_t *)src;
    cfg.indata_size = src_size;
    cfg.outbuf = jpeg_buffer;
    cfg.outbuf_size = MAX_JPEG_WIDTH * MAX_JPEG_HEIGHT * 3;
    cfg.out_format = JPEG_IMAGE_FORMAT_RGB888;
    cfg.out_scale = JPEG_IMAGE_SCALE_0;  // 1:1, без масштабирования декодером
    cfg.flags.swap_color_bytes = 0;

    esp_jpeg_image_output_t output = {};
    esp_err_t err = esp_jpeg_decode(&cfg, &output);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "JPEG decode failed: %s", esp_err_to_name(err));
        return false;
    }

    *out_w = output.width;
    *out_h = output.height;

    ESP_LOGI(TAG, "JPEG декодирован: %dx%d", *out_w, *out_h);
    return true;
}

// Масштабирование RGB888 (nearest neighbor)
// Масштабирует прямоугольник src_w x src_h в dst_w x dst_h
// внутри одного и того же буфера невозможно — нужен отдельный приёмник.
// Здесь dst — указатель на квантизованный INT8 буфер input tensor.
//
// На лету выполняет:
//   1. Nearest neighbor resize
//   2. Квантизацию RGB888 → INT8 с учётом scale и zero_point модели
//
// Это избавляет нас от лишнего промежуточного буфера на 27 КБ.

static void resize_and_quantize(const uint8_t *src, int src_w, int src_h,
                                 int8_t *dst, int dst_w, int dst_h,
                                 float scale, int zero_point) {
    // Параметры квантизации для нашей модели: scale=1.0, zero_point=-128
    // Это означает: int8_value = uint8_pixel - 128 (простой сдвиг)
    // Но делаем общую формулу на случай других scales

    for (int y = 0; y < dst_h; y++) {
        int src_y = y * src_h / dst_h;
        for (int x = 0; x < dst_w; x++) {
            int src_x = x * src_w / dst_w;

            int src_idx = (src_y * src_w + src_x) * 3;
            int dst_idx = (y * dst_w + x) * 3;

            // Берём 3 канала и квантизуем
            for (int c = 0; c < 3; c++) {
                uint8_t pixel = src[src_idx + c];

                // Квантизация: int8 = round(pixel / scale) + zero_point
                // Для нашей модели scale=1.0, zero_point=-128:
                //   int8 = pixel + (-128) = pixel - 128
                int q = (int)((float)pixel / scale) + zero_point;
                if (q < -128) q = -128;
                if (q > 127) q = 127;
                dst[dst_idx + c] = (int8_t)q;
            }
        }
    }
}

// Обновление скользящего окна
static void sliding_window_update(bool flowering_now) {
    sliding_window[sliding_window_index] = flowering_now;
    sliding_window_index = (sliding_window_index + 1) % SLIDING_WINDOW_SIZE;
    if (sliding_window_count < SLIDING_WINDOW_SIZE) {
        sliding_window_count++;
    }

    // Считаем количество "flowering" в окне
    int flowering_count = 0;
    for (int i = 0; i < sliding_window_count; i++) {
        if (sliding_window[i]) flowering_count++;
    }

    // Состояние цветения подтверждено?
    bool detected = (sliding_window_count >= SLIDING_WINDOW_SIZE) &&
                    (flowering_count >= FLOWERING_THRESHOLD);

    bool was_detected = state_get_flowering_detected();

    if (detected && !was_detected) {
        // Триггерим опыление
        state_set_flowering_detected(true);
        notify_info("Цветение подтверждено (%d/%d кадров)",
                    flowering_count, sliding_window_count);
        pollination_request_start();
    }
    else if (!detected && was_detected) {
        // Сброс флага
        if (flowering_count == 0) {
            state_set_flowering_detected(false);
            notify_info("Цветение более не наблюдается");
        }
    }

    ESP_LOGI(TAG, "Окно: %d/%d flowering (state: %s)",
             flowering_count, sliding_window_count,
             detected ? "DETECTED" : "no");
}

// Инференс одного изображения
// Принимает указатель на JPEG, его размер и эталонный класс.
static void run_inference_on_image(const test_image_t *img) {
    ESP_LOGI(TAG, "");
    ESP_LOGI(TAG, "--- Тест: %s (%u байт, эталон: %s) ---",
             img->name, (unsigned int)img->size,
             img->expected_flowering ? "FLOWERING" : "non-flowering");

    int64_t t_start = esp_timer_get_time();

    // Декодирование JPEG
    int jpeg_w, jpeg_h;
    if (!decode_jpeg(img->data, img->size, &jpeg_w, &jpeg_h)) {
        notify_warning("CV: ошибка декодирования %s", img->name);
        return;
    }
    int64_t t_decode = esp_timer_get_time();

    // Масштабирование и квантизация прямо в input tensor
    int8_t *input_data = input_tensor->data.int8;
    resize_and_quantize(jpeg_buffer, jpeg_w, jpeg_h,
                        input_data, MODEL_INPUT_WIDTH, MODEL_INPUT_HEIGHT,
                        input_tensor->params.scale,
                        input_tensor->params.zero_point);
    int64_t t_preprocess = esp_timer_get_time();

    // Инференс
    TfLiteStatus invoke_status = interpreter->Invoke();
    if (invoke_status != kTfLiteOk) {
        ESP_LOGE(TAG, "Invoke() failed: %d", invoke_status);
        notify_warning("CV: ошибка инференса %s", img->name);
        return;
    }
    int64_t t_inference = esp_timer_get_time();

    // Чтение output и dequantization
    int8_t out_q = output_tensor->data.int8[0];

    float scale = output_tensor->params.scale;
    int zero_point = output_tensor->params.zero_point;

    float prob_flowering = (out_q - zero_point) * scale;
    float prob_non_flowering = 1.0f - prob_flowering;

    ESP_LOGI(TAG, "DEBUG: raw INT8 = %d, sigmoid = %.4f", out_q, prob_flowering);

    // Решение по порогу 0.85
    bool predicted_flowering = (prob_flowering < 0.85f);
    bool correct = (predicted_flowering == img->expected_flowering);

    // Логирование
    int64_t total_ms = (t_inference - t_start) / 1000;
    int64_t decode_ms = (t_decode - t_start) / 1000;
    int64_t preprocess_ms = (t_preprocess - t_decode) / 1000;
    int64_t inference_ms = (t_inference - t_preprocess) / 1000;

    ESP_LOGI(TAG, "Время: decode=%lld мс, preproc=%lld мс, inference=%lld мс, всего=%lld мс",
             decode_ms, preprocess_ms, inference_ms, total_ms);
    ESP_LOGI(TAG, "Вероятности: non_flowering=%.4f, flowering=%.4f",
             prob_non_flowering, prob_flowering);
    ESP_LOGI(TAG, "Предсказание: %s (эталон: %s) → %s",
             predicted_flowering ? "FLOWERING" : "non-flowering",
             img->expected_flowering ? "FLOWERING" : "non-flowering",
             correct ? "✓ CORRECT" : "✗ WRONG");


    sliding_window_update(predicted_flowering);
    // Сообщение в Blynk
    char msg[160];
    snprintf(msg, sizeof(msg),
             "%s: p=%.3f → %s (%s, %lld мс)",
             img->name, prob_flowering,
             predicted_flowering ? "FLOWERING" : "non-flowering",
             correct ? "OK" : "MISS",
             total_ms);
    notify_info("%s", msg);
}

// Периодический режим
// Для разработки используем 1-минутный интервал.
// В production это будет 15 минут.
// Текущий индекс тестового изображения для прогона по очереди
static int periodic_image_index = 0;

static void run_periodic_inference(void) {
    // На реальном устройстве с камерой здесь будет capture_frame() + inference
    // Пока используем встроенные тестовые изображения по очереди
    run_inference_on_image(&test_images[periodic_image_index]);
    periodic_image_index = (periodic_image_index + 1) % 4;
}

// Запуск теста на всех 4 изображениях
static void run_test_batch(void) {
    notify_info("CV: запуск тестового прогона (4 изображения)");

    int correct = 0;
    for (int i = 0; i < 4; i++) {
        run_inference_on_image(&test_images[i]);
        if (true) { 
        }
        // пауза между инференсами
        vTaskDelay(pdMS_TO_TICKS(200));
    }

    notify_info("CV: тестовый прогон завершён");
}

// Задача
static void cv_task_func(void *pv) {
    notify_info("CV: инициализация модуля");

    init_test_images();

    ESP_LOGI(TAG, "=== Встроенные тестовые изображения ===");
    for (int i = 0; i < 4; i++) {
        ESP_LOGI(TAG, "  %s: %u байт (expected: %s)",
                 test_images[i].name, (unsigned int)test_images[i].size,
                 test_images[i].expected_flowering ? "FLOWERING" : "non-flowering");
    }

    if (!init_tflite()) {
        notify_critical("CV: не удалось инициализировать модель");
        vTaskDelete(NULL);
        return;
    }

    notify_info("CV: модуль готов");

    TickType_t last_inference = xTaskGetTickCount();
    while (1) {
        // Ждём либо явный запрос теста, либо таймаут периодического инференса
        if (xSemaphoreTake(s_test_request, pdMS_TO_TICKS(10000)) == pdTRUE) {
            // Явный запрос пользователя
            run_test_batch();
            last_inference = xTaskGetTickCount();
        }
        else {
            // Таймаут
            TickType_t now = xTaskGetTickCount();
            if ((now - last_inference) >= pdMS_TO_TICKS(INFERENCE_INTERVAL_SEC * 1000)) {
                run_periodic_inference();
                last_inference = now;
            }
        }
    }
}

// Публичный API
extern "C" void cv_task_start(void) {
    s_test_request = xSemaphoreCreateBinary();
    if (s_test_request == NULL) {
        ESP_LOGE(TAG, "Не удалось создать семафор");
        return;
    }

    xTaskCreatePinnedToCore(cv_task_func, "cv", 8192, NULL, 2, NULL, 0);
}

extern "C" void cv_request_test_run(void) {
    if (s_test_request != NULL) {
        xSemaphoreGive(s_test_request);
    }
}


