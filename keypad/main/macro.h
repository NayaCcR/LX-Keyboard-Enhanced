#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*macro_broadcast_cb_t)(const char *event, const char *payload);

void macro_init(void);

/** 宏列表 JSON（数组）的副本，调用方负责 free()；无内存时返回 NULL */
char *macro_dup_json(void);

/** 覆盖保存宏列表 JSON */
esp_err_t macro_set_json(const char *json);

/** 播放宏：有线模式走 USB HID，无线模式通过 broadcast 回调发给上位机 */
void macro_play(const char *name);

void macro_set_broadcast_callback(macro_broadcast_cb_t cb);

#ifdef __cplusplus
}
#endif
