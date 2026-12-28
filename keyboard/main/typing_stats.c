#include "typing_stats.h"
#include <string.h>
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "lx_protocol.h"

#define WPM_RING_CAP 128u
#define WPM_WINDOW_US 10000000LL /* 10-second sliding window */
#define WPM_IDLE_US   4000000LL  /* Decay to 0 after 4 s idle */

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static uint32_t s_counts[LX_HEATMAP_KEY_COUNT];
static uint32_t s_total;
static uint16_t s_peak_wpm;
static int64_t s_ts[WPM_RING_CAP];
static uint16_t s_ts_head;
static uint16_t s_ts_count;
static int64_t s_last_key_us;

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static void put_u32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)((v >> 8) & 0xFFu);
    p[2] = (uint8_t)((v >> 16) & 0xFFu);
    p[3] = (uint8_t)(v >> 24);
}

void typing_stats_init(void)
{
    typing_stats_reset();
}

void typing_stats_reset(void)
{
    portENTER_CRITICAL(&s_lock);
    memset(s_counts, 0, sizeof(s_counts));
    s_total = 0;
    s_peak_wpm = 0;
    s_ts_head = 0;
    s_ts_count = 0;
    s_last_key_us = 0;
    portEXIT_CRITICAL(&s_lock);
}

static uint16_t compute_wpm_locked(int64_t now, bool *typing_now)
{
    if (!s_ts_count || !s_last_key_us || (now - s_last_key_us) >= WPM_IDLE_US) {
        if (typing_now) *typing_now = false;
        return 0;
    }
    if (typing_now) *typing_now = true;
    int64_t cutoff = now - WPM_WINDOW_US;
    int64_t oldest_in = now;
    uint32_t recent = 0;
    for (uint16_t i = 0; i < s_ts_count; i++) {
        uint16_t idx = (uint16_t)((s_ts_head + WPM_RING_CAP - 1u - i) % WPM_RING_CAP);
        int64_t t = s_ts[idx];
        if (t < cutoff) break;
        recent++;
        if (t < oldest_in) oldest_in = t;
    }
    if (recent < 2u) return 0;
    int64_t span_us = now - oldest_in;
    if (span_us < 2500000LL) span_us = 2500000LL; /* >= 2.5 s denominator prevents absurd spikes on first 2 taps */
    if (span_us > WPM_WINDOW_US) span_us = WPM_WINDOW_US;
    /* Standard WPM = (chars / 5) / (span_s / 60) = chars * 12_000_000 / span_us */
    uint64_t wpm = ((uint64_t)recent * 12000000ULL) / (uint64_t)span_us;
    if (wpm > 350u) wpm = 350u;
    if ((uint16_t)wpm > s_peak_wpm) s_peak_wpm = (uint16_t)wpm;
    return (uint16_t)wpm;
}

void typing_stats_note_key(uint8_t led_idx)
{
    if (led_idx >= LX_HEATMAP_KEY_COUNT) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    s_counts[led_idx]++;
    s_total++;
    s_ts[s_ts_head] = now;
    s_ts_head = (uint16_t)((s_ts_head + 1u) % WPM_RING_CAP);
    if (s_ts_count < WPM_RING_CAP) s_ts_count++;
    s_last_key_us = now;
    (void)compute_wpm_locked(now, NULL);
    portEXIT_CRITICAL(&s_lock);
}

void typing_stats_get_live(uint16_t *wpm, uint16_t *peak_wpm, uint32_t *total_strokes, bool *typing_now)
{
    int64_t now = esp_timer_get_time();
    bool active = false;
    portENTER_CRITICAL(&s_lock);
    uint16_t live = compute_wpm_locked(now, &active);
    uint16_t peak = s_peak_wpm;
    uint32_t tot = s_total;
    portEXIT_CRITICAL(&s_lock);
    if (wpm) *wpm = live;
    if (peak_wpm) *peak_wpm = peak;
    if (total_strokes) *total_strokes = tot;
    if (typing_now) *typing_now = active;
}

size_t typing_stats_handle_v3(const uint8_t *req, size_t req_len,
                              uint8_t active_mode, uint8_t ble_slot, uint8_t flags,
                              uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 8) return 0;
    uint8_t op = (req && req_len >= 1) ? req[0] : 0u;

    if (op == 0u) {
        if (out_cap < 18u) return 0;
        uint16_t wpm = 0, peak = 0;
        uint32_t total = 0;
        bool typing_now = false;
        uint8_t top_led = 0xFFu;
        uint32_t top_cnt = 0;
        int64_t now = esp_timer_get_time();
        portENTER_CRITICAL(&s_lock);
        wpm = compute_wpm_locked(now, &typing_now);
        peak = s_peak_wpm;
        total = s_total;
        for (uint8_t i = 0; i < LX_HEATMAP_KEY_COUNT; i++) {
            if (s_counts[i] > top_cnt) {
                top_cnt = s_counts[i];
                top_led = i;
            }
        }
        portEXIT_CRITICAL(&s_lock);
        out[0] = LX_V3_OK;
        out[1] = 0u;
        put_u16(out + 2, wpm);
        put_u16(out + 4, peak);
        put_u32(out + 6, total);
        out[10] = top_led;
        put_u32(out + 11, top_cnt);
        out[15] = active_mode;
        out[16] = ble_slot;
        out[17] = (uint8_t)(flags | (typing_now ? 1u : 0u));
        return 18u;
    }

    if (op == 1u) {
        uint8_t start = (req && req_len >= 2) ? req[1] : 0u;
        if (start >= LX_HEATMAP_KEY_COUNT) {
            out[0] = LX_V3_OK;
            out[1] = 1u;
            out[2] = LX_HEATMAP_KEY_COUNT;
            out[3] = start;
            out[4] = 0u;
            return 5u;
        }
        uint8_t max_keys = (uint8_t)((out_cap - 5u) / 4u);
        if (max_keys > 40u) max_keys = 40u;
        uint8_t remain = (uint8_t)(LX_HEATMAP_KEY_COUNT - start);
        uint8_t cnt = remain < max_keys ? remain : max_keys;
        uint32_t snapshot[40];
        portENTER_CRITICAL(&s_lock);
        memcpy(snapshot, s_counts + start, (size_t)cnt * sizeof(uint32_t));
        portEXIT_CRITICAL(&s_lock);
        out[0] = LX_V3_OK;
        out[1] = 1u;
        out[2] = LX_HEATMAP_KEY_COUNT;
        out[3] = start;
        out[4] = cnt;
        for (uint8_t i = 0; i < cnt; i++) {
            put_u32(out + 5u + (size_t)i * 4u, snapshot[i]);
        }
        return 5u + (size_t)cnt * 4u;
    }

    if (op == 2u) {
        typing_stats_reset();
        out[0] = LX_V3_OK;
        out[1] = 2u;
        return 2u;
    }

    out[0] = LX_V3_ERR_INVALID_ARG;
    out[1] = op;
    return 2u;
}
