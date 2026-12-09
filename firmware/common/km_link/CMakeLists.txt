idf_component_register(SRCS "km_link.c"
                       INCLUDE_DIRS "."
                       PRIV_REQUIRES esp_wifi esp_event nvs_flash mbedtls)

if(NOT EXISTS "${CMAKE_CURRENT_LIST_DIR}/km_key.h")
    message(FATAL_ERROR "km_key.h missing: run tools/build_*.sh (it generates the shared key once)")
endif()
