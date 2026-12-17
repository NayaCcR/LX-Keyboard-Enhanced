#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    float temperature;
    float humidity;
    float wind_kmh;
    int code;
    char city[32];
    char desc[24];
    int64_t updated;
} weather_info_t;

void weather_init(void);

/** 复制最近一次天气数据 */
void weather_get(weather_info_t *out);

/** 立即刷新一次（异步，不阻塞） */
void weather_refresh(void);

/** WMO 天气代码 -> 中文 */
const char *weather_code_text(int code);

#ifdef __cplusplus
}
#endif
