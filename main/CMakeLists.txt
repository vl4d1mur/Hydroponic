idf_component_register(
    SRCS "main.c" "blynk_mqtt.c" "config_manager.c" "system_state.c" "sensors_hal.c"
     "lighting_task.c" "notification_task.c" "dosing_task.c" "sensors_task.c" "cv_task.cc" "pollination_task.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_wifi esp_event esp_netif mqtt esp_app_format esp-tls
             driver esp_adc driver esp_driver_gpio lwip esp_jpeg esp-tflite-micro driver esp_driver_ledc 
    EMBED_FILES "model.tflite"
            "test_flowering_1.jpg"
            "test_flowering_2.jpg"
            "test_non_flowering_1.jpg"
            "test_non_flowering_2.jpg"
)