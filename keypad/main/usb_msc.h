#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 在 usb_monitor_start() 之后调用，挂载 U 盘到 /usb */
esp_err_t usb_msc_start(void);

bool usb_msc_mounted(void);

uint64_t usb_msc_total_bytes(void);

/** U 盘产品名（失败返回 "USB"） */
const char *usb_msc_name(void);

#ifdef __cplusplus
}
#endif
