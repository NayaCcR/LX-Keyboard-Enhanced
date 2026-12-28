#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "board.h"
#include "battery_led.h"

/* 触摸条横滑功能模式（检测 123 <-> 456 方向滑动） */
typedef enum {
    TOUCH_BAR_MODE_OFF        = 0, /* 关闭输出（仅保留诊断/灯效测试） */
    TOUCH_BAR_MODE_HSCROLL    = 1, /* 水平滚轮（HID Mouse Pan） */
    TOUCH_BAR_MODE_VOLUME     = 2, /* 系统音量（HID Consumer Vol-/Vol+） */
    TOUCH_BAR_MODE_BRIGHTNESS = 3, /* 键盘背光亮度（实时调节 HSV-V） */
    TOUCH_BAR_MODE_COUNT      = 4,
} touch_bar_mode_t;

#define TOUCH_BAR_FLAG_INVERT_DIR  (1u << 0)
#define TOUCH_BAR_FLAG_LED_OVERLAY (1u << 1)

typedef struct {
    uint8_t mode;        /* touch_bar_mode_t: 0..3 */
    uint8_t flags;       /* bit0=反转滑动方向, bit1=启用数字1..6灯效反馈 */
    uint8_t sensitivity; /* 1..5，默认 3 */
} touch_bar_cfg_t;

/* 从 NVS 加载触摸条横滑配置（默认：水平滚轮 + 开启 1..6 指示灯 + 灵敏度 3）。 */
void touch_bar_init(void);

/* 读写/切换/重置触摸条配置（写入立即持久化 NVS 并触发灯光反馈）。 */
void touch_bar_cfg_get(touch_bar_cfg_t *out);
esp_err_t touch_bar_cfg_set(const touch_bar_cfg_t *cfg);
uint8_t touch_bar_cycle_mode(int8_t dir);
esp_err_t touch_bar_reset_defaults(void);

/* 在主扫描循环中采样 U33 有效 6 路（raw[11] & 0x3F，固定低电平有效），
 * 同步计算左右横滑手势步进（swipe_step_out: +1=左->右 / -1=右->左 / 0=无，已叠加方向反转）。
 * 熄灯/待机期间完全静默，绝不反向唤醒电源。 */
bool touch_bar_scan(const uint8_t raw[BOARD_SCAN_BYTES], int64_t now_us, bool enabled, bool awake,
                    int8_t *swipe_step_out);

/* 当前已消抖的逻辑触控格位图（bit0=格1 .. bit5=格6，从左到右 1:1 顺序）。 */
uint8_t touch_bar_pad_mask(void);

/* 触摸状态与模式提示变化版本号，供灯光任务即时唤醒刷新。 */
uint32_t touch_bar_revision(void);

/* 识别与模式切换提示叠加层：
 * 1) 刚切换模式 480 ms 内，数字行 1..6 + 空格短亮模式主题色；
 * 2) 触摸格 1..6 且启用指示灯时，数字行 1..6 键 1:1 亮起高对比青白光。 */
void touch_bar_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3]);

/* 编码 LX v3 0x54/0x55 在线扫描诊断快照。 */
size_t touch_bar_encode_diag(bool reset, uint8_t *out, size_t cap);

/* 串口 CLI `touch` 诊断打印。 */
void touch_bar_print(void);
