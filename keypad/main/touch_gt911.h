#pragma once

#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"

typedef struct {
    uint16_t x;
    uint16_t y;
    uint8_t id;
    uint8_t size;
} touch_point_t;

/** 初始化 GT911（自动探测 0x5D / 0x14 两个地址） */
esp_err_t gt911_init(void);

/** 是否已成功探测到触摸 IC */
bool gt911_ready(void);

/** 热更换在线复核：屏幕模块在位时返回 true（新插入时自动完成初始化），拔下后自动释放句柄并返回 false */
bool gt911_probe_online(void);

/** 读取当前触摸点，返回有效点数（0 表示无触摸） */
int gt911_read_points(touch_point_t *pts, int max_points);

/** GT911 内部配置的坐标量程（用于换算到屏幕坐标） */
uint16_t gt911_x_max(void);
uint16_t gt911_y_max(void);
