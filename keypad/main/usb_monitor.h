#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

typedef enum {
    USB_MON_EVT_ATTACH,
    USB_MON_EVT_DETACH,
} usb_mon_event_type_t;

typedef struct {
    usb_mon_event_type_t type;
    uint8_t dev_addr;
    uint8_t dev_class;
    uint8_t speed;          /* 1 = Full-Speed, 2 = High-Speed */
    uint16_t vid;
    uint16_t pid;
    char product[32];
} usb_mon_event_t;

typedef struct {
    uint8_t addr;
    uint8_t dev_class;
    uint8_t speed;
    uint16_t vid;
    uint16_t pid;
    char product[32];
} usb_mon_info_t;

/** 启动 USB Host（枚举接在 HUB 上的 U 盘 / 键鼠等），失败返回错误码 */
esp_err_t usb_monitor_start(void);

/** 非阻塞取事件，timeout_ms=0 表示立即返回 */
bool usb_monitor_get_event(usb_mon_event_t *out, uint32_t timeout_ms);

/** 当前已枚举设备数 */
int usb_monitor_device_count(void);

/** 复制当前设备列表，返回实际数量 */
int usb_monitor_get_devices(usb_mon_info_t *out, int max);
