idf_component_register(
    SRCS "app_main.c"
    REQUIRES app board esp_app_format event host_link nvs_flash
)
