idf_component_register(SRCS "main.c" "board.c" "localai.c" "ui.c" "wav.c" "services.c" "media.c" "commands.c" "weather_data.c" "storage.c" "dashboard_data.c" "music_eq.c" "jpeg_preview.c"
    INCLUDE_DIRS "."
    REQUIRES nvs_flash esp_netif esp_event esp_wifi esp_http_client esp_http_server json mbedtls
    esp_driver_gpio esp_driver_i2c esp_driver_i2s esp_driver_jpeg esp_driver_ledc esp_audio_codec esp_lcd esp_hw_support esp_timer esp_app_format fatfs sdmmc esp_driver_sdmmc)

# Bound the pinned esp_video 1.1.0 camera wait without editing managed dependencies.
target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_video_recv_element")
