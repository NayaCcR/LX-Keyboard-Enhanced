#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 挂载 flash 上的 FAT 分区到 /storage（首次启动自动格式化） */
esp_err_t storage_init(void);

bool storage_ready(void);

#ifdef __cplusplus
}
#endif
