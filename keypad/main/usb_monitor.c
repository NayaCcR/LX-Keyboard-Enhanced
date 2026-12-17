/*
 * USB Host 设备枚举监视
 *
 * HUB(CH637X) 的上游接 P4 的 USB 2.0 HS，固件作为 Host 枚举插在 HUB 下游口
 * 的 U 盘 / 键盘 / 鼠标等设备，把 VID/PID/速度通过队列交给 UI 显示。
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include <string.h>
#include "esp_log.h"
#include "esp_check.h"

#include "usb/usb_host.h"
#include "usb/usb_types_stack.h"

#include "usb_monitor.h"

static const char *TAG = "usb";

#define MAX_DEV_ADDR 128
#define EVT_QUEUE_LEN 8

static QueueHandle_t s_evt_q;
static usb_host_client_handle_t s_client;
static usb_device_handle_t s_devs[MAX_DEV_ADDR];
static usb_mon_info_t s_info[MAX_DEV_ADDR];
static volatile int s_count;
static SemaphoreHandle_t s_lock;

/* UTF-16LE 字符串描述符 -> ASCII（非 ASCII 一律用 '?'） */
static void utf16_to_ascii(const usb_str_desc_t *sd, char *out, size_t out_len)
{
    out[0] = '\0';
    if (sd == NULL || out_len == 0 || sd->bLength < 2) {
        return;
    }
    size_t n = (sd->bLength - 2) / 2;
    if (n > out_len - 1) {
        n = out_len - 1;
    }
    for (size_t i = 0; i < n; i++) {
        uint16_t c = sd->wData[i];
        out[i] = (c >= 0x20 && c < 0x7F) ? (char)c : '?';
    }
    out[n] = '\0';
}

static void push_event(const usb_mon_event_t *evt)
{
    if (s_evt_q != NULL) {
        xQueueSend(s_evt_q, evt, 0);
    }
}

static void client_callback(const usb_host_client_event_msg_t *msg, void *arg)
{
    if (msg->event == USB_HOST_CLIENT_EVENT_NEW_DEV) {
        uint8_t addr = msg->new_dev.address;
        usb_device_handle_t dev = NULL;
        if (usb_host_device_open(s_client, addr, &dev) != ESP_OK) {
            ESP_LOGE(TAG, "device open failed, addr=%d", addr);
            return;
        }

        usb_mon_event_t e = {
            .type = USB_MON_EVT_ATTACH,
            .dev_addr = addr,
        };

        const usb_device_desc_t *dd = NULL;
        if (usb_host_get_device_descriptor(dev, &dd) == ESP_OK && dd != NULL) {
            e.vid = dd->idVendor;
            e.pid = dd->idProduct;
            e.dev_class = dd->bDeviceClass;
        }

        usb_device_info_t info = {0};
        if (usb_host_device_info(dev, &info) == ESP_OK) {
            e.speed = (info.speed == USB_SPEED_HIGH) ? 2 : 1;
            utf16_to_ascii(info.str_desc_product, e.product, sizeof(e.product));
        }

        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
        }
        if (addr < MAX_DEV_ADDR) {
            s_devs[addr] = dev;
            s_info[addr].addr = addr;
            s_info[addr].dev_class = e.dev_class;
            s_info[addr].speed = e.speed;
            s_info[addr].vid = e.vid;
            s_info[addr].pid = e.pid;
            memcpy(s_info[addr].product, e.product, sizeof(s_info[addr].product));
        }
        s_count++;
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }

        ESP_LOGI(TAG, "+ addr=%d VID=%04X PID=%04X class=%02X %s \"%s\"",
                 addr, e.vid, e.pid, e.dev_class, e.speed == 2 ? "HS" : "FS", e.product);
        push_event(&e);

    } else if (msg->event == USB_HOST_CLIENT_EVENT_DEV_GONE) {
        usb_host_device_close(s_client, msg->dev_gone.dev_hdl);
        if (s_lock) {
            xSemaphoreTake(s_lock, portMAX_DELAY);
        }
        for (int i = 0; i < MAX_DEV_ADDR; i++) {
            if (s_devs[i] == msg->dev_gone.dev_hdl) {
                s_devs[i] = NULL;
                memset(&s_info[i], 0, sizeof(s_info[i]));
                break;
            }
        }
        if (s_count > 0) {
            s_count--;
        }
        if (s_lock) {
            xSemaphoreGive(s_lock);
        }
        usb_mon_event_t e = { .type = USB_MON_EVT_DETACH };
        ESP_LOGI(TAG, "- device gone, remain=%d", s_count);
        push_event(&e);
    }
}

static void lib_task(void *arg)
{
    while (1) {
        uint32_t flags = 0;
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

static void client_task(void *arg)
{
    while (1) {
        usb_host_client_handle_events(s_client, portMAX_DELAY);
    }
}

esp_err_t usb_monitor_start(void)
{
    s_lock = xSemaphoreCreateMutex();
    s_evt_q = xQueueCreate(EVT_QUEUE_LEN, sizeof(usb_mon_event_t));
    if (s_evt_q == NULL) {
        return ESP_ERR_NO_MEM;
    }

    usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        .intr_flags = ESP_INTR_FLAG_LEVEL1,
    };
    ESP_RETURN_ON_ERROR(usb_host_install(&host_cfg), TAG, "usb_host_install failed");

    xTaskCreate(lib_task, "usb_lib", 4096, NULL, 5, NULL);

    usb_host_client_config_t client_cfg = {
        .is_synchronous = false,
        .max_num_event_msg = 5,
        .async = {
            .client_event_callback = client_callback,
            .callback_arg = NULL,
        },
    };
    ESP_RETURN_ON_ERROR(usb_host_client_register(&client_cfg, &s_client), TAG,
                        "client register failed");

    xTaskCreate(client_task, "usb_client", 6144, NULL, 5, NULL);

    ESP_LOGI(TAG, "USB host started");
    return ESP_OK;
}

bool usb_monitor_get_event(usb_mon_event_t *out, uint32_t timeout_ms)
{
    if (s_evt_q == NULL || out == NULL) {
        return false;
    }
    return xQueueReceive(s_evt_q, out, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}

int usb_monitor_device_count(void)
{
    int count;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    count = s_count;
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return count;
}

int usb_monitor_get_devices(usb_mon_info_t *out, int max)
{
    if (out == NULL || max <= 0) {
        return 0;
    }
    int n = 0;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    for (int i = 0; i < MAX_DEV_ADDR && n < max; i++) {
        if (s_devs[i] != NULL) {
            out[n++] = s_info[i];
        }
    }
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    return n;
}
