#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "board.h"
#include "battery_led.h"

/* 空格正下方 6 格金属电容触摸条（FPC5 -> U34 6通道触控IC -> U33 74HC165 级联移位寄存器）。
 * 在 2 kHz 主扫描循环中采样第 12/13 字节（raw[11]/raw[12]）及 U55 余位（raw[9]&0x3F），
 * 自动锁定上电空闲基线、消抖 8 ms 并屏蔽悬空引脚抖动。 */
bool touch_bar_scan(const uint8_t raw[BOARD_SCAN_BYTES], int64_t now_us, bool enabled);

/* 触摸状态变化版本号，供灯光任务即时唤醒刷新（<2 ms 响应）。 */
uint32_t touch_bar_revision(void);

/* 识别可视化叠加层：手指触摸金属格时，数字行 1..8 键实时映射对应 bit 亮起高对比青白光。 */
void touch_bar_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3]);

/* 编码 LX v3 0x54/0x55 在线扫描诊断快照（reset=true 时清零顺序记录并重采空闲基线）。 */
size_t touch_bar_encode_diag(bool reset, uint8_t *out, size_t cap);

/* 串口 CLI `touch` 诊断打印。 */
void touch_bar_print(void);
