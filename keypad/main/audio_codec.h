#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化 I2S + ES8311(DAC) + ES7210(ADC) */
esp_err_t audio_init(void);

bool audio_ready(void);

/** 切换采样率（16k 语音 / 24k TTS / 48k 音乐） */
esp_err_t audio_set_rate(uint32_t sample_rate);

uint32_t audio_get_rate(void);

/** 以交错立体声 16bit 读取麦克风数据，返回字节数，<0 出错 */
int audio_read(int16_t *buf, int frames, uint32_t timeout_ms);

/** 以交错立体声 16bit 写入扬声器数据，返回字节数，<0 出错 */
int audio_write(const int16_t *buf, int frames, uint32_t timeout_ms);

/** 音量 0-100 */
void audio_set_volume(uint8_t volume);

/** 麦克风增益 dB */
void audio_set_mic_gain(uint8_t db);

void audio_set_mute(bool mute);

#ifdef __cplusplus
}
#endif
