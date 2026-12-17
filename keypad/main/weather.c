#include "weather.h"

#include <string.h>
#include <time.h>

#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "settings.h"
#include "wifi_manager.h"

static const char *TAG = "weather";

static weather_info_t s_info;
static SemaphoreHandle_t s_lock;
static volatile bool s_refresh;

const char *weather_code_text(int code)
{
    if (code == 0) return "晴";
    if (code == 1) return "少云";
    if (code == 2) return "多云";
    if (code == 3) return "阴";
    if (code == 45 || code == 48) return "雾";
    if (code >= 51 && code <= 57) return "毛毛雨";
    if (code >= 61 && code <= 67) return "雨";
    if (code >= 71 && code <= 77) return "雪";
    if (code >= 80 && code <= 82) return "阵雨";
    if (code >= 85 && code <= 86) return "阵雪";
    if (code >= 95) return "雷雨";
    return "未知";
}

static void fetch_once(void)
{
    const app_config_t *cfg = settings_get();
    char url[320];
    snprintf(url, sizeof(url),
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,weather_code,wind_speed_10m"
             "&timezone=auto",
             cfg->latitude, cfg->longitude);

    esp_http_client_config_t http = {
        .url = url,
        .method = HTTP_METHOD_GET,
        .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 2048,
    };
    esp_http_client_handle_t client = esp_http_client_init(&http);
    if (client == NULL) {
        return;
    }

    /*
     * 同样不能用 esp_http_client_perform()：它会把响应体读完丢弃，
     * 之后再 read_response 只会得到 0 字节。用分步写法保留响应体。
     */
    if (esp_http_client_open(client, 0) != ESP_OK) {
        ESP_LOGW(TAG, "weather open failed");
        esp_http_client_cleanup(client);
        return;
    }
    if (esp_http_client_fetch_headers(client) < 0) {
        ESP_LOGW(TAG, "weather fetch headers failed");
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return;
    }

    int status = esp_http_client_get_status_code(client);
    if (status != 200) {
        ESP_LOGW(TAG, "weather fetch failed (status %d)", status);
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return;
    }

    char *buf = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf == NULL) {
        esp_http_client_close(client);
        esp_http_client_cleanup(client);
        return;
    }
    int len = 0;
    while (len < 8191) {
        int r = esp_http_client_read(client, buf + len, 8191 - len);
        if (r <= 0) {
            break;
        }
        len += r;
    }
    esp_http_client_close(client);
    esp_http_client_cleanup(client);
    if (len <= 0) {
        heap_caps_free(buf);
        return;
    }
    buf[len] = 0;

    cJSON *root = cJSON_Parse(buf);
    heap_caps_free(buf);
    if (root == NULL) {
        return;
    }

    cJSON *cur = cJSON_GetObjectItemCaseSensitive(root, "current");
    if (cur) {
        cJSON *t = cJSON_GetObjectItemCaseSensitive(cur, "temperature_2m");
        cJSON *h = cJSON_GetObjectItemCaseSensitive(cur, "relative_humidity_2m");
        cJSON *w = cJSON_GetObjectItemCaseSensitive(cur, "wind_speed_10m");
        cJSON *c = cJSON_GetObjectItemCaseSensitive(cur, "weather_code");

        xSemaphoreTake(s_lock, portMAX_DELAY);
        s_info.temperature = t ? (float)t->valuedouble : 0;
        s_info.humidity = h ? (float)h->valuedouble : 0;
        s_info.wind_kmh = w ? (float)w->valuedouble : 0;
        s_info.code = c ? c->valueint : -1;
        strlcpy(s_info.city, cfg->weather_city, sizeof(s_info.city));
        strlcpy(s_info.desc, weather_code_text(s_info.code), sizeof(s_info.desc));
        s_info.valid = true;
        s_info.updated = (int64_t)time(NULL);
        xSemaphoreGive(s_lock);
    }
    cJSON_Delete(root);
    ESP_LOGI(TAG, "weather updated: %.1fC %s", s_info.temperature, s_info.desc);
}

static void weather_task(void *arg)
{
    (void)arg;
    int wait = 5000;
    while (1) {
        if (wifi_manager_connected()) {
            fetch_once();
            wait = 30 * 60 * 1000;
        } else {
            wait = 5000;
        }
        for (int i = 0; i < wait / 1000 && !s_refresh; i++) {
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        s_refresh = false;
    }
}

void weather_init(void)
{
    s_lock = xSemaphoreCreateMutex();
    xTaskCreate(weather_task, "weather", 12288, NULL, 2, NULL);
}

void weather_get(weather_info_t *out)
{
    if (out == NULL) {
        return;
    }
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    *out = s_info;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
}

void weather_refresh(void)
{
    s_refresh = true;
}
