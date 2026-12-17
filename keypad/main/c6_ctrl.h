#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * P4 -> C6 控制通道（ESP-Hosted 自定义数据）
 * msg_id 0x1001: [cmd, value]
 *   0x01 背光亮度 0-100 (C6 IO13 / W_LED)
 *   0x02 风扇转速 0-100 (C6 IO4 / FAN)
 *   0x03 触摸复位脉冲 (C6 IO15 / TP_RST)
 *   0x04 音频电源 (C6 备用)
 * msg_id 0x1002: [event, value]  C6 -> P4
 *   0x01 触摸中断
 *   0x02 电池电量 %
 */

#define C6_CTRL_MSG_ID   0x1001
#define C6_EVENT_MSG_ID  0x1002

/** 在 esp_hosted_init() 成功后调用；未初始化时所有设置只缓存不发送 */
void c6_ctrl_init(void);

bool c6_ctrl_ready(void);

void c6_ctrl_set_backlight(uint8_t percent);
void c6_ctrl_set_fan(uint8_t percent);
void c6_ctrl_reset_touch(void);

/** 最近一次 C6 上报的电池电量，未知返回 -1 */
int c6_ctrl_battery_percent(void);

#ifdef __cplusplus
}
#endif
