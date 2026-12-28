set(LX_MAIN_SRCS
    "main.c"
    "board.c"
    "battery_led.c"
    "status_led.c"
    "usb_host_base.c"
    "ble_keys.c"
    "knob_link.c"
    "knob_custom.c"
    "user_controls.c"
    "power_policy.c"
    "battery_policy.c"
    "custom_keys.c"
    "lighting_settings.c"
    "bsp_sw6224.c"
    "bsp_rocker.c"
    "app_timer.c"
    "sle_keys.c"
    "keypad_link.c"
    "touch_bar.c"
    "diag_log.c"
    "typing_stats.c"
    "via_keymap.c"
    "ota_mgr.c"
    "net_services.c"
    "lx_v3.c"
)

set(LX_MAIN_REQUIRES
    bringup_usb
    input_core
    radio_keys
    network_link
    protocol
    hid_mouse
    esp_driver_gpio
    esp_driver_spi
    esp_driver_i2c
    esp_driver_uart
    esp_driver_ledc
    esp_driver_gptimer
    esp_adc
    esp_app_format
    app_update
    esp_http_server
    mqtt
    spiffs
    espcoredump
    cjson
    esp_pm
    esp_timer
    esp_psram
    spi_flash
    nvs_flash
    led_strip
    usb
    usb_host_hid
    bt
    mbedtls
)

set(LX_MAIN_EMBED_FILES "")
set(LX_BUILD_VOICE ON)
if(LX_EDITION_PURE OR LX_NO_VOICE)
    set(LX_BUILD_VOICE OFF)
elseif(NOT CMAKE_BUILD_EARLY_EXPANSION AND NOT CONFIG_LX_VOICE_ENABLED)
    set(LX_BUILD_VOICE OFF)
endif()

if(LX_BUILD_VOICE)
    list(APPEND LX_MAIN_SRCS
        "board_audio.c"
        "voice_capture.c"
        "voice_duplex.c"
        "wake_word.c"
        "asr_baidu.c"
        "voice_opus.c"
        "chat_protocol.c"
        "chat_client.c"
        "chat_fixture.c"
        "chat_official.c"
        "activation_audio.c"
        "activation_ui.c"
        "chat_uplink.c"
    )
    list(APPEND LX_MAIN_REQUIRES
        esp_driver_i2s
        esp_codec_dev
        esp-sr
        esp_http_client
        esp_audio_codec
        esp_websocket_client
    )
    list(APPEND LX_MAIN_EMBED_FILES
        "activation_audio/clips.bin"
        "power_audio/startup.pcm"
        "power_audio/shutdown.pcm"
    )
else()
    list(APPEND LX_MAIN_SRCS "voice_stub.c")
endif()

idf_component_register(
    SRCS ${LX_MAIN_SRCS}
    EMBED_FILES ${LX_MAIN_EMBED_FILES}
    INCLUDE_DIRS "."
    REQUIRES ${LX_MAIN_REQUIRES}
)
