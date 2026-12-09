idf_component_register(SRCS "main.c" "display.c" "ble_hid.c" "consumer.c" "log_fwd.c"
                       PRIV_REQUIRES km_link bt esp_hid esp_lcd esp_driver_gpio esp_driver_spi nvs_flash)
