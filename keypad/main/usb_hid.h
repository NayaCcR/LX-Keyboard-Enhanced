#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

/** 安装 TinyUSB HID 键盘（占用 2.0 HS 口，需先确保 USB Host 未运行） */
esp_err_t usb_hid_install(void);

/** 卸载，释放 USB 控制器 */
esp_err_t usb_hid_uninstall(void);

/** 是否已被主机枚举 */
bool usb_hid_mounted(void);

/** 发一个按键（按下+抬起），失败返回 false */
bool usb_hid_send_key(uint8_t modifier, uint8_t keycode);

/** ASCII 字符转 HID 键值并发送，串口输入直接用这个 */
bool usb_hid_send_char(char c);
