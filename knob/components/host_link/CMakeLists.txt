idf_component_register(
    SRCS "host_link.c"
    INCLUDE_DIRS "include"
    REQUIRES board event driver freertos esp_timer esp_wifi esp_netif esp_event nvs_flash
)
