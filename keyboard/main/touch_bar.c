#include <stdio.h>
#include <string.h>
#include "touch_bar.h"
#include "freertos/FreeRTOS.h"

#define TOUCH_WARMUP_SCANS      40U
#define TOUCH_DEBOUNCE_US       8000LL
#define TOUCH_DRIFT_REBASE_US   12000000LL
#define TOUCH_CHATTER_WINDOW_US 500000LL
#define TOUCH_CHATTER_LIMIT     14U
#define TOUCH_MUTE_DURATION_US  3000000LL
#define TOUCH_ORDER_CAP         12U

/* 22 路监测通道：
 *   ch 0..7   -> raw[11] D7..D0 (global scan bit 88..95, U33 首选位置)
 *   ch 8..15  -> raw[12] D7..D0 (global scan bit 96..103, 备用顺延字节)
 *   ch 16..21 -> raw[9]  D5..D0 (global scan bit 74..79, U55 剩余 6 位) */
#define TOUCH_CH_COUNT 22U

typedef struct {
    bool candidate;
    bool stable;
    uint8_t chatter_edges;
    int64_t changed_us;
    int64_t active_since_us;
    int64_t window_start_us;
    int64_t muted_until_us;
} touch_ch_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_scans;
static bool s_baseline_ready;
static uint8_t s_latest[BOARD_SCAN_BYTES];
static uint8_t s_idle[BOARD_SCAN_BYTES];
static touch_ch_t s_ch[TOUCH_CH_COUNT];

static uint8_t s_mask11;
static uint8_t s_seen11;
static uint8_t s_noisy11;
static uint8_t s_mask12;
static uint8_t s_mask9;
static uint32_t s_events;
static uint32_t s_revision;
static uint8_t s_order_log[TOUCH_ORDER_CAP];
static uint8_t s_order_len;

static void ch_location(unsigned ch, unsigned *byte_idx, uint8_t *bit_mask, uint8_t *global_bit)
{
    if (ch < 8) {
        *byte_idx = 11;
        *bit_mask = (uint8_t)(0x80u >> ch);
        *global_bit = (uint8_t)(88u + ch);
    } else if (ch < 16) {
        unsigned b = ch - 8;
        *byte_idx = 12;
        *bit_mask = (uint8_t)(0x80u >> b);
        *global_bit = (uint8_t)(96u + b);
    } else {
        unsigned b = ch - 16; /* D5..D0 -> bits 2..7 from MSB */
        *byte_idx = 9;
        *bit_mask = (uint8_t)(0x20u >> b);
        *global_bit = (uint8_t)(74u + b);
    }
}

static void record_order_locked(uint8_t global_bit)
{
    for (unsigned i = 0; i < s_order_len; i++) {
        if (s_order_log[i] == global_bit) {
            return;
        }
    }
    if (s_order_len < TOUCH_ORDER_CAP) {
        s_order_log[s_order_len++] = global_bit;
    }
}

bool touch_bar_scan(const uint8_t raw[BOARD_SCAN_BYTES], int64_t now_us, bool enabled)
{
    if (!raw) {
        return false;
    }

    bool state_changed = false;
    uint8_t log_raw11 = 0, log_idle11 = 0, log_mask11 = 0, log_raw9 = 0, log_raw12 = 0;
    uint32_t log_events = 0;

    portENTER_CRITICAL(&s_lock);
    memcpy(s_latest, raw, BOARD_SCAN_BYTES);

    if (!enabled) {
        portEXIT_CRITICAL(&s_lock);
        return false;
    }

    if (!s_baseline_ready) {
        s_scans++;
        if (s_scans >= TOUCH_WARMUP_SCANS) {
            memcpy(s_idle, raw, BOARD_SCAN_BYTES);
            memset(s_ch, 0, sizeof(s_ch));
            memset(s_order_log, 0xFF, sizeof(s_order_log));
            s_order_len = 0;
            s_baseline_ready = true;
        }
        portEXIT_CRITICAL(&s_lock);
        return false;
    }

    uint8_t next_mask11 = 0;
    uint8_t next_noisy11 = 0;
    uint8_t next_mask12 = 0;
    uint8_t next_mask9 = 0;

    for (unsigned i = 0; i < TOUCH_CH_COUNT; i++) {
        unsigned b_idx = 0;
        uint8_t b_mask = 0, g_bit = 0;
        ch_location(i, &b_idx, &b_mask, &g_bit);

        touch_ch_t *c = &s_ch[i];
        if (c->muted_until_us > now_us) {
            if (i < 8) {
                next_noisy11 |= b_mask;
            }
            /* 静默期同步跟踪空闲电平，防止悬空 CMOS 脚解除静默时误触发。 */
            s_idle[b_idx] = (uint8_t)((s_idle[b_idx] & ~b_mask) | (raw[b_idx] & b_mask));
            c->candidate = false;
            c->stable = false;
            continue;
        }

        bool active = ((raw[b_idx] ^ s_idle[b_idx]) & b_mask) != 0;
        if (active != c->candidate) {
            c->candidate = active;
            c->changed_us = now_us;
            if (now_us - c->window_start_us > TOUCH_CHATTER_WINDOW_US) {
                c->window_start_us = now_us;
                c->chatter_edges = 1;
            } else {
                c->chatter_edges++;
                if (c->chatter_edges >= TOUCH_CHATTER_LIMIT) {
                    c->muted_until_us = now_us + TOUCH_MUTE_DURATION_US;
                    c->stable = false;
                    c->candidate = false;
                    c->chatter_edges = 0;
                    s_idle[b_idx] = (uint8_t)((s_idle[b_idx] & ~b_mask) | (raw[b_idx] & b_mask));
                    if (i < 8) {
                        next_noisy11 |= b_mask;
                    }
                    continue;
                }
            }
        }

        if (c->stable != c->candidate && (now_us - c->changed_us) >= TOUCH_DEBOUNCE_US) {
            c->stable = c->candidate;
            state_changed = true;
            if (c->stable) {
                c->active_since_us = now_us;
                s_events++;
                if (i < 8) {
                    s_seen11 |= b_mask;
                }
                record_order_locked(g_bit);
            }
        }

        /* 悬空引脚慢漂移保护：单通道连续激活超 12 秒自动重标定为空闲电平。 */
        if (c->stable && (now_us - c->active_since_us) > TOUCH_DRIFT_REBASE_US) {
            s_idle[b_idx] ^= b_mask;
            c->stable = false;
            c->candidate = false;
            state_changed = true;
        }

        if (c->stable) {
            if (i < 8) {
                next_mask11 |= b_mask;
            } else if (i < 16) {
                next_mask12 |= b_mask;
            } else {
                next_mask9 |= b_mask;
            }
        }
    }

    if (next_mask11 != s_mask11 || next_mask12 != s_mask12 || next_mask9 != s_mask9) {
        state_changed = true;
    }
    s_mask11 = next_mask11;
    s_noisy11 = next_noisy11;
    s_mask12 = next_mask12;
    s_mask9 = next_mask9;

    if (state_changed) {
        s_revision++;
        log_raw11 = s_latest[11];
        log_idle11 = s_idle[11];
        log_mask11 = s_mask11;
        log_raw9 = s_latest[9];
        log_raw12 = s_latest[12];
        log_events = s_events;
    }
    portEXIT_CRITICAL(&s_lock);

    if (state_changed) {
        printf("LX_TOUCH raw11=0x%02X idle11=0x%02X mask11=0x%02X raw9=0x%02X raw12=0x%02X events=%lu\n",
               log_raw11, log_idle11, log_mask11, log_raw9, log_raw12, (unsigned long)log_events);
    }
    return state_changed;
}

uint32_t touch_bar_revision(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t rev = s_revision;
    portEXIT_CRITICAL(&s_lock);
    return rev;
}

void touch_bar_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3])
{
    portENTER_CRITICAL(&s_lock);
    uint8_t m11 = s_mask11;
    uint8_t m12 = s_mask12;
    uint8_t m9 = s_mask9;
    portEXIT_CRITICAL(&s_lock);

    if (m11 == 0 && m12 == 0 && m9 == 0) {
        return;
    }

    /* 数字行灯珠映射（见 activation_ui.c）：1=LED25, 2=LED24, ..., 8=LED18。
     * 触摸期间将 1..8 键先置暗底，再把当前触发的 bit 点亮为高对比青白色，便于在彩虹灯效下一眼看清。 */
    if (m11 != 0) {
        for (unsigned b = 0; b < 8; b++) {
            unsigned led = 25u - b;
            bool on = (m11 & (0x80u >> b)) != 0;
            pixels[led][0] = on ? 96 : 0;
            pixels[led][1] = on ? 168 : 0;
            pixels[led][2] = on ? 168 : 0;
        }
        /* 同步点亮触摸条正上方的空格键（LED 70）作为拇指触控响应提示 */
        pixels[70][0] = 0;
        pixels[70][1] = 150;
        pixels[70][2] = 168;
    } else if (m12 != 0) {
        for (unsigned b = 0; b < 8; b++) {
            unsigned led = 25u - b;
            bool on = (m12 & (0x80u >> b)) != 0;
            pixels[led][0] = on ? 168 : 0;
            pixels[led][1] = on ? 120 : 0;
            pixels[led][2] = 0;
        }
        pixels[68][0] = 168;
        pixels[68][1] = 120;
        pixels[68][2] = 0;
    } else {
        for (unsigned b = 0; b < 6; b++) {
            unsigned led = 25u - b;
            bool on = (m9 & (0x20u >> b)) != 0;
            pixels[led][0] = on ? 160 : 0;
            pixels[led][1] = 0;
            pixels[led][2] = on ? 160 : 0;
        }
        pixels[69][0] = 160;
        pixels[69][1] = 0;
        pixels[69][2] = 160;
    }
}

size_t touch_bar_encode_diag(bool reset, uint8_t *out, size_t cap)
{
    const size_t total = 11u + BOARD_SCAN_BYTES * 2u + TOUCH_ORDER_CAP;
    if (!out || cap < total) {
        return 0;
    }

    portENTER_CRITICAL(&s_lock);
    if (reset) {
        memcpy(s_idle, s_latest, BOARD_SCAN_BYTES);
        for (unsigned i = 0; i < TOUCH_CH_COUNT; i++) {
            s_ch[i].candidate = false;
            s_ch[i].stable = false;
            s_ch[i].chatter_edges = 0;
            s_ch[i].muted_until_us = 0;
        }
        s_mask11 = 0;
        s_seen11 = 0;
        s_noisy11 = 0;
        s_mask12 = 0;
        s_mask9 = 0;
        s_events = 0;
        memset(s_order_log, 0xFF, sizeof(s_order_log));
        s_order_len = 0;
        s_revision++;
    }

    out[0] = 0; /* LX_V3_OK */
    out[1] = (uint8_t)BOARD_SCAN_BYTES;
    out[2] = s_mask11;
    out[3] = s_seen11;
    out[4] = s_mask12;
    out[5] = s_mask9;
    out[6] = s_noisy11;
    uint32_t ev = s_events;
    out[7] = (uint8_t)(ev & 0xFFu);
    out[8] = (uint8_t)((ev >> 8) & 0xFFu);
    out[9] = (uint8_t)((ev >> 16) & 0xFFu);
    out[10] = (uint8_t)((ev >> 24) & 0xFFu);
    memcpy(out + 11, s_latest, BOARD_SCAN_BYTES);
    memcpy(out + 11 + BOARD_SCAN_BYTES, s_idle, BOARD_SCAN_BYTES);
    memcpy(out + 11 + BOARD_SCAN_BYTES * 2, s_order_log, TOUCH_ORDER_CAP);
    portEXIT_CRITICAL(&s_lock);
    return total;
}

void touch_bar_print(void)
{
    uint8_t latest[BOARD_SCAN_BYTES];
    uint8_t idle[BOARD_SCAN_BYTES];
    uint8_t order[TOUCH_ORDER_CAP];
    uint8_t m11, seen11, noisy11, m12, m9, olen;
    uint32_t ev;

    portENTER_CRITICAL(&s_lock);
    memcpy(latest, s_latest, sizeof(latest));
    memcpy(idle, s_idle, sizeof(idle));
    memcpy(order, s_order_log, sizeof(order));
    m11 = s_mask11;
    seen11 = s_seen11;
    noisy11 = s_noisy11;
    m12 = s_mask12;
    m9 = s_mask9;
    olen = s_order_len;
    ev = s_events;
    portEXIT_CRITICAL(&s_lock);

    printf("LX_TOUCH_DIAG mask11=0x%02X seen11=0x%02X noisy11=0x%02X mask12=0x%02X mask9=0x%02X events=%lu raw=",
           m11, seen11, noisy11, m12, m9, (unsigned long)ev);
    for (unsigned i = 0; i < BOARD_SCAN_BYTES; i++) {
        printf("%02x", latest[i]);
    }
    printf(" idle=");
    for (unsigned i = 0; i < BOARD_SCAN_BYTES; i++) {
        printf("%02x", idle[i]);
    }
    printf(" order=");
    if (olen == 0) {
        printf("none");
    } else {
        for (unsigned i = 0; i < olen; i++) {
            printf("%s%u", i ? "," : "", order[i]);
        }
    }
    printf("\n");
}
