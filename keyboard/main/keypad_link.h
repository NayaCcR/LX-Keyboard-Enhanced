#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_core.h"

/* 磁吸小键盘 I2C HID 与灯效同步链路（来自清秋）：
 * 主键盘作为 I2C 主机（复用电源总线 I2C0 @0x50），轮询读取小键盘 8 字节按键报文，
 * 并并入当前主键盘输入链路（USB / BLE / Wi-Fi / ESP-NOW / SLE）。 */
typedef void (*keypad_link_submit_t)(const lx_key_report_t *report);

esp_err_t keypad_link_start(keypad_link_submit_t submit);
bool keypad_link_attached(void);
uint32_t keypad_link_attach_epoch(void);

/* 大键盘 → 小键盘灯效同步。mode 为主键盘灯效编号(0..14)，h/s/v/speed 直接透传。
 * 未吸附或尚未启动时自动缓存，热插拔吸附后自动补发。 */
esp_err_t keypad_link_sync_lighting(uint8_t mode, uint8_t h, uint8_t s, uint8_t v, uint8_t speed);

/* 伪关机深度待机联动：待机时熄灭已吸附小键盘 RGB 并降频至 50 Hz 扫键（任意小键盘按键仍可 <20ms 唤醒主键盘）。 */
void keypad_link_set_standby(bool standby);
