#include <stdio.h>
#include <string.h>
#include "esp_mac.h"
#include "tinyusb.h"
#include "tusb_cdc_acm.h"
#include "bringup_usb.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

static const char *s_role;
static char s_serial[40];
static lx_stream_t s_stream;
static lx_packet_callback_t s_handler;
static void *s_handler_arg;
static bool s_started;
static bool s_hid_enabled;
static bool s_raw_hid_active;
static SemaphoreHandle_t s_tx_lock;
static bringup_usb_raw_hid_cb_t s_raw_hid_cb;

void bringup_usb_set_handler(lx_packet_callback_t handler, void *arg)
{
    s_handler = handler;
    s_handler_arg = arg;
}

void bringup_usb_set_raw_hid_handler(bringup_usb_raw_hid_cb_t cb)
{
    s_raw_hid_cb = cb;
}

void bringup_usb_on_raw_hid_rx(const uint8_t *data, uint16_t length)
{
    if (s_raw_hid_cb && data && length) {
        s_raw_hid_cb(data, length);
    }
}

bool bringup_usb_raw_hid_send(const uint8_t data[32])
{
#if CFG_TUD_HID >= 2
    if (!s_started || !s_raw_hid_active || !tud_mounted() || !data) return false;
    return tud_hid_n_report(1, 0, data, 32);
#else
    (void)data;
    return false;
#endif
}

bool bringup_usb_raw_hid_supported(void)
{
    return s_started && s_raw_hid_active;
}

static bool write_cdc_frame(const uint8_t *bytes, size_t n)
{
    if (!s_started || !n) return false;
    if (s_tx_lock && xSemaphoreTake(s_tx_lock, pdMS_TO_TICKS(100)) != pdTRUE) return false;
    bool ok = s_started &&
              tinyusb_cdcacm_write_queue(TINYUSB_CDC_ACM_0, bytes, n) == n &&
              tinyusb_cdcacm_write_flush(TINYUSB_CDC_ACM_0, 0) == ESP_OK;
    if (s_tx_lock) xSemaphoreGive(s_tx_lock);
    return ok;
}

bool bringup_usb_packet(uint8_t type, uint32_t sequence, const void *payload, uint16_t length)
{
    uint8_t bytes[LX_PACKET_MAX];
    size_t n = lx_packet_encode(bytes, sizeof(bytes), type, sequence, 0, payload, length);
    return write_cdc_frame(bytes, n);
}

bool bringup_usb_packet_v3(uint8_t type, uint32_t sequence, uint32_t session,
                           const void *payload, uint16_t length)
{
    uint8_t bytes[LX_PACKET_MAX];
    size_t n = lx_packet_encode_v3(bytes, sizeof(bytes), type, sequence, session, payload, length);
    return write_cdc_frame(bytes, n);
}

static void packet_received(const lx_packet_t *packet, void *arg)
{
    (void)arg;
    if (packet->version == LX_PROTOCOL_V2 && packet->type == LX_MSG_HELLO) {
        bringup_usb_packet(LX_MSG_HELLO, packet->sequence, s_role, strlen(s_role));
    } else if (s_handler) {
        s_handler(packet, s_handler_arg);
    }
}

static tusb_desc_device_t s_device = {
    .bLength = sizeof(tusb_desc_device_t), .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200, .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON, .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE, .idVendor = 0x303a,
    .bcdDevice = 0x0100, .iManufacturer = 1, .iProduct = 2,
    .iSerialNumber = 3, .bNumConfigurations = 1,
};

static const char *s_strings[] = {
    (const char[]){0x09, 0x04}, "LX Development", NULL,
    s_serial, "LX input", "LX diagnostics", "LX VIA RawHID"
};

/* BLE HID descriptor (Report IDs 1=6KRO, 2=Mouse, 3=Consumer; kept unchanged for pairing compat). */
static const uint8_t s_hid_ble[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
    /* Eight buttons, relative signed X/Y/wheel/pan; report payload stays 5 bytes. */
    0x05,0x01,0x09,0x02,0xa1,0x01,0x85,0x02,0x09,0x01,0xa1,0x00,
    0x05,0x09,0x19,0x01,0x29,0x08,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x08,0x81,0x02,
    0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x03,0x81,0x06,
    0x05,0x0c,0x0a,0x38,0x02,0x95,0x01,0x81,0x06,0xc0,0xc0,
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(3)),
};

/* USB HID descriptor adds Report ID 4 (120-key bitmap NKRO, 0 extra endpoints). */
static const uint8_t s_hid_usb[] = {
    TUD_HID_REPORT_DESC_KEYBOARD(HID_REPORT_ID(1)),
    0x05,0x01,0x09,0x02,0xa1,0x01,0x85,0x02,0x09,0x01,0xa1,0x00,
    0x05,0x09,0x19,0x01,0x29,0x08,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x08,0x81,0x02,
    0x05,0x01,0x09,0x30,0x09,0x31,0x09,0x38,0x15,0x81,0x25,0x7f,0x75,0x08,0x95,0x03,0x81,0x06,
    0x05,0x0c,0x0a,0x38,0x02,0x95,0x01,0x81,0x06,0xc0,0xc0,
    TUD_HID_REPORT_DESC_CONSUMER(HID_REPORT_ID(3)),
    /* Report ID 4: NKRO bitmap (1 byte modifiers + 15 bytes usages 0x00..0x77 = 16-byte payload). */
    0x05,0x01,0x09,0x06,0xa1,0x01,0x85,0x04,
    0x05,0x07,0x19,0xe0,0x29,0xe7,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x08,0x81,0x02,
    0x19,0x00,0x29,0x77,0x15,0x00,0x25,0x01,0x75,0x01,0x95,0x78,0x81,0x02,
    0xc0,
};

#if CFG_TUD_HID >= 2
/* VIA Raw HID descriptor: Usage Page 0xFF60, Usage 0x61, 32-byte IN/OUT on EP 0x84/0x04. */
static const uint8_t s_hid_raw[] = {
    0x06,0x60,0xff, 0x09,0x61, 0xa1,0x01,
    0x09,0x62, 0x15,0x00, 0x26,0xff,0x00, 0x95,0x20, 0x75,0x08, 0x81,0x02,
    0x09,0x63, 0x15,0x00, 0x26,0xff,0x00, 0x95,0x20, 0x75,0x08, 0x91,0x02,
    0xc0,
};
#define CONFIG_LEN_VIA (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN + TUD_CDC_DESC_LEN + TUD_HID_INOUT_DESC_LEN)
static const uint8_t s_configuration_via[] = {
    TUD_CONFIG_DESCRIPTOR(1, 4, 0, CONFIG_LEN_VIA, 0, 100),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_usb), 0x81, 32, 1),
    TUD_CDC_DESCRIPTOR(1, 5, 0x82, 8, 0x03, 0x83, 64),
    TUD_HID_INOUT_DESCRIPTOR(3, 6, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_raw), 0x04, 0x84, 32, 1),
};
#endif

#define CONFIG_LEN (TUD_CONFIG_DESC_LEN + TUD_HID_DESC_LEN + TUD_CDC_DESC_LEN)
static const uint8_t s_configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, 3, 0, CONFIG_LEN, 0, 100),
    TUD_HID_DESCRIPTOR(0, 4, HID_ITF_PROTOCOL_NONE, sizeof(s_hid_usb), 0x81, 32, 1),
    TUD_CDC_DESCRIPTOR(1, 5, 0x82, 8, 0x03, 0x83, 64),
};

uint8_t const *tud_hid_descriptor_report_cb(uint8_t instance)
{
#if CFG_TUD_HID >= 2
    if (instance == 1) return s_hid_raw;
#else
    (void)instance;
#endif
    return s_hid_usb;
}

const uint8_t *bringup_hid_descriptor(uint16_t *length)
{
    *length = sizeof(s_hid_ble);
    return s_hid_ble;
}

uint16_t tud_hid_get_report_cb(uint8_t instance, uint8_t report_id,
                               hid_report_type_t type, uint8_t *buffer, uint16_t length)
{
    (void)instance; (void)report_id; (void)type; (void)buffer; (void)length;
    return 0;
}

static void cdc_rx(int itf, cdcacm_event_t *event)
{
    (void)event;
    uint8_t bytes[64];
    size_t count;
    if (tinyusb_cdcacm_read(itf, bytes, sizeof(bytes), &count) != ESP_OK || count == 0) return;
    if (count && bytes[0] == '?') {
        char reply[120];
        int length = snprintf(reply, sizeof(reply), "LX_DEV role=%s usb=%s\n",
                              s_role, s_hid_enabled ? "device" : "cdc_only");
        write_cdc_frame((const uint8_t *)reply, (size_t)length);
    } else {
        lx_stream_feed_any(&s_stream, bytes, count, packet_received, NULL);
    }
}

esp_err_t bringup_usb_start_ex(bool receiver, bool cdc_only)
{
    if (s_started) return ESP_OK;
    uint8_t mac[6];
    ESP_ERROR_CHECK(esp_read_mac(mac, ESP_MAC_WIFI_STA));
    if (!s_tx_lock) {
        s_tx_lock = xSemaphoreCreateMutex();
        if (!s_tx_lock) return ESP_ERR_NO_MEM;
    }
    s_role = receiver ? "receiver" : "keyboard";
    s_hid_enabled = !cdc_only;
    s_stream.length = 0;
    s_device.idProduct = receiver ? 0x4002 : 0x4001;
#if CFG_TUD_HID >= 2
    s_raw_hid_active = !receiver;
    s_device.bcdDevice = s_raw_hid_active ? 0x0200 : 0x0100;
    const uint8_t *cfg_desc = s_raw_hid_active ? s_configuration_via : s_configuration;
#else
    s_raw_hid_active = false;
    s_device.bcdDevice = 0x0100;
    const uint8_t *cfg_desc = s_configuration;
#endif
    s_strings[2] = receiver ? "LX Receiver Dev" : "LX Keyboard Dev";
    snprintf(s_serial, sizeof(s_serial), "LX%sDEV%02X%02X%02X%02X%02X%02X",
             receiver ? "RX" : "KB", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
    /* Keep the composite descriptor identical across wired and wireless-CDC modes
     * so Windows usbccgp.sys never sees an interface-count mismatch on 0x303A:0x4001.
     * In cdc_only mode usb_keys_set_active(false) silences HID while CDC + VIA stay alive. */
    tinyusb_config_t usb = {
        .device_descriptor = &s_device,
        .string_descriptor = s_strings,
        .string_descriptor_count = sizeof(s_strings) / sizeof(s_strings[0]),
        .configuration_descriptor = cfg_desc,
    };
    esp_err_t result = tinyusb_driver_install(&usb);
    if (result != ESP_OK) return result;
    tinyusb_config_cdcacm_t cdc = {
        .usb_dev = TINYUSB_USBDEV_0,
        .cdc_port = TINYUSB_CDC_ACM_0,
        .callback_rx = cdc_rx,
    };
    result = tusb_cdc_acm_init(&cdc);
    if (result == ESP_OK) {
        s_started = true;
    } else {
        (void)tinyusb_driver_uninstall();
    }
    return result;
}

esp_err_t bringup_usb_start(bool receiver)
{
    return bringup_usb_start_ex(receiver, false);
}

esp_err_t bringup_usb_stop(void)
{
    if (!s_started) return ESP_OK;
    if (s_tx_lock) xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    s_started = false;
    s_hid_enabled = false;
    s_stream.length = 0;
    if (s_tx_lock) xSemaphoreGive(s_tx_lock);
    tud_disconnect();
    (void)tusb_cdc_acm_deinit(TINYUSB_CDC_ACM_0);
    return tinyusb_driver_uninstall();
}

void bringup_usb_connect(void)
{
    if (s_started) tud_connect();
}

void bringup_usb_disconnect(void)
{
    if (s_started) tud_disconnect();
}

bool bringup_usb_mounted(void) { return s_started && tud_mounted(); }
bool bringup_usb_suspended(void) { return s_started && tud_suspended(); }
bool bringup_usb_hid_enabled(void) { return s_started && s_hid_enabled; }
void bringup_usb_set_hid_enabled(bool enabled) { if (s_started) s_hid_enabled = enabled; }
bool bringup_usb_cdc_active(void) { return s_started; }
