#pragma once
#include <stdbool.h>
#include <stdint.h>

#define LX_SCAN_BYTES 11
#define LX_KEY_COUNT 88
#define LX_DEBOUNCE_US 5000U
#define LX_CUSTOM_KEY_COUNT 2
#define LX_CUSTOM_POWER_PREVIEW 0
/* 虚拟动作：切换键盘环形电量条显示 / 切换触摸条横滑模式，不产生 HID 输入。 */
#define LX_CUSTOM_BATTERY_TOGGLE 0x01
#define LX_CUSTOM_TOUCH_MODE     0x02
/* VIA 专属功能键码：循环切换触摸条横滑模式（关闭 / 水平滚轮 / 音量 / 背光亮度）。 */
#define LX_KC_TOUCH_MODE_NEXT    0x7800u
#define LX_KC_TOUCH_MODE_PREV    0x7801u
#define LX_NKRO_BITS_BYTES 15u

typedef struct {
    uint8_t modifiers;
    uint8_t reserved;
    uint8_t keys[6];
} lx_key_report_t;

typedef struct {
    uint8_t modifiers;
    uint8_t bits[LX_NKRO_BITS_BYTES]; /* 120-key bitmap for HID usages 0x00..0x77 */
} lx_nkro_report_t;

/* Optional dynamic keymap hook (used by built-in VIA 4-layer keymap engine).
 * Returns QMK/VIA 16-bit keycode for (raw_bit, fn_held); return 0xFFFF to fall back to built-in map. */
typedef uint16_t (*lx_keymap_lookup_fn_t)(uint8_t raw_bit, bool fn_held, void *arg);

typedef struct {
    uint8_t candidate[LX_SCAN_BYTES], stable[LX_SCAN_BYTES];
    uint8_t prev_stable[LX_SCAN_BYTES], pressed_edges[LX_SCAN_BYTES];
    uint8_t lockout[LX_KEY_COUNT];
    uint32_t changed_at[LX_KEY_COUNT];
    lx_key_report_t report;
    lx_nkro_report_t nkro_report;
    bool extra_keys, fn, ptt, power_preview, battery_toggle, v1_top_row, eager_press;
    uint8_t custom_keys[LX_CUSTOM_KEY_COUNT],held_custom_keys[LX_CUSTOM_KEY_COUNT];
    /* FN+1..5 组合：mode_request 为 0..4 时请求切换（USB/BLE/Wi-Fi/ESP-NOW/SLE），0xFF 表示无请求。 */
    uint8_t mode_combo,mode_latched,mode_request;
    /* FN+Q/W/E 组合：ble_slot_request 为 0..2 时一键直达蓝牙槽位 #1..#3，0xFF 表示无请求。 */
    uint8_t slot_combo,slot_latched,ble_slot_request;
    /* 可选动态键位映射钩子（如 VIA 4 层映射）与实时宏触发事件。 */
    lx_keymap_lookup_fn_t remap_fn;
    void *remap_arg;
    uint8_t macro_request; /* 0..15 或 0xFF */
    int8_t touch_mode_delta; /* +1=下一触摸条模式, -1=上一模式, 0=无 */
    uint16_t consumer_request; /* 非 0 表示按键触发消费类媒体键，释放为 0 */
    uint16_t last_consumer;
    /* 上电时就闭合的按键（悬空/卡键）先屏蔽，松开一次后恢复正常。
     * 20ms 记候选、200ms 仍按着才生效，避免误伤正常操作。 */
    uint8_t boot_held[LX_SCAN_BYTES];
    uint8_t boot_candidate[LX_SCAN_BYTES];
    bool boot_candidate_ready;
    bool boot_latched;
    uint16_t boot_scans;
} lx_input_t;

void lx_input_init(lx_input_t *state, bool extra_keys);
void lx_input_set_v1_top_row(lx_input_t *state, bool v1);
void lx_input_set_eager_press(lx_input_t *state, bool eager_press);
void lx_input_set_remap(lx_input_t *state, lx_keymap_lookup_fn_t fn, void *arg);
bool lx_custom_key_valid(uint8_t action);
bool lx_input_set_custom(lx_input_t *state,const uint8_t actions[LX_CUSTOM_KEY_COUNT]);
bool lx_input_scan(lx_input_t *state, const uint8_t raw[LX_SCAN_BYTES], uint32_t now_us);
uint8_t lx_key_usage(unsigned raw_bit);
unsigned lx_input_selftest(void);
