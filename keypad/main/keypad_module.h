#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define KEYPAD_MATRIX_KEY_COUNT 21

typedef enum {
    KEYPAD_ACTIVE_SCREEN = 0,
    KEYPAD_ACTIVE_MATRIX = 1,
} keypad_active_module_t;

typedef void (*keypad_module_change_cb_t)(const char *module_name, const char *side_name);
typedef void (*keypad_matrix_event_cb_t)(int key_index, bool pressed);

/**
 * 启动热更换磁吸模块探测与 74HC165D 机械轴座扫描任务。
 * 注意：必须在 lcd_ili9806_init() 完成后调用（此时 LCD_SPI_CS 保持高电平，复用 SCK 安全）。
 */
void keypad_module_init(void);

/** 当前生效的顶部模块枚举 */
keypad_active_module_t keypad_module_active(void);

/** 当前生效的顶部模块名称："screen" 或 "matrix" */
const char *keypad_module_active_name(void);

/** 当前配置的吸附侧向名称："right" 或 "left" */
const char *keypad_module_side_name(void);

/** 当前 74HC165D 轴座按键按下位掩码（bit 0..20） */
uint32_t keypad_module_pressed_mask(void);

/** 配置变更后立即触发一次模块/侧向复核与事件通知 */
void keypad_module_notify_config_changed(void);

/** 注册模块热更换 / 侧向切换广播回调 */
void keypad_module_set_change_callback(keypad_module_change_cb_t cb);

/** 注册轴座单键按下/松开实时状态回调 */
void keypad_module_set_key_event_callback(keypad_matrix_event_cb_t cb);

/** 导出 21 键轴座键位映射 JSON 数组副本（调用方负责 free()） */
char *keypad_module_keymap_dup_json(void);

/** 更新并持久化 21 键轴座键位映射 JSON 数组（/storage/keymap.json） */
esp_err_t keypad_module_keymap_set_json(const char *json);

#ifdef __cplusplus
}
#endif
