idf_component_register(SRCS "main.c" "display.c" "consumer.c" "log_fwd.c"
                       PRIV_REQUIRES km_link ble_hid esp_lcd esp_driver_gpio esp_driver_spi esp_driver_ledc nvs_flash)
