#include <stdbool.h>
#include "app_timer.h"
#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "driver/gptimer.h"
#include "esp_log.h"

static const char *TAG = "app_timer";
static gptimer_handle_t s_timer;
static SemaphoreHandle_t s_scan_sem;

static bool IRAM_ATTR app_timer_gptimer_cb(gptimer_handle_t timer, const gptimer_alarm_event_data_t *edata, void *user_data)
{
    (void)timer;
    (void)edata;
    (void)user_data;
    BaseType_t higher_prio = pdFALSE;
    xSemaphoreGiveFromISR(s_scan_sem, &higher_prio);
    return higher_prio == pdTRUE;
}

void keyboard_timer_wait_scan(uint32_t timeout_ms)
{
    xSemaphoreTake(s_scan_sem, pdMS_TO_TICKS(timeout_ms));
}

void keyboard_timer_wake_scan(void)
{
    if (s_scan_sem) {
        xSemaphoreGive(s_scan_sem);
    }
}

esp_err_t app_timer_init_us(uint64_t alarm_us)
{
    gptimer_config_t cfg = {
        .clk_src = GPTIMER_CLK_SRC_XTAL,
        .direction = GPTIMER_COUNT_UP,
        .resolution_hz = 1000000, /* 1 MHz -> 1 tick = 1 us (XTAL invariant across DFS) */
    };
    esp_err_t ret = gptimer_new_timer(&cfg, &s_timer);
    if (ret != ESP_OK) {
        return ret;
    }
    gptimer_set_raw_count(s_timer, 0);

    gptimer_event_callbacks_t cbs = {
        .on_alarm = app_timer_gptimer_cb,
    };
    ret = gptimer_register_event_callbacks(s_timer, &cbs, NULL);
    if (ret != ESP_OK) {
        gptimer_del_timer(s_timer);
        s_timer = NULL;
        return ret;
    }

    s_scan_sem = xSemaphoreCreateBinary();
    if (!s_scan_sem) {
        gptimer_del_timer(s_timer);
        s_timer = NULL;
        return ESP_ERR_NO_MEM;
    }
    xSemaphoreGive(s_scan_sem);

    /* GPTimer 状态机：INIT -> ENABLE 后才能 start，否则 start 返回 ESP_ERR_INVALID_STATE */
    ret = gptimer_enable(s_timer);
    if (ret != ESP_OK) {
        gptimer_del_timer(s_timer);
        s_timer = NULL;
        return ret;
    }

    ret = app_timer_set_period_us(alarm_us);
    if (ret != ESP_OK) {
        return ret;
    }
    ESP_LOGI(TAG, "scan timer initialized");
    return ESP_OK;
}

esp_err_t app_timer_set_period_us(uint64_t alarm_us)
{
    if (!s_timer) {
        return ESP_ERR_INVALID_STATE;
    }
    gptimer_stop(s_timer);
    gptimer_set_raw_count(s_timer, 0);

    gptimer_alarm_config_t alarm = {
        .alarm_count = alarm_us,
        .reload_count = 0,
        .flags.auto_reload_on_alarm = true,
    };
    esp_err_t ret = gptimer_set_alarm_action(s_timer, &alarm);
    if (ret != ESP_OK) {
        gptimer_start(s_timer);
        return ret;
    }
    return gptimer_start(s_timer);
}

esp_err_t app_timer_start(void)
{
    return s_timer ? gptimer_start(s_timer) : ESP_ERR_INVALID_STATE;
}

esp_err_t app_timer_stop(void)
{
    return s_timer ? gptimer_stop(s_timer) : ESP_ERR_INVALID_STATE;
}

esp_err_t app_timer_deinit(void)
{
    if (!s_timer) {
        return ESP_ERR_INVALID_STATE;
    }
    esp_err_t ret = gptimer_disable(s_timer);
    if (ret == ESP_OK) {
        ret = gptimer_del_timer(s_timer);
    }
    s_timer = NULL;
    return ret;
}
