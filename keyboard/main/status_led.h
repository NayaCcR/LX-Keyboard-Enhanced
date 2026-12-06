#pragma once
#include <stdint.h>
#include "battery_led.h"   /* BOARD_LED_COUNT */

/* 键盘状态灯 overlay（魔改移植自旧版 app_led.c）。
 * 物理灯位（WS2812 索引，共 96 灯）：
 *   80 = CapsLock，81 = NumLock，82 = 通信模式。
 *   （84..95 已改作环形电量条，由 battery_led.c 负责。）
 */

/* 通信模式：0=USB 1=BLE 2=WiFi 3=ESP-NOW 4=SLE（与 main.c 的 s_mode 一致）。 */
void status_led_set_mode(uint8_t mode);
/* 在现有像素缓冲上叠加状态灯（在 battery_led_overlay 之后调用）。 */
void status_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3]);
