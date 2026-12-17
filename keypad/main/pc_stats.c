#include "pc_stats.h"

#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static pc_stats_t s_stats;
static SemaphoreHandle_t s_lock;

static float get_num(cJSON *root, const char *key, float def)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(root, key);
    return cJSON_IsNumber(v) ? (float)v->valuedouble : def;
}

static void get_str(cJSON *root, const char *key, char *out, size_t len)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(root, key);
    if (cJSON_IsString(v) && v->valuestring) {
        strlcpy(out, v->valuestring, len);
    }
}

void pc_stats_init(void)
{
    s_lock = xSemaphoreCreateMutex();
}

void pc_stats_update_json(const char *json)
{
    cJSON *root = cJSON_Parse(json);
    if (root == NULL) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_stats.cpu_usage = get_num(root, "cpu", s_stats.cpu_usage);
    s_stats.mem_usage = get_num(root, "mem", s_stats.mem_usage);
    s_stats.gpu_usage = get_num(root, "gpu", s_stats.gpu_usage);
    s_stats.cpu_temp = (int)get_num(root, "cpu_temp", s_stats.cpu_temp);
    s_stats.gpu_temp = (int)get_num(root, "gpu_temp", s_stats.gpu_temp);
    s_stats.mem_used_mb = (int)get_num(root, "mem_used_mb", s_stats.mem_used_mb);
    s_stats.mem_total_mb = (int)get_num(root, "mem_total_mb", s_stats.mem_total_mb);
    s_stats.net_up_kbps = get_num(root, "net_up", s_stats.net_up_kbps);
    s_stats.net_down_kbps = get_num(root, "net_down", s_stats.net_down_kbps);
    get_str(root, "title", s_stats.media_title, sizeof(s_stats.media_title));
    get_str(root, "artist", s_stats.media_artist, sizeof(s_stats.media_artist));

    cJSON *playing = cJSON_GetObjectItemCaseSensitive(root, "playing");
    if (cJSON_IsBool(playing)) {
        s_stats.playing = cJSON_IsTrue(playing);
    }
    s_stats.valid = true;
    s_stats.updated = (int64_t)time(NULL);
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    cJSON_Delete(root);
}

void pc_stats_get(pc_stats_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    *out = s_stats;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}
