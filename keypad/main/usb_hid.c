/*
 * 有线模式：P4 当 USB HID 键盘
 *
 * 有线时 RS2227 把 P4 的 D+/D- 挂到 HUB 的 P7 下行口，PC 通过 HUB 枚举到
 * 这个键盘。串口(115200)上敲的可打印字符直接转成按键发出去。
 */
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "tinyusb.h"
#include "class/hid/hid_device.h"

#include "usb_hid.h"

static const char *TAG = "hid";

#define KEY_RELEASE_MS 18

typedef struct {
    uint8_t modifier;
    uint8_t keycode;
} hid_key_t;

static QueueHandle_t s_key_q;

/* 按键在独立任务里发送，调用方（UI / 宏）不会被 18ms 的释放延时阻塞 */
static void hid_tx_task(void *arg)
{
    (void)arg;
    hid_key_t k;
    for (;;) {
        if (xQueueReceive(s_key_q, &k, portMAX_DELAY) != pdTRUE) {
            continue;
        }
        if (!tud_mounted() || !tud_hid_ready()) {
            continue;
        }
        uint8_t keys[6] = { k.keycode };
        if (!tud_hid_keyboard_report(0, k.modifier, keys)) {
            continue;
        }
        vTaskDelay(pdMS_TO_TICKS(KEY_RELEASE_MS));
        uint8_t none[6] = { 0 };
        tud_hid_keyboard_report(0, 0, none);
        vTaskDelay(pdMS_TO_TICKS(5));
    }
}

/* 标准 6 键无冲键盘报告描述符 */
static const uint8_t s_report_desc[] = { TUD_HID_REPORT_DESC_KEYBOARD() };

static const uint8_t s_config_desc[] = {
    TUD_CONFIG_DESCRIPTOR(1, 1, 0,
                          TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN, 0x00, 100),
    TUD_HID_DESCRIPTOR(0, 0, false, sizeof(s_report_desc), 0x81, 64, 1),
};

static const tusb_desc_device_t s_dev_desc = {
    .bLength            = sizeof(tusb_desc_device_t),
    .bDescriptorType    = TUSB_DESC_DEVICE,
    .bcdUSB             = 0x0200,
    .bDeviceClass       = TUSB_CLASS_UNSPECIFIED,
    .bDeviceSubClass    = 0,
    .bDeviceProtocol    = 0,
    .bMaxPacketSize0    = 64,
    .idVendor           = 0x303A,
    .idProduct          = 0x8A01,
    .bcdDevice          = 0x0100,
    .iManufacturer      = 1,
    .iProduct           = 2,
    .iSerialNumber      = 3,
    .bNumConfigurations = 1,
};

static const char *s_strings[] = {
    (const char[]){0x09, 0x04},   /* 0: English (0x0409) */
    "HubKeyboard",                /* 1: 厂商 */
    "ESP32-P4 HID Keyboard",      /* 2: 产品名，设备管理器里看到的就是它 */
    "P4HB0001",                   /* 3: 序列号 */
};

esp_err_t usb_hid_install(void)
{
    tinyusb_config_t cfg = {
        .port = TINYUSB_PORT_HIGH_SPEED_0,
        .phy = {
            .skip_setup = false,
            .self_powered = false,
            .vbus_monitor_io = -1,
        },
        .task = {
            .size = 4096,
            .priority = 5,
            .xCoreID = 0,
        },
        .descriptor = {
            .device = &s_dev_desc,
            .qualifier = NULL,
            .string = s_strings,
            .string_count = sizeof(s_strings) / sizeof(s_strings[0]),
            .full_speed_config = s_config_desc,
            .high_speed_config = s_config_desc,
        },
        .event_cb = NULL,
        .event_arg = NULL,
    };

    esp_err_t err = tinyusb_driver_install(&cfg);
    if (err == ESP_OK) {
        s_key_q = xQueueCreate(16, sizeof(hid_key_t));
        if (s_key_q == NULL) {
            ESP_LOGW(TAG, "HID 按键队列创建失败");
        } else {
            xTaskCreate(hid_tx_task, "hid_tx", 3072, NULL, 4, NULL);
        }
        ESP_LOGI(TAG, "TinyUSB HID 已启动，VID=303A PID=8A01");
    } else {
        ESP_LOGE(TAG, "TinyUSB 启动失败: %s", esp_err_to_name(err));
    }
    return err;
}

esp_err_t usb_hid_uninstall(void)
{
    return tinyusb_driver_uninstall();
}

bool usb_hid_mounted(void)
{
    return tud_mounted();
}

bool usb_hid_send_key(uint8_t modifier, uint8_t keycode)
{
    if (s_key_q == NULL || !tud_mounted() || !tud_hid_ready()) {
        return false;
    }
    hid_key_t k = { .modifier = modifier, .keycode = keycode };
    return xQueueSend(s_key_q, &k, 0) == pdTRUE;
}

/* ------------------------ TinyUSB HID 必需的回调 ------------------------ */
uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
    (void)instance;
    return s_report_desc;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t report_type,
                               uint8_t *buffer, uint16_t reqlen)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)reqlen;
    return 0;
}

void tud_hid_set_report_cb(uint8_t instance, uint8_t report_id,
                           hid_report_type_t report_type,
                           uint8_t const *buffer, uint16_t bufsize)
{
    (void)instance;
    (void)report_id;
    (void)report_type;
    (void)buffer;
    (void)bufsize;
}

bool usb_hid_send_char(char c)
{
    uint8_t mod = 0;
    uint8_t key = 0;

    if (c >= 'a' && c <= 'z') {
        key = (uint8_t)(HID_KEY_A + (c - 'a'));
    } else if (c >= 'A' && c <= 'Z') {
        key = (uint8_t)(HID_KEY_A + (c - 'A'));
        mod = KEYBOARD_MODIFIER_LEFTSHIFT;
    } else if (c >= '1' && c <= '9') {
        key = (uint8_t)(HID_KEY_1 + (c - '1'));
    } else if (c == '0') {
        key = HID_KEY_0;
    } else {
        switch (c) {
        case ' ':  key = HID_KEY_SPACE;     break;
        case '\r':
        case '\n': key = HID_KEY_ENTER;     break;
        case '\b': key = HID_KEY_BACKSPACE; break;
        case '\t': key = HID_KEY_TAB;       break;
        case '-':  key = HID_KEY_MINUS;     break;
        case '_':  key = HID_KEY_MINUS;     mod = KEYBOARD_MODIFIER_LEFTSHIFT; break;
        case '.':  key = HID_KEY_PERIOD;    break;
        case ',':  key = HID_KEY_COMMA;     break;
        case '/':  key = HID_KEY_SLASH;     break;
        default:   return false;
        }
    }
    return usb_hid_send_key(mod, key);
}
