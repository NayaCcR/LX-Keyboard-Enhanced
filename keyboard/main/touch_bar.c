#include <stdio.h>
#include <string.h>
#include "touch_bar.h"
#include "diag_log.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"

#define TOUCH_WARMUP_SCANS      800U        /* ~400 ms @ 2 kHz，等待 U34 上电自校准稳定 */
#define TOUCH_PRESS_DB_US       20000LL     /* 20 ms 按下消抖，过滤电源纹波毛刺 */
#define TOUCH_RELEASE_DB_US     25000LL     /* 25 ms 松手消抖，滑动过程不抖断 */
#define TOUCH_WAKE_BLANK_US     300000LL    /* 熄灯/待机唤醒后 300 ms 电源突变消隐窗口 */
#define TOUCH_GESTURE_GAP_US    140000LL    /* 松手超 140 ms 视为一次新滑动会话 */
#define TOUCH_SWIPE_RATE_US     55000LL     /* 连续横滑步进最小间隔 55 ms，顺滑防连发 */
#define TOUCH_MODE_HINT_US      480000LL    /* 切换触摸条模式后 480 ms 主题色提示条 */
#define TOUCH_ORDER_CAP         12U
#define TOUCH_PAD_COUNT         6U

/* V1 实测硬件映射：U33 (raw[11]) 低 6 位 (0x3F) 接 U34 OUT0..OUT5（经 RN25/RN28 10k 上拉，
 * 空闲恒为高电平 1，手指触摸拉低为 0），D6/D7 (0xC0) 接地未用。
 * 物理触摸条从左到右 6 格 [1,2,3 | 4,5,6] 对应 raw[11] 位掩码：
 *   格1 -> D0 (0x01, bit95)    格4 -> D1 (0x02, bit94)
 *   格2 -> D4 (0x10, bit91)    格5 -> D5 (0x20, bit90)
 *   格3 -> D2 (0x04, bit93)    格6 -> D3 (0x08, bit92) */
static const uint8_t k_pad_bit_mask[TOUCH_PAD_COUNT] = {
    0x01u, /* 格 1 -> D0 */
    0x10u, /* 格 2 -> D4 */
    0x04u, /* 格 3 -> D2 */
    0x02u, /* 格 4 -> D1 */
    0x20u, /* 格 5 -> D5 */
    0x08u, /* 格 6 -> D3 */
};

static const uint8_t k_pad_global_bit[TOUCH_PAD_COUNT] = {
    95u, /* D0 */
    91u, /* D4 */
    93u, /* D2 */
    94u, /* D1 */
    90u, /* D5 */
    92u, /* D3 */
};

typedef struct {
    bool candidate;
    bool stable;
    int64_t changed_us;
} touch_ch_t;

typedef struct {
    bool active;
    int8_t anchor_pos;      /* 0..10 (pad * 2) */
    uint8_t last_zone;      /* 0=none, 1=left(123), 2=right(456), 3=both */
    int64_t last_touch_us;
    int64_t last_emit_us;
} swipe_state_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_scans;
static bool s_baseline_ready;
static int64_t s_blank_until_us;
static uint8_t s_latest[BOARD_SCAN_BYTES];
static uint8_t s_idle[BOARD_SCAN_BYTES];
static touch_ch_t s_ch[TOUCH_PAD_COUNT];
static swipe_state_t s_swipe;

static touch_bar_cfg_t s_cfg = {
    .mode = TOUCH_BAR_MODE_HSCROLL,
    .flags = TOUCH_BAR_FLAG_LED_OVERLAY,
    .sensitivity = 3,
};
static int64_t s_mode_hint_until_us;
static uint8_t s_mode_hint_value;

static uint8_t s_pad_mask;  /* 逻辑位图：bit0=格1 .. bit5=格6 */
static uint8_t s_mask11;    /* 物理位图：raw[11] 当前激活位 (0x3F 子集) */
static uint8_t s_seen11;    /* 物理位图：开机以来触发过的 raw[11] 位 */
static uint32_t s_events;
static uint32_t s_revision;
static uint8_t s_order_log[TOUCH_ORDER_CAP];
static uint8_t s_order_len;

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

static esp_err_t save_cfg_nvs(const touch_bar_cfg_t *cfg)
{
    nvs_handle_t h;
    esp_err_t rc = nvs_open("lx_dev", NVS_READWRITE, &h);
    if (rc != ESP_OK) return rc;
    rc = nvs_set_u8(h, "tb_mode", cfg->mode);
    if (rc == ESP_OK) rc = nvs_set_u8(h, "tb_flags", cfg->flags);
    if (rc == ESP_OK) rc = nvs_set_u8(h, "tb_sens", cfg->sensitivity);
    if (rc == ESP_OK) rc = nvs_commit(h);
    nvs_close(h);
    return rc;
}

void touch_bar_init(void)
{
    touch_bar_cfg_t loaded = {
        .mode = TOUCH_BAR_MODE_HSCROLL,
        .flags = TOUCH_BAR_FLAG_LED_OVERLAY,
        .sensitivity = 3,
    };
    nvs_handle_t h;
    if (nvs_open("lx_dev", NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 0;
        if (nvs_get_u8(h, "tb_mode", &v) == ESP_OK && v < TOUCH_BAR_MODE_COUNT) loaded.mode = v;
        if (nvs_get_u8(h, "tb_flags", &v) == ESP_OK) loaded.flags = v & (TOUCH_BAR_FLAG_INVERT_DIR | TOUCH_BAR_FLAG_LED_OVERLAY);
        if (nvs_get_u8(h, "tb_sens", &v) == ESP_OK && v >= 1 && v <= 5) loaded.sensitivity = v;
        nvs_close(h);
    }
    portENTER_CRITICAL(&s_lock);
    s_cfg = loaded;
    portEXIT_CRITICAL(&s_lock);
}

void touch_bar_cfg_get(touch_bar_cfg_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    *out = s_cfg;
    portEXIT_CRITICAL(&s_lock);
}

esp_err_t touch_bar_cfg_set(const touch_bar_cfg_t *cfg)
{
    if (!cfg || cfg->mode >= TOUCH_BAR_MODE_COUNT || cfg->sensitivity < 1 || cfg->sensitivity > 5) {
        return ESP_ERR_INVALID_ARG;
    }
    touch_bar_cfg_t clean = {
        .mode = cfg->mode,
        .flags = (uint8_t)(cfg->flags & (TOUCH_BAR_FLAG_INVERT_DIR | TOUCH_BAR_FLAG_LED_OVERLAY)),
        .sensitivity = cfg->sensitivity,
    };
    esp_err_t rc = save_cfg_nvs(&clean);
    if (rc != ESP_OK) return rc;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool mode_changed = (s_cfg.mode != clean.mode);
    s_cfg = clean;
    if (mode_changed) {
        s_mode_hint_value = clean.mode;
        s_mode_hint_until_us = now + TOUCH_MODE_HINT_US;
    }
    s_revision++;
    portEXIT_CRITICAL(&s_lock);
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "touch cfg mode=%u flags=0x%02X sens=%u",
                 clean.mode, clean.flags, clean.sensitivity);
    return ESP_OK;
}

uint8_t touch_bar_cycle_mode(int8_t dir)
{
    touch_bar_cfg_t cfg;
    touch_bar_cfg_get(&cfg);
    int next = (int)cfg.mode + (dir < 0 ? -1 : 1);
    while (next < 0) next += TOUCH_BAR_MODE_COUNT;
    cfg.mode = (uint8_t)(next % TOUCH_BAR_MODE_COUNT);
    (void)touch_bar_cfg_set(&cfg);
    return cfg.mode;
}

esp_err_t touch_bar_reset_defaults(void)
{
    touch_bar_cfg_t def = {
        .mode = TOUCH_BAR_MODE_HSCROLL,
        .flags = TOUCH_BAR_FLAG_LED_OVERLAY,
        .sensitivity = 3,
    };
    return touch_bar_cfg_set(&def);
}

static int8_t eval_swipe_locked(uint8_t pads, int64_t now_us)
{
    if (pads == 0) {
        if (s_swipe.active && (now_us - s_swipe.last_touch_us) > TOUCH_GESTURE_GAP_US) {
            s_swipe.active = false;
            s_swipe.last_zone = 0;
        }
        return 0;
    }

    int sum = 0, cnt = 0;
    for (unsigned i = 0; i < TOUCH_PAD_COUNT; i++) {
        if (pads & (1u << i)) {
            sum += (int)(i * 2u); /* 0, 2, 4, 6, 8, 10 */
            cnt++;
        }
    }
    int8_t pos = (int8_t)(cnt > 0 ? (sum / cnt) : 0);
    uint8_t zone = (uint8_t)(((pads & 0x07u) ? 1u : 0u) | ((pads & 0x38u) ? 2u : 0u));
    s_swipe.last_touch_us = now_us;

    if (!s_swipe.active) {
        s_swipe.active = true;
        s_swipe.anchor_pos = pos;
        s_swipe.last_zone = zone;
        return 0;
    }

    int8_t step = 0;
    int delta = (int)pos - (int)s_swipe.anchor_pos;
    /* 既支持跨区 123 <-> 456 识别，也支持单侧相邻格连续顺滑移动（兼容当前 1/2/4/5 四格与全 6 格）。 */
    int thresh = (s_cfg.sensitivity >= 4) ? 2 : 3;
    if (s_swipe.last_zone == 1u && zone == 2u) {
        step = 1;
    } else if (s_swipe.last_zone == 2u && zone == 1u) {
        step = -1;
    } else if (delta >= thresh) {
        step = 1;
    } else if (delta <= -thresh) {
        step = -1;
    }

    if (zone == 1u || zone == 2u) {
        s_swipe.last_zone = zone;
    }

    if (step != 0) {
        if ((now_us - s_swipe.last_emit_us) < TOUCH_SWIPE_RATE_US) {
            return 0;
        }
        s_swipe.anchor_pos = pos;
        s_swipe.last_emit_us = now_us;
        if (s_cfg.flags & TOUCH_BAR_FLAG_INVERT_DIR) {
            step = (int8_t)-step;
        }
        return step;
    }
    return 0;
}

bool touch_bar_scan(const uint8_t raw[BOARD_SCAN_BYTES], int64_t now_us, bool enabled, bool awake,
                    int8_t *swipe_step_out)
{
    if (swipe_step_out) *swipe_step_out = 0;
    if (!raw) {
        return false;
    }

    bool state_changed = false;
    uint8_t log_raw11 = 0, log_mask11 = 0, log_pads = 0;
    uint32_t log_events = 0;
    int8_t swipe_step = 0;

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
            memset(&s_swipe, 0, sizeof(s_swipe));
            memset(s_order_log, 0xFF, sizeof(s_order_log));
            s_order_len = 0;
            s_baseline_ready = true;
        }
        portEXIT_CRITICAL(&s_lock);
        return false;
    }

    /* 熄灯/待机态完全休眠触摸检测，绝不反向唤醒电源；
     * 恢复亮灯后保留 300 ms 电源突变消隐窗口，免疫 RGB 5V 上电瞬态干扰。 */
    if (!awake) {
        s_blank_until_us = now_us + TOUCH_WAKE_BLANK_US;
        s_swipe.active = false;
        s_swipe.last_zone = 0;
        if (s_mask11 != 0 || s_pad_mask != 0) {
            s_mask11 = 0;
            s_pad_mask = 0;
            s_revision++;
        }
        for (unsigned i = 0; i < TOUCH_PAD_COUNT; i++) {
            s_ch[i].candidate = false;
            s_ch[i].stable = false;
            s_ch[i].changed_us = now_us;
        }
        portEXIT_CRITICAL(&s_lock);
        return false;
    }

    if (now_us < s_blank_until_us) {
        s_swipe.active = false;
        s_swipe.last_zone = 0;
        for (unsigned i = 0; i < TOUCH_PAD_COUNT; i++) {
            s_ch[i].candidate = false;
            s_ch[i].stable = false;
            s_ch[i].changed_us = now_us;
        }
        portEXIT_CRITICAL(&s_lock);
        return false;
    }

    uint8_t next_mask11 = 0;
    uint8_t next_pads = 0;

    for (unsigned i = 0; i < TOUCH_PAD_COUNT; i++) {
        uint8_t b_mask = k_pad_bit_mask[i];
        uint8_t g_bit = k_pad_global_bit[i];
        touch_ch_t *c = &s_ch[i];

        /* 固定低电平有效（10kΩ 上拉空闲为 1，U34 触摸输出拉低为 0），彻底消除极性反转/卡亮。 */
        bool active = (raw[11] & b_mask) == 0;
        if (active != c->candidate) {
            c->candidate = active;
            c->changed_us = now_us;
        }

        int64_t need_us = c->candidate ? TOUCH_PRESS_DB_US : TOUCH_RELEASE_DB_US;
        if (c->stable != c->candidate && (now_us - c->changed_us) >= need_us) {
            c->stable = c->candidate;
            state_changed = true;
            if (c->stable) {
                s_events++;
                s_seen11 |= b_mask;
                record_order_locked(g_bit);
            }
        }

        if (c->stable) {
            next_mask11 |= b_mask;
            next_pads |= (uint8_t)(1u << i);
        }
    }

    bool mask_diff = (next_mask11 != s_mask11) || (next_pads != s_pad_mask);
    s_mask11 = next_mask11;
    s_pad_mask = next_pads;

    if (s_cfg.mode != TOUCH_BAR_MODE_OFF) {
        swipe_step = eval_swipe_locked(s_pad_mask, now_us);
    } else {
        s_swipe.active = false;
        s_swipe.last_zone = 0;
    }

    if (mask_diff || state_changed) {
        s_revision++;
        log_raw11 = s_latest[11];
        log_mask11 = s_mask11;
        log_pads = s_pad_mask;
        log_events = s_events;
    }
    portEXIT_CRITICAL(&s_lock);

    if (swipe_step_out) *swipe_step_out = swipe_step;

    if (mask_diff || state_changed) {
        printf("LX_TOUCH pads=0x%02X raw11=0x%02X mask11=0x%02X swipe=%d events=%lu\n",
               log_pads, log_raw11, log_mask11, (int)swipe_step, (unsigned long)log_events);
    }
    return mask_diff || state_changed;
}

uint8_t touch_bar_pad_mask(void)
{
    portENTER_CRITICAL(&s_lock);
    uint8_t m = s_pad_mask;
    portEXIT_CRITICAL(&s_lock);
    return m;
}

uint32_t touch_bar_revision(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t rev = s_revision;
    if (s_mode_hint_until_us > 0 && esp_timer_get_time() >= s_mode_hint_until_us) {
        s_mode_hint_until_us = 0;
        rev = ++s_revision;
    }
    portEXIT_CRITICAL(&s_lock);
    return rev;
}

void touch_bar_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3])
{
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    uint8_t pads = s_pad_mask;
    uint8_t flags = s_cfg.flags;
    bool show_hint = (s_mode_hint_until_us > now);
    uint8_t hint_mode = s_mode_hint_value;
    portEXIT_CRITICAL(&s_lock);

    if (show_hint) {
        static const uint8_t k_mode_rgb[TOUCH_BAR_MODE_COUNT][3] = {
            {72, 72, 72},   /* 0: 关闭 (灰) */
            {0, 168, 196},  /* 1: 水平滚轮 (青蓝) */
            {32, 188, 96},  /* 2: 系统音量 (翠绿) */
            {196, 136, 20}, /* 3: 背光亮度 (琥珀金) */
        };
        const uint8_t *c = k_mode_rgb[hint_mode < TOUCH_BAR_MODE_COUNT ? hint_mode : 0];
        for (unsigned pad = 0; pad < TOUCH_PAD_COUNT; pad++) {
            unsigned led = 25u - pad;
            bool lit = (hint_mode == 0) ? true : (pad < (unsigned)(hint_mode * 2u));
            pixels[led][0] = lit ? c[0] : 0;
            pixels[led][1] = lit ? c[1] : 0;
            pixels[led][2] = lit ? c[2] : 0;
        }
        pixels[70][0] = c[0];
        pixels[70][1] = c[1];
        pixels[70][2] = c[2];
        return;
    }

    if (pads == 0 || !(flags & TOUCH_BAR_FLAG_LED_OVERLAY)) {
        return;
    }

    /* 数字行 1..6 键（1=LED25 .. 6=LED20）与物理触摸格 1..6 严格 1:1 对应。 */
    for (unsigned pad = 0; pad < TOUCH_PAD_COUNT; pad++) {
        unsigned led = 25u - pad;
        bool on = (pads & (1u << pad)) != 0;
        pixels[led][0] = on ? 96 : 0;
        pixels[led][1] = on ? 176 : 0;
        pixels[led][2] = on ? 176 : 0;
    }
    pixels[70][0] = 0;
    pixels[70][1] = 150;
    pixels[70][2] = 168;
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
        for (unsigned i = 0; i < TOUCH_PAD_COUNT; i++) {
            s_ch[i].candidate = false;
            s_ch[i].stable = false;
        }
        s_swipe.active = false;
        s_swipe.last_zone = 0;
        s_pad_mask = 0;
        s_mask11 = 0;
        s_seen11 = 0;
        s_events = 0;
        memset(s_order_log, 0xFF, sizeof(s_order_log));
        s_order_len = 0;
        s_revision++;
    }

    out[0] = 0; /* LX_V3_OK */
    out[1] = (uint8_t)BOARD_SCAN_BYTES;
    out[2] = s_mask11;
    out[3] = s_seen11;
    out[4] = s_pad_mask; /* 逻辑格位图 bit0..5 = 格1..6 */
    out[5] = s_cfg.mode; /* 当前触摸条模式 */
    out[6] = s_cfg.flags;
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
    uint8_t pads, m11, seen11, olen;
    touch_bar_cfg_t cfg;
    uint32_t ev;

    portENTER_CRITICAL(&s_lock);
    memcpy(latest, s_latest, sizeof(latest));
    memcpy(idle, s_idle, sizeof(idle));
    memcpy(order, s_order_log, sizeof(order));
    pads = s_pad_mask;
    m11 = s_mask11;
    seen11 = s_seen11;
    olen = s_order_len;
    cfg = s_cfg;
    ev = s_events;
    portEXIT_CRITICAL(&s_lock);

    printf("LX_TOUCH_DIAG mode=%u flags=0x%02X sens=%u pads=0x%02X mask11=0x%02X seen11=0x%02X events=%lu raw=",
           cfg.mode, cfg.flags, cfg.sensitivity, pads, m11, seen11, (unsigned long)ev);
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
