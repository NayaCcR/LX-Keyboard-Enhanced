#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    bool valid;
    float cpu_usage;
    float mem_usage;
    float gpu_usage;
    int cpu_temp;
    int gpu_temp;
    int mem_used_mb;
    int mem_total_mb;
    float net_up_kbps;
    float net_down_kbps;
    char media_title[64];
    char media_artist[64];
    bool playing;
    int64_t updated;
} pc_stats_t;

void pc_stats_init(void);

/** 由上位机 WebSocket 推送的 JSON 更新 */
void pc_stats_update_json(const char *json);

void pc_stats_get(pc_stats_t *out);

#ifdef __cplusplus
}
#endif
