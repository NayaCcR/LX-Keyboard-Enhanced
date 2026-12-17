#pragma once

#include "esp_lcd_panel_ops.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化 UI 并启动刷新/触摸任务（panel 需已初始化） */
void ui_init(esp_lcd_panel_handle_t panel);

/** 重新加载 /storage/bg.raw 背景 */
void ui_reload_background(void);

#ifdef __cplusplus
}
#endif
