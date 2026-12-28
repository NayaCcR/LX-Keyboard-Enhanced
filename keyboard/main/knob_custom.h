#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_core.h"
#include "hid_mouse.h"
#include "lx_protocol.h"

#define LX_KNOB_CFG_VERSION     1u
#define LX_KNOB_PRESET_COUNT    4u
#define LX_KNOB_TRIGGER_COUNT   5u
#define LX_KNOB_NAME_BYTES      12u
#define LX_KNOB_WIRE_BYTES      140u
#define LX_KNOB_TELEM_BYTES     22u

typedef enum {
    LX_KNOB_TRIG_CW       = 0,
    LX_KNOB_TRIG_CCW      = 1,
    LX_KNOB_TRIG_CLICK    = 2,
    LX_KNOB_TRIG_HOLD_CW  = 3,
    LX_KNOB_TRIG_HOLD_CCW = 4,
} lx_knob_trigger_t;

typedef enum {
    LX_KNOB_ACT_NONE     = 0,
    LX_KNOB_ACT_KEY      = 1, /* p0=modifiers, p1=hid_key, p2=pulses(1..4) */
    LX_KNOB_ACT_CONSUMER = 2, /* p0=usage_lo, p1=usage_hi */
    LX_KNOB_ACT_MOUSE    = 3, /* p0=0(wheel)/1(pan)/2(btn), p1=(int8_t)amount_or_mask */
    LX_KNOB_ACT_BUILTIN  = 4, /* p0=1..8(existing), 9(cycle_touch_bar_mode), 10(via_macro: p1=0..15) */
} lx_knob_action_kind_t;

/* 旋钮自定义按键触发模式（兼容 140 字节线协议 byte[3]）：
 *   0 = standard       : 常规独立模式（顺/逆/短按/按住旋转各自独立绑定）
 *   1 = wheel_click    : 轮盘选择 + 按压触发（旋转切换预设 0..3 并推送圆屏名称，短按触发主自定义按键）
 *   2 = wheel_ccw_fire : 右旋循环选择 + 左旋/按压触发（右旋切预设，左旋或短按直接触发主自定义按键） */
typedef enum {
    LX_KNOB_MODE_STANDARD       = 0,
    LX_KNOB_MODE_WHEEL_CLICK    = 1,
    LX_KNOB_MODE_WHEEL_CCW_FIRE = 2,
    LX_KNOB_MODE_COUNT          = 3,
} lx_knob_trigger_mode_t;

typedef struct {
    uint8_t kind;
    uint8_t p0;
    uint8_t p1;
    uint8_t p2;
} lx_knob_binding_t;

typedef struct {
    uint8_t haptic_profile;  /* 0..10 */
    uint8_t step_multiplier; /* 1..8 */
    char name[LX_KNOB_NAME_BYTES];
    lx_knob_binding_t triggers[LX_KNOB_TRIGGER_COUNT];
} lx_knob_preset_t;

typedef struct {
    uint8_t version;
    uint8_t flags;         /* bit0 = custom_mode_enabled */
    uint8_t active_preset; /* 0..3 */
    uint8_t trigger_mode;  /* lx_knob_trigger_mode_t: 0=standard, 1=wheel_click, 2=wheel_ccw_fire */
    lx_knob_preset_t presets[LX_KNOB_PRESET_COUNT];
} lx_knob_config_t;

typedef struct {
    void (*submit_key_report)(const lx_key_report_t *report);
    void (*submit_consumer)(uint16_t usage);
    void (*submit_mouse)(const lx_mouse_sample_t *sample);
    void (*play_macro)(uint8_t macro_id);
} lx_knob_callbacks_t;

esp_err_t knob_custom_init(const lx_knob_callbacks_t *cbs);
void knob_custom_sync_to_knob(void);
esp_err_t knob_custom_reset_defaults(void);

/* Encode / decode exact 140-byte wire payload for LX_V3_MSG_KNOB_REPLY / KNOB_SET. */
size_t knob_custom_encode_wire(uint8_t out[LX_KNOB_WIRE_BYTES]);
lx_v3_status_t knob_custom_save_wire(const uint8_t *data, size_t len);

/* Execute remote LX_V3_MSG_KNOB_ACTION (0x50 -> 0x51). */
lx_v3_status_t knob_custom_v3_action(const uint8_t *payload, size_t len, uint8_t reply_out[6]);

/* Handle incoming UART 0x12 HOST_MSG_KNOB_INPUT from the physical smart knob. */
esp_err_t knob_custom_on_uart_input(const uint8_t *payload, size_t len);

/* Handle incoming UART 0x13 HOST_MSG_KNOB_TELEMETRY (25 Hz live 0.1° shaft angle & step). */
esp_err_t knob_custom_on_uart_telemetry(const uint8_t *payload, size_t len);

/* Encode 15-byte live telemetry payload for LX_V3_MSG_KNOB_TELEM_REPLY (0x53). */
size_t knob_custom_encode_telemetry(uint8_t out[LX_KNOB_TELEM_BYTES]);
