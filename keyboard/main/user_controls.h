#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include "esp_err.h"
esp_err_t user_controls_start(void);
esp_err_t user_controls_command(uint8_t type,const uint8_t *payload,size_t n);
bool user_controls_sound_on(void);
void user_controls_stats(void);
void user_controls_wake(void);
void user_controls_flash_mode(uint8_t mode);
enum {
    LX_NOTIFY_FX_WAVE = 0,
    LX_NOTIFY_FX_BREATH = 1,
    LX_NOTIFY_FX_TOP_BAR = 2,
    LX_NOTIFY_FX_DUAL_SPLIT = 3,
};
void user_controls_trigger_notify(uint8_t effect, uint8_t r, uint8_t g, uint8_t b,
                                  uint16_t duration_ms, uint8_t knob_pulse);
void user_controls_notify_key(uint8_t raw_bit, bool v1_top_row);
uint8_t user_controls_bit_to_led(uint8_t raw_bit, bool v1_top_row);
/* mode 0..14 (existing) + 15: reactive-fade, 16: reactive-ripple-2d, 17: reactive-cross, 18: reactive-splash. speed: 1..100. */
#define LX_LIGHTING_MODE_MAX 18u
typedef struct { uint8_t mode,h,s,v,speed; } user_lighting_t;
esp_err_t user_controls_lighting_get(user_lighting_t *out);
esp_err_t user_controls_lighting_set(const user_lighting_t *value);
esp_err_t user_controls_step_brightness(int delta);
esp_err_t user_controls_lighting_reset(void);
