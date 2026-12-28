#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LX_PACKET_MAX 250
#define LX_PAYLOAD_MAX 234

#define LX_PROTOCOL_V2 2
#define LX_PROTOCOL_V3 3
#define LX_V3_MINOR    0

/* LX v2 message types (preserved unchanged for compatibility). */
enum {
    LX_MSG_KEYBOARD=1, LX_MSG_ACK=2, LX_MSG_KEEPALIVE=3, LX_MSG_LED_STATE=4,
    LX_MSG_MOUSE=5, LX_MSG_CONSUMER=6, LX_MSG_HELLO=7, LX_MSG_RELEASE=8,
    LX_MSG_HOST_STATS=9, LX_MSG_TEXT=10, LX_MSG_CONFIG=11,
    LX_MSG_CONTROL=12, LX_MSG_CONTROL_REPLY=13, LX_MSG_SETUP=14, LX_MSG_SETUP_REPLY=15,
    LX_MSG_ACTIVATION=16, LX_MSG_ACTIVATION_REPLY=17,
    LX_MSG_CUSTOM_KEYS=18, LX_MSG_CUSTOM_KEYS_REPLY=19,
    LX_MSG_LIGHTING=20, LX_MSG_LIGHTING_REPLY=21,
    LX_MSG_POWER=22, LX_MSG_POWER_REPLY=23
};

/* LX v3 independent message types (wire version == 3). */
enum {
    LX_V3_MSG_INFO_GET         = 0x40,
    LX_V3_MSG_INFO_REPLY       = 0x41,
    LX_V3_MSG_STATUS_GET       = 0x42,
    LX_V3_MSG_STATUS_REPLY     = 0x43,
    LX_V3_MSG_BATTERY_GET      = 0x44,
    LX_V3_MSG_BATTERY_REPLY    = 0x45,
    LX_V3_MSG_MODE_SET         = 0x46,
    LX_V3_MSG_MODE_REPLY       = 0x47,
    LX_V3_MSG_BLE_STATUS_GET   = 0x48,
    LX_V3_MSG_BLE_STATUS_REPLY = 0x49,
    LX_V3_MSG_BLE_ACTION       = 0x4A,
    LX_V3_MSG_BLE_ACTION_REPLY = 0x4B,
    LX_V3_MSG_KNOB_GET         = 0x4C,
    LX_V3_MSG_KNOB_REPLY       = 0x4D,
    LX_V3_MSG_KNOB_SET         = 0x4E,
    LX_V3_MSG_KNOB_ACTION      = 0x50,
    LX_V3_MSG_KNOB_ACTION_REPLY= 0x51,
    LX_V3_MSG_KNOB_TELEM_GET   = 0x52,
    LX_V3_MSG_KNOB_TELEM_REPLY = 0x53,
    LX_V3_MSG_SCAN_DIAG_GET    = 0x54,
    LX_V3_MSG_SCAN_DIAG_REPLY  = 0x55,
    LX_V3_MSG_DIAG_LOG_GET     = 0x56,
    LX_V3_MSG_DIAG_LOG_REPLY   = 0x57,
    LX_V3_MSG_TYPING_STATS_GET = 0x58,
    LX_V3_MSG_TYPING_STATS_REPLY = 0x59,
    LX_V3_MSG_INPUT_CFG_GET    = 0x5A,
    LX_V3_MSG_INPUT_CFG_REPLY  = 0x5B,
    LX_V3_MSG_INPUT_CFG_SET    = 0x5C,
    LX_V3_MSG_KEYMAP_OP        = 0x5E,
    LX_V3_MSG_KEYMAP_REPLY     = 0x5F,
    LX_V3_MSG_TOUCH_CFG_GET    = 0x60,
    LX_V3_MSG_TOUCH_CFG_REPLY  = 0x61,
    LX_V3_MSG_TOUCH_CFG_SET    = 0x62,
    LX_V3_MSG_RESET_MODULE     = 0x64,
    LX_V3_MSG_RESET_MODULE_REPLY = 0x65,
    LX_V3_MSG_WIFI_GET         = 0x66,
    LX_V3_MSG_WIFI_SET         = 0x67,
    LX_V3_MSG_WIFI_REPLY       = 0x68,
    LX_V3_MSG_NOTIFY_CFG_GET   = 0x69,
    LX_V3_MSG_NOTIFY_CFG_SET   = 0x6A,
    LX_V3_MSG_NOTIFY_CFG_REPLY = 0x6B,
    LX_V3_MSG_OTA_CTRL         = 0x6C,
    LX_V3_MSG_OTA_REPLY        = 0x6D,
    LX_V3_MSG_ERROR_REPLY      = 0x7F,
};

/* Modular factory reset targets for LX_V3_MSG_RESET_MODULE (0x64). */
enum {
    LX_RESET_MOD_LIGHTING  = 1,
    LX_RESET_MOD_KEYMAP    = 2,
    LX_RESET_MOD_KNOB      = 3,
    LX_RESET_MOD_POWER     = 4,
    LX_RESET_MOD_TOUCH_BAR = 5,
    LX_RESET_MOD_INPUT     = 6,
    LX_RESET_MOD_ALL       = 0xFF,
};

/* Unified LX v3 reply status codes (always reply payload byte [0]). */
typedef enum {
    LX_V3_OK              = 0,
    LX_V3_ACCEPTED_REBOOT = 1,
    LX_V3_ERR_INVALID_ARG = 2,
    LX_V3_ERR_UNSUPPORTED = 3,
    LX_V3_ERR_BUSY        = 4,
    LX_V3_ERR_FAILED      = 5,
} lx_v3_status_t;

/* Device roles reported by LX_V3_MSG_INFO_REPLY. */
enum {
    LX_V3_ROLE_KEYBOARD = 0,
    LX_V3_ROLE_KNOB     = 1,
    LX_V3_ROLE_RECEIVER = 2,
};

/* Firmware flavor reported by LX_V3_MSG_INFO_REPLY. */
enum {
    LX_V3_FLAVOR_ORIGINAL = 0,
    LX_V3_FLAVOR_MODDED   = 1,
};

/* Capability bitmask reported by LX_V3_MSG_INFO_REPLY (uint32 LE). */
enum {
    LX_V3_CAP_BATTERY       = 1u << 0,
    LX_V3_CAP_BATTERY_EXACT = 1u << 1,
    LX_V3_CAP_SLE           = 1u << 2,
    LX_V3_CAP_USB_CDC_ONLY  = 1u << 3,
    LX_V3_CAP_BLE_MGMT      = 1u << 4,
    LX_V3_CAP_BLE_BAS       = 1u << 5,
    LX_V3_CAP_VOICE         = 1u << 6,
    LX_V3_CAP_LIGHTING      = 1u << 7,
    LX_V3_CAP_POWER_POLICY  = 1u << 8,
    LX_V3_CAP_CUSTOM_KEYS   = 1u << 9,
    LX_V3_CAP_KNOB_CTRL     = 1u << 10,
    LX_V3_CAP_HOT_SWITCH    = 1u << 11,
    LX_V3_CAP_DIAG_LOG      = 1u << 12,
    LX_V3_CAP_NKRO_EAGER    = 1u << 13,
    LX_V3_CAP_VIA_RAW       = 1u << 14,
    LX_V3_CAP_TYPING_HUD    = 1u << 15,
    LX_V3_CAP_TOUCH_BAR     = 1u << 16,
    LX_V3_CAP_KEYMAP_V3     = 1u << 17,
    LX_V3_CAP_WIFI_NET      = 1u << 18,
    LX_V3_CAP_OTA_WIRELESS  = 1u << 19,
};

/* Input transport modes. */
enum {
    LX_INPUT_USB     = 0,
    LX_INPUT_BLE     = 1,
    LX_INPUT_WIFI    = 2,
    LX_INPUT_ESPNOW  = 3,
    LX_INPUT_SLE     = 4,
    LX_INPUT_KEEP    = 0xFF,
};

/* USB role / output policies. */
typedef enum {
    LX_USB_POLICY_HID_CDC  = 0,
    LX_USB_POLICY_CDC_ONLY = 1,
    LX_USB_POLICY_HOST     = 2,
    LX_USB_POLICY_AUTO     = 3,
    LX_USB_POLICY_KEEP     = 0xFF,
} lx_usb_policy_t;

/* Battery source identifiers. */
enum {
    LX_V3_BATT_SRC_UNKNOWN = 0,
    LX_V3_BATT_SRC_INA219  = 1,
    LX_V3_BATT_SRC_SW6224  = 2,
};

#define LX_V3_UNKNOWN_U8   0xFFu
#define LX_V3_UNKNOWN_U32  0xFFFFFFFFu

/* BLE daily management constants. */
#define LX_V3_BLE_SLOT_COUNT    3u
#define LX_V3_BLE_NAME_MAX      24u

enum {
    LX_V3_BLE_OP_PAIRING_START  = 1,
    LX_V3_BLE_OP_SELECT_SLOT    = 2,
    LX_V3_BLE_OP_CLEAR_SLOT     = 3,
    LX_V3_BLE_OP_CLEAR_ALL      = 4,
    LX_V3_BLE_OP_DISCONNECT     = 5,
    LX_V3_BLE_OP_SET_POWER_MODE = 6,
    LX_V3_BLE_OP_SET_NAME       = 7,
};

enum {
    LX_V3_BLE_PWR_AUTO = 0,
    LX_V3_BLE_PWR_HIGH = 1,
    LX_V3_BLE_PWR_LOW  = 2,
};

typedef struct {
    uint8_t type;
    uint16_t length;
    uint32_t sequence, session;
    const uint8_t *payload;
    uint8_t version;
} lx_packet_t;

size_t lx_packet_encode_version(uint8_t *out, size_t capacity, uint8_t version, uint8_t type,
                                uint32_t sequence, uint32_t session,
                                const void *payload, uint16_t length);
size_t lx_packet_encode(uint8_t *out, size_t capacity, uint8_t type, uint32_t sequence,
                        uint32_t session, const void *payload, uint16_t length);
size_t lx_packet_encode_v3(uint8_t *out, size_t capacity, uint8_t type, uint32_t sequence,
                           uint32_t session, const void *payload, uint16_t length);

bool lx_packet_decode(const uint8_t *data, size_t length, lx_packet_t *out);
bool lx_packet_decode_v3(const uint8_t *data, size_t length, lx_packet_t *out);
bool lx_packet_decode_any(const uint8_t *data, size_t length, lx_packet_t *out);

typedef struct { uint8_t bytes[LX_PACKET_MAX]; size_t length; } lx_stream_t;
typedef void (*lx_packet_callback_t)(const lx_packet_t *packet, void *arg);

/* Strict v2 stream decoder (unchanged behavior for legacy input/link transports). */
void lx_stream_feed(lx_stream_t *stream, const uint8_t *data, size_t length,
                    lx_packet_callback_t callback, void *arg);
/* Dual v2/v3 stream decoder for management transports (USB CDC, BLE v3 GATT). */
void lx_stream_feed_any(lx_stream_t *stream, const uint8_t *data, size_t length,
                        lx_packet_callback_t callback, void *arg);

unsigned lx_protocol_selftest(void);
