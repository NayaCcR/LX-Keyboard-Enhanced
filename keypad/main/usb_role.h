#pragma once

typedef enum {
    USB_ROLE_WIRELESS = 0,   /* 无线：P4 是 HUB 的 Host，枚举下游设备 */
    USB_ROLE_WIRED    = 1,   /* 有线：P4 是 HID 键盘，挂 HUB 的 P7 口给 PC */
} usb_role_t;

/** 读取当前模式（软复位后保持，上电默认无线） */
usb_role_t usb_role_get(void);

/** 切换模式：写 RTC 保留内存 -> 通知 WS63 切 RS2227 -> 重启（不返回） */
void usb_role_switch(usb_role_t role) __attribute__((noreturn));
