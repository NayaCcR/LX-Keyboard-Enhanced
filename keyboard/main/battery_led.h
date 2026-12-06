#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* 环形电量灯：84-95 共 12 灯，显示电量条（电量减少灯逐渐灭）。
 * 旧版状态灯占用 80/81/82；84-87 原为摇杆方向灯，现并入环形电量条。 */
#define BATTERY_LED_FIRST 84
#define BATTERY_LED_COUNT 12
#define BOARD_LED_COUNT 96
void battery_led_sample(bool valid,uint16_t mv,int16_t raw_ma,uint8_t percent,bool charging);
typedef struct {
    uint32_t generation;
    bool valid,blocked,idle;
    uint16_t mv,load;
    unsigned other_lit;
    uint8_t brightness,pixels[BATTERY_LED_COUNT][3];
} battery_led_frame_t;
void battery_led_tick(bool awake,uint32_t setting,uint16_t peak_load);
bool battery_led_refresh_needed(void);
bool battery_led_blocked(void);
bool battery_led_protection_enabled(void);
void battery_led_protection_set(bool enabled);
void battery_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3],uint8_t key_v,battery_led_frame_t *frame);
void battery_led_result(esp_err_t result,const battery_led_frame_t *frame);
void battery_led_stats(void);
unsigned battery_led_selftest(void);
