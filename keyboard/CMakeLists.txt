cmake_minimum_required(VERSION 3.16)
include($ENV{IDF_PATH}/tools/cmake/version.cmake)
if(NOT "${IDF_VERSION_MAJOR}.${IDF_VERSION_MINOR}.${IDF_VERSION_PATCH}" VERSION_EQUAL "5.5.6")
    message(FATAL_ERROR "ESP-IDF 5.5.6 is required; select it with IDF_PATH")
endif()

option(LX_NO_VOICE "Build the compile-time no-voice firmware variant" OFF)
if(LX_NO_VOICE)
    set(SDKCONFIG_DEFAULTS "sdkconfig.defaults;sdkconfig.no-voice")
    set(EXCLUDE_COMPONENTS
        esp-sr
        espressif__esp-sr
        esp-dl
        espressif__esp-dl
        esp-dsp
        espressif__esp-dsp
        dl_fft
        espressif__dl_fft
        esp_codec_dev
        espressif__esp_codec_dev
        esp_audio_codec
        espressif__esp_audio_codec
        esp_new_jpeg
        espressif__esp_new_jpeg
        esp_websocket_client
    )
endif()

set(PROJECT_VER "1.0.2")
include($ENV{IDF_PATH}/tools/cmake/project.cmake)
project(lx_keyboard)
