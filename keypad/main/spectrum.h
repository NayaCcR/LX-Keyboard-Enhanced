#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SPECTRUM_BANDS 16

/** 初始化 WS2812 与 FFT，并启动麦克风采集任务 */
esp_err_t spectrum_init(void);

/** 最近一次 FFT 的 16 个频段能量，0.0 ~ 1.0 */
void spectrum_get_bands(float out[SPECTRUM_BANDS]);

/** 当前麦克风 RMS 电平 0.0 ~ 1.0（用于语音 VAD） */
float spectrum_get_level(void);

/** 灯效参数 */
void spectrum_set_mode(uint8_t mode);
void spectrum_set_brightness(uint8_t percent);
void spectrum_set_hue(uint8_t hue);
void spectrum_set_sensitivity(uint8_t percent);
void spectrum_set_led_count(uint16_t count);
void spectrum_set_enabled(bool enabled);
void spectrum_set_speed(uint8_t percent);

/** 暂停/恢复麦克风采集（TTS 播放时可暂停，避免自激） */
void spectrum_set_capture_enabled(bool enabled);

/* --------------------------- 录音（语音识别用） --------------------------- */

/** 开始录音，max_ms 最长时长；会分配 PSRAM 缓冲区 */
esp_err_t spectrum_record_start(uint32_t max_ms);

/** 停止录音，返回实际录音字节数；指针在下次 start 前有效 */
int spectrum_record_stop(const int16_t **pcm);

bool spectrum_is_recording(void);

#ifdef __cplusplus
}
#endif
