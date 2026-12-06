#pragma once
#include <stdint.h>
#include "esp_err.h"

/* 摇杆（V1 魔改硬件）：ADC 读取 5 向方向键。 */
typedef enum {
    ROCKER_NONE = 0,
    ROCKER_UP,
    ROCKER_DOWN,
    ROCKER_LEFT,
    ROCKER_RIGHT,
} rocker_dir_t;

esp_err_t bsp_rocker_init(void);
rocker_dir_t bsp_rocker_read(void);
