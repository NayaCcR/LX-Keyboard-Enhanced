#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/* 环形电量灯：85-94 共 10 灯，每颗代表 10%（电量减少灯逐渐灭）。
 * 84/95 靠近键盘北面，不参与电量显示，跟随键盘灯效。
 * 旧版状态灯占用 80/81/82；84-87 原为摇杆方向灯，现并入环形电量条。 */
#define BATTERY_LED_FIRST 85
#define BATTERY_LED_COUNT 10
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
/* <=10% 非 USB/非充电状态低电量截止保护：强制熄灭全部灯光（来自清秋）。 */
bool battery_led_low_cutoff(void);
bool battery_led_protection_enabled(void);
void battery_led_protection_set(bool enabled);
/* 环形电量条显示开关：关闭时 84-95 这 12 颗灯保持熄灭，装饰灯效照常。
 * 状态保存在 NVS(lx_dev/batt_show)，重启后保持。 */
void battery_led_display_init(void);
bool battery_led_display_enabled(void);
void battery_led_display_set(bool enabled);
void battery_led_display_toggle(void);
/* 低电量阈值（0..100，0 表示关闭）：电量低于阈值时关闭装饰灯。 */
void battery_led_low_percent_set(uint8_t percent);
uint8_t battery_led_low_percent(void);
/* 扫描任务只改内存，持久化由灯光任务调用 save() 完成，避免按键路径写 Flash。 */
bool battery_led_display_dirty(void);
void battery_led_display_save(void);
/* 电量条 7 色调色板（来自清秋）：0..4 电量档位色，5 跌破阈值没电色，6 充电中颜色。 */
void battery_led_palette_init(void);
void battery_led_palette_set(unsigned slot,const uint8_t rgb[3]);
bool battery_led_palette_dirty(void);
void battery_led_palette_save(void);
bool battery_led_palette_get(unsigned slot,uint8_t rgb[3]);
esp_err_t battery_led_palette_reset_defaults(void);
void battery_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3],uint8_t key_v,battery_led_frame_t *frame);
void battery_led_result(esp_err_t result,const battery_led_frame_t *frame);
typedef struct {
    bool valid;
    bool estimated;
    bool charging_known;
    bool charging;
    bool low_voltage_blocked;
    bool low_percent_blocked;
    uint8_t source;
    uint8_t percent;
    uint16_t mv;
    int16_t ma;
    uint32_t age_ms;
} battery_snapshot_t;
void battery_led_snapshot(battery_snapshot_t *out);
void battery_led_stats(void);
unsigned battery_led_selftest(void);
