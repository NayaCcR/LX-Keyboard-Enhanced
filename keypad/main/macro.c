#include "macro.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "storage.h"
#include "usb_hid.h"
#include "usb_role.h"

static const char *TAG = "macro";
static const char *PATH = "/storage/macros.json";

static char *s_json;
static SemaphoreHandle_t s_lock;
static macro_broadcast_cb_t s_broadcast;

static const char *DEFAULT_JSON =
    "["
    "{\"name\":\"复制\",\"steps\":[{\"mod\":1,\"key\":6,\"delay\":30}]},"
    "{\"name\":\"粘贴\",\"steps\":[{\"mod\":1,\"key\":25,\"delay\":30}]},"
    "{\"name\":\"剪切\",\"steps\":[{\"mod\":1,\"key\":27,\"delay\":30}]},"
    "{\"name\":\"撤销\",\"steps\":[{\"mod\":1,\"key\":29,\"delay\":30}]},"
    "{\"name\":\"保存\",\"steps\":[{\"mod\":1,\"key\":22,\"delay\":30}]},"
    "{\"name\":\"回车\",\"steps\":[{\"mod\":0,\"key\":40,\"delay\":30}]}"
    "]";

static void load_default(void)
{
    s_json = strdup(DEFAULT_JSON);
}

void macro_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_json = NULL;
    if (storage_ready()) {
        FILE *f = fopen(PATH, "r");
        if (f) {
            fseek(f, 0, SEEK_END);
            long len = ftell(f);
            fseek(f, 0, SEEK_SET);
            if (len > 0 && len < 16384) {
                s_json = heap_caps_malloc(len + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (s_json) {
                    size_t n = fread(s_json, 1, len, f);
                    s_json[n] = 0;
                }
            }
            fclose(f);
        }
    }
    if (s_json == NULL) {
        load_default();
        if (storage_ready()) {
            macro_set_json(s_json);
        }
    }
    ESP_LOGI(TAG, "macros ready");
}

char *macro_dup_json(void)
{
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    char *copy = strdup(s_json ? s_json : "[]");
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return copy;
}

esp_err_t macro_set_json(const char *json)
{
    if (json == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    cJSON *root = cJSON_Parse(json);
    if (root == NULL || !cJSON_IsArray(root)) {
        cJSON_Delete(root);
        return ESP_ERR_INVALID_ARG;
    }
    cJSON_Delete(root);

    char *copy = strdup(json);
    if (copy == NULL) {
        return ESP_ERR_NO_MEM;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    char *old = s_json;
    s_json = copy;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    heap_caps_free(old);

    if (storage_ready()) {
        FILE *f = fopen(PATH, "w");
        if (f) {
            fputs(json, f);
            fclose(f);
        }
    }
    return ESP_OK;
}

static void macro_play_task(void *arg)
{
    char *name = (char *)arg;
    char *json = macro_dup_json();
    cJSON *root = cJSON_Parse(json);
    free(json);
    if (root == NULL) {
        free(name);
        vTaskDelete(NULL);
        return;
    }

    cJSON *item = NULL;
    cJSON_ArrayForEach(item, root) {
        cJSON *n = cJSON_GetObjectItemCaseSensitive(item, "name");
        if (!cJSON_IsString(n) || strcmp(n->valuestring, name) != 0) {
            continue;
        }
        cJSON *steps = cJSON_GetObjectItemCaseSensitive(item, "steps");
        cJSON *step = NULL;
        cJSON_ArrayForEach(step, steps) {
            cJSON *m = cJSON_GetObjectItemCaseSensitive(step, "mod");
            cJSON *k = cJSON_GetObjectItemCaseSensitive(step, "key");
            cJSON *d = cJSON_GetObjectItemCaseSensitive(step, "delay");
            uint8_t mod = m ? (uint8_t)m->valueint : 0;
            uint8_t key = k ? (uint8_t)k->valueint : 0;
            int delay = d ? d->valueint : 30;
            if (key) {
                usb_hid_send_key(mod, key);
            }
            vTaskDelay(pdMS_TO_TICKS(delay > 0 ? delay : 10));
        }
        break;
    }
    cJSON_Delete(root);
    free(name);
    vTaskDelete(NULL);
}

void macro_play(const char *name)
{
    if (name == NULL) {
        return;
    }
    if (usb_role_get() == USB_ROLE_WIRED) {
        char *copy = strdup(name);
        if (copy) {
            xTaskCreate(macro_play_task, "macro", 4096, copy, 4, NULL);
        }
    } else if (s_broadcast) {
        s_broadcast("macro_play", name);
    }
}

void macro_set_broadcast_callback(macro_broadcast_cb_t cb)
{
    s_broadcast = cb;
}
