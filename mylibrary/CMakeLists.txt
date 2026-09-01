idf_component_register(SRCS "device_monitor.c" "config_portal.c" "dns_server.c" "config_store.c" "tf_card.c" "my_ui.c" "github_ota.c" "cst816.c" "my_wifi.c" "my_ota.c" "st7789.c" "lvgl_port.c" "real_time.c" "my_weather.c" "fonts/lv_font_cn_14.c"
                    "my_mqtt.c" "github_ota.c" "fonts/lv_font_cn_28.c" INCLUDE_DIRS "."
                    PRIV_REQUIRES fatfs esp_wifi esp_event esp_netif freertos nvs_flash driver
                     app_update esp_http_client esp_http_server esp_lcd lvgl esp_timer lwip json esp-tls mqtt esp_https_ota
                     esp_system)
