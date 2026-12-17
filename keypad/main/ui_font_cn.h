#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 取一个字符的点阵；ASCII 为 8x16，中文为 16x16。找不到返回 false */
bool ui_font_get(uint32_t cp, const uint8_t **bmp, int *w, int *h);

#ifdef __cplusplus
}
#endif
