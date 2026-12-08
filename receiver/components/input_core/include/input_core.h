#pragma once
#include <stdbool.h>
#include <stdint.h>

#define LX_SCAN_BYTES 11
#define LX_KEY_COUNT 88
#define LX_DEBOUNCE_US 5000U
#define LX_CUSTOM_KEY_COUNT 2
#define LX_CUSTOM_POWER_PREVIEW 0
/* 虚拟动作：切换键盘环形电量条显示，不产生 HID 输入。 */
#define LX_CUSTOM_BATTERY_TOGGLE 0x01

typedef struct {
    uint8_t modifiers;
    uint8_t reserved;
    uint8_t keys[6];
} lx_key_report_t;

typedef struct {
    uint8_t candidate[LX_SCAN_BYTES], stable[LX_SCAN_BYTES];
    uint32_t changed_at[LX_KEY_COUNT];
    lx_key_report_t report;
    bool extra_keys, fn, ptt, power_preview, battery_toggle, v1_top_row;
    uint8_t custom_keys[LX_CUSTOM_KEY_COUNT],held_custom_keys[LX_CUSTOM_KEY_COUNT];
    /* FN+1..4 组合：mode_request 为 0..3 时请求切换，0xFF 表示没有请求。 */
    uint8_t mode_combo,mode_latched,mode_request;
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
bool lx_custom_key_valid(uint8_t action);
bool lx_input_set_custom(lx_input_t *state,const uint8_t actions[LX_CUSTOM_KEY_COUNT]);
bool lx_input_scan(lx_input_t *state, const uint8_t raw[LX_SCAN_BYTES], uint32_t now_us);
uint8_t lx_key_usage(unsigned raw_bit);
unsigned lx_input_selftest(void);
