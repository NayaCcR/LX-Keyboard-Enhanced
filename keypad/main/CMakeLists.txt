idf_component_register(
    SRCS "main.c" "board.c" "lcd_ili9806.c" "touch_gt911.c" "power.c"
         "usb_monitor.c" "usb_hid.c" "usb_role.c" "usb_msc.c" "ws63_link.c"
         "audio_codec.c" "spectrum.c" "voice_ai.c"
         "settings.c" "wifi_manager.c" "web_server.c" "c6_ctrl.c"
         "macro.c" "keypad_module.c" "pc_stats.c" "weather.c" "storage.c"
         "ui.c" "ui_font_cn.c"
    INCLUDE_DIRS "."
    EMBED_TXTFILES "web_config.html"
    REQUIRES esp_app_format esp_lcd esp_driver_gpio esp_driver_ledc esp_driver_i2c esp_driver_i2s
             esp_driver_rmt esp_driver_uart esp_rom esp_timer esp_system esp_common
             esp_mm esp_event esp_netif esp_wifi esp_http_server esp_http_client
             esp-tls mbedtls nvs_flash json fatfs wear_levelling vfs lwip
             usb espressif__esp_tinyusb espressif__esp_codec_dev
             espressif__esp_hosted espressif__esp_wifi_remote espressif__led_strip
             espressif__esp-dsp espressif__usb_host_msc espressif__mdns
)
