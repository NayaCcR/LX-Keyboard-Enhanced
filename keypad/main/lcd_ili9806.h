#pragma once

#include <stdint.h>
#include "esp_err.h"
#include "esp_lcd_types.h"

#define LCD_H_RES 480
#define LCD_V_RES 854

/**
 * @brief 复位并初始化 ILI9806，随后创建 RGB 面板（480x854 @ 29MHz）
 *
 * @param[out] out_panel 返回 RGB 面板句柄
 */
esp_err_t lcd_ili9806_init(esp_lcd_panel_handle_t *out_panel);

/**
 * @brief 设置背光亮度
 *
 * @param percent 0~100
 */
void lcd_backlight_set(uint8_t percent);
