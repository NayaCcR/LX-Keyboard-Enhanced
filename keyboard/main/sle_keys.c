#include <string.h>
#include "sle_keys.h"
#include "board.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/i2c_master.h"

static const char *TAG = "sle_keys";

#define SLE_I2C_ADDR       0x08
#define SLE_CMD_KEY_REPORT 0x01
#define SLE_TASK_STACK     4096
#define SLE_TASK_PRIO      5

static i2c_master_dev_handle_t s_dev;
static QueueHandle_t s_queue;
static TaskHandle_t s_task;
static bool s_inited;

static void sle_i2c_task(void *arg)
{
    (void)arg;
    uint8_t last[8] = {0};
    while (s_inited) {
        uint8_t buf[8];
        if (xQueueReceive(s_queue, buf, pdMS_TO_TICKS(100)) != pdTRUE) {
            continue;
        }
        if (memcmp(buf, last, 8) == 0) {
            continue;
        }
        memcpy(last, buf, 8);

        /* [CMD_KEY_REPORT][modifier][reserved][key0..key5] */
        uint8_t tx[9];
        tx[0] = SLE_CMD_KEY_REPORT;
        memcpy(&tx[1], buf, 8);
        esp_err_t rc = ESP_ERR_TIMEOUT;
        if (board_power_bus_lock(50)) {
            rc = i2c_master_transmit(s_dev, tx, sizeof(tx), 100);
            board_power_bus_unlock();
        }
        if (rc != ESP_OK) {
            ESP_LOGW(TAG, "key report i2c failed");
        }
    }
    vTaskDelete(NULL);
}

esp_err_t sle_keys_start(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    i2c_master_bus_handle_t bus = board_power_bus();
    if (!bus) {
        return ESP_ERR_INVALID_STATE;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SLE_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (ret != ESP_OK) {
        return ret;
    }
    s_queue = xQueueCreate(1, 8);
    if (!s_queue) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
        return ESP_ERR_NO_MEM;
    }
    s_inited = true;
    if (xTaskCreate(sle_i2c_task, "sle_i2c", SLE_TASK_STACK, NULL, SLE_TASK_PRIO, &s_task) != pdPASS) {
        s_inited = false;
        vQueueDelete(s_queue); s_queue = NULL;
        i2c_master_bus_rm_device(s_dev); s_dev = NULL;
        return ESP_ERR_NO_MEM;
    }
    ESP_LOGI(TAG, "started (i2c 0x%02X)", SLE_I2C_ADDR);
    return ESP_OK;
}

void sle_keys_submit(const lx_key_report_t *report,uint32_t sequence,int64_t event_us)
{
    (void)sequence;
    (void)event_us;
    if (!s_inited || !s_queue) {
        return;
    }
    uint8_t buf[8];
    buf[0] = report->modifiers;
    buf[1] = report->reserved;
    memcpy(&buf[2], report->keys, 6);
    xQueueOverwrite(s_queue, buf);
}

void sle_consumer_submit(uint16_t usage)
{
    (void)usage; /* SLE 链路不支持消费类控制，忽略。 */
}

void sle_mouse_submit(const lx_mouse_sample_t *sample)
{
    (void)sample; /* SLE 链路不支持鼠标，忽略。 */
}

bool sle_keys_text_room(bool *pending)
{
    if (pending) *pending = false;
    return true;
}

void sle_keys_cancel_pending(void) {}
bool sle_keys_active(void) { return s_inited; }

void sle_keys_shutdown(void)
{
    if (!s_inited) {
        return;
    }
    s_inited = false;
    if (s_queue) {
        uint8_t dummy[8] = {0};
        xQueueOverwrite(s_queue, dummy);
        /* 等待任务退出（其 I2C 写超时最多 100ms，留足余量）。 */
        vTaskDelay(pdMS_TO_TICKS(150));
    }
    s_task = NULL;
    if (s_queue) {
        vQueueDelete(s_queue);
        s_queue = NULL;
    }
    if (s_dev) {
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }
    ESP_LOGI(TAG, "shutdown");
}
