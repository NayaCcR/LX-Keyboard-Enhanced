#include "diag_log.h"
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "lx_protocol.h"

#define DIAG_RING_CAP_PSRAM 256u
#define DIAG_RING_CAP_FALLBACK 64u
#define DIAG_MSG_MAX 52u
#define DIAG_BATT_CAP 120u

typedef struct {
    uint32_t seq;
    uint32_t uptime_ms;
    uint8_t level;
    uint8_t cat;
    uint8_t len;
    char msg[DIAG_MSG_MAX + 1];
} diag_entry_t;

typedef struct {
    uint32_t uptime_s;
    uint16_t mv;
    uint8_t percent;
    uint8_t flags; /* bit0=charging, bit1=estimated, bit2=valid */
} diag_batt_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static diag_entry_t *s_ring;
static uint16_t s_cap;
static uint16_t s_head;   /* next write slot */
static uint16_t s_count;  /* stored entries <= s_cap */
static uint32_t s_seq;

static diag_batt_t *s_batt;
static uint16_t s_batt_head;
static uint16_t s_batt_count;
static int64_t s_last_batt_us;
static uint8_t s_last_batt_pct = 0xFF;
static uint8_t s_last_batt_chg = 0xFF;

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

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

void diag_log_init(void)
{
    if (s_ring) return;
    diag_entry_t *mem = heap_caps_calloc(DIAG_RING_CAP_PSRAM, sizeof(diag_entry_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint16_t cap = DIAG_RING_CAP_PSRAM;
    if (!mem) {
        mem = heap_caps_calloc(DIAG_RING_CAP_FALLBACK, sizeof(diag_entry_t),
                               MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        cap = DIAG_RING_CAP_FALLBACK;
    }
    diag_batt_t *bmem = heap_caps_calloc(DIAG_BATT_CAP, sizeof(diag_batt_t),
                                         MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!bmem) {
        bmem = heap_caps_calloc(32, sizeof(diag_batt_t),
                                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    }
    portENTER_CRITICAL(&s_lock);
    s_ring = mem;
    s_cap = mem ? cap : 0;
    s_head = 0;
    s_count = 0;
    s_seq = 0;
    s_batt = bmem;
    s_batt_head = 0;
    s_batt_count = 0;
    portEXIT_CRITICAL(&s_lock);
}

void diag_log_add(diag_log_level_t level, diag_log_cat_t cat, const char *fmt, ...)
{
    if (!fmt) return;
    if (!s_ring) diag_log_init();
    if (!s_ring || !s_cap) return;

    char buf[DIAG_MSG_MAX + 1];
    va_list ap;
    va_start(ap, fmt);
    int n = vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n < 0) n = 0;
    if ((size_t)n > DIAG_MSG_MAX) n = (int)DIAG_MSG_MAX;
    buf[n] = '\0';

    uint32_t up_ms = (uint32_t)(esp_timer_get_time() / 1000LL);
    portENTER_CRITICAL(&s_lock);
    s_seq++;
    diag_entry_t *e = &s_ring[s_head];
    e->seq = s_seq;
    e->uptime_ms = up_ms;
    e->level = (uint8_t)level;
    e->cat = (uint8_t)cat;
    e->len = (uint8_t)n;
    memcpy(e->msg, buf, (size_t)n + 1);
    s_head = (uint16_t)((s_head + 1u) % s_cap);
    if (s_count < s_cap) s_count++;
    portEXIT_CRITICAL(&s_lock);
}

void diag_log_record_battery(bool valid, uint16_t mv, uint8_t percent, bool charging, bool estimated)
{
    if (!valid || !s_batt) return;
    int64_t now = esp_timer_get_time();
    uint8_t chg_b = charging ? 1u : 0u;
    bool first = (s_last_batt_us == 0);
    bool pct_delta = (s_last_batt_pct != 0xFF) &&
                     ((percent > s_last_batt_pct ? percent - s_last_batt_pct : s_last_batt_pct - percent) >= 2u);
    bool chg_changed = (s_last_batt_chg != 0xFF) && (s_last_batt_chg != chg_b);
    if (!first && !pct_delta && !chg_changed && (now - s_last_batt_us) < 60000000LL) return;

    s_last_batt_us = now;
    s_last_batt_pct = percent;
    s_last_batt_chg = chg_b;

    diag_batt_t pt = {
        .uptime_s = (uint32_t)(now / 1000000LL),
        .mv = mv,
        .percent = percent,
        .flags = (uint8_t)((charging ? 1u : 0u) | (estimated ? 2u : 0u) | 4u),
    };
    portENTER_CRITICAL(&s_lock);
    s_batt[s_batt_head] = pt;
    s_batt_head = (uint16_t)((s_batt_head + 1u) % DIAG_BATT_CAP);
    if (s_batt_count < DIAG_BATT_CAP) s_batt_count++;
    portEXIT_CRITICAL(&s_lock);
}

void diag_log_clear(void)
{
    portENTER_CRITICAL(&s_lock);
    s_head = 0;
    s_count = 0;
    s_batt_head = 0;
    s_batt_count = 0;
    s_last_batt_us = 0;
    s_last_batt_pct = 0xFF;
    s_last_batt_chg = 0xFF;
    portEXIT_CRITICAL(&s_lock);
}

static const char *cat_name(uint8_t c)
{
    static const char *const kNames[] = {"SYS", "MODE", "USB", "BLE", "WIFI", "PWR", "KNOB", "VIA"};
    return c < 8 ? kNames[c] : "UNK";
}

static const char *lvl_name(uint8_t l)
{
    return l == DIAG_LVL_ERR ? "E" : (l == DIAG_LVL_WARN ? "W" : "I");
}

void diag_log_print_cli(void)
{
    if (!s_ring || !s_cap) {
        puts("LX_LOG empty=1");
        return;
    }
    uint16_t count, head, cap;
    uint32_t seq;
    portENTER_CRITICAL(&s_lock);
    count = s_count;
    head = s_head;
    cap = s_cap;
    seq = s_seq;
    portEXIT_CRITICAL(&s_lock);
    printf("LX_LOG_BEGIN stored=%u cap=%u seq=%lu batt=%u int_free=%u psram_free=%u\n",
           count, cap, (unsigned long)seq, (unsigned)s_batt_count,
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024u),
           (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024u));
    uint16_t oldest = (count == cap) ? head : 0u;
    for (uint16_t i = 0; i < count; i++) {
        diag_entry_t copy;
        portENTER_CRITICAL(&s_lock);
        if (i >= s_count) { portEXIT_CRITICAL(&s_lock); break; }
        copy = s_ring[(oldest + i) % cap];
        portEXIT_CRITICAL(&s_lock);
        printf("  #%lu [%lu.%03lus] %s/%s: %s\n",
               (unsigned long)copy.seq,
               (unsigned long)(copy.uptime_ms / 1000u),
               (unsigned long)(copy.uptime_ms % 1000u),
               lvl_name(copy.level), cat_name(copy.cat), copy.msg);
    }
    puts("LX_LOG_END");
}

size_t diag_log_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 8) return 0;
    uint8_t op = (req && req_len >= 1) ? req[0] : 0u;

    if (op == 0u) {
        if (out_cap < 17) return 0;
        uint32_t total_seq;
        uint16_t stored, cap, bcnt;
        portENTER_CRITICAL(&s_lock);
        total_seq = s_seq;
        stored = s_count;
        cap = s_cap;
        bcnt = s_batt_count;
        portEXIT_CRITICAL(&s_lock);
        uint16_t int_kb = (uint16_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024u);
        uint16_t psram_kb = (uint16_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024u);
        out[0] = LX_V3_OK;
        out[1] = 0u;
        put_u32(out + 2, total_seq);
        put_u16(out + 6, stored);
        put_u16(out + 8, cap);
        put_u16(out + 10, bcnt);
        out[12] = (uint8_t)esp_reset_reason();
        put_u16(out + 13, int_kb);
        put_u16(out + 15, psram_kb);
        return 17u;
    }

    if (op == 1u) {
        uint16_t start = (req && req_len >= 3) ? get_u16(req + 1) : 0u;
        uint8_t max_n = (req && req_len >= 4 && req[3] > 0) ? req[3] : 8u;
        if (!s_ring || !s_cap) {
            out[0] = LX_V3_OK; out[1] = 1u;
            put_u16(out + 2, 0); out[4] = 0; put_u16(out + 5, 0);
            return 7u;
        }
        uint16_t total, head, cap;
        portENTER_CRITICAL(&s_lock);
        total = s_count;
        head = s_head;
        cap = s_cap;
        portEXIT_CRITICAL(&s_lock);

        if (start == 0xFFFFu) {
            start = (total > max_n) ? (uint16_t)(total - max_n) : 0u;
        }
        if (start > total) start = total;
        uint16_t oldest = (total == cap) ? head : 0u;

        out[0] = LX_V3_OK;
        out[1] = 1u;
        put_u16(out + 2, total);
        out[4] = 0;
        size_t pos = 7u;
        uint8_t emitted = 0;
        uint16_t idx = start;
        while (idx < total && emitted < max_n) {
            diag_entry_t e;
            portENTER_CRITICAL(&s_lock);
            if (idx >= s_count) { portEXIT_CRITICAL(&s_lock); break; }
            uint16_t cur_oldest = (s_count == s_cap) ? s_head : 0u;
            e = s_ring[(cur_oldest + idx) % s_cap];
            portEXIT_CRITICAL(&s_lock);
            (void)oldest;
            size_t need = 11u + e.len;
            if (pos + need > out_cap) break;
            put_u32(out + pos, e.seq);
            put_u32(out + pos + 4, e.uptime_ms);
            out[pos + 8] = e.level;
            out[pos + 9] = e.cat;
            out[pos + 10] = e.len;
            if (e.len) memcpy(out + pos + 11, e.msg, e.len);
            pos += need;
            emitted++;
            idx++;
        }
        out[4] = emitted;
        put_u16(out + 5, idx);
        return pos;
    }

    if (op == 2u) {
        diag_log_clear();
        diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "log cleared by host");
        out[0] = LX_V3_OK;
        out[1] = 2u;
        put_u16(out + 2, 1u);
        return 4u;
    }

    if (op == 3u) {
        uint16_t start = (req && req_len >= 3) ? get_u16(req + 1) : 0u;
        if (!s_batt) {
            out[0] = LX_V3_OK; out[1] = 3u;
            put_u16(out + 2, 0); out[4] = 0; put_u16(out + 5, 0);
            return 7u;
        }
        uint16_t total;
        portENTER_CRITICAL(&s_lock);
        total = s_batt_count;
        portEXIT_CRITICAL(&s_lock);
        if (start > total) start = total;
        out[0] = LX_V3_OK;
        out[1] = 3u;
        put_u16(out + 2, total);
        out[4] = 0;
        size_t pos = 7u;
        uint8_t emitted = 0;
        uint16_t idx = start;
        while (idx < total && pos + 8u <= out_cap && emitted < 28u) {
            diag_batt_t pt;
            portENTER_CRITICAL(&s_lock);
            if (idx >= s_batt_count) { portEXIT_CRITICAL(&s_lock); break; }
            uint16_t cur_oldest = (s_batt_count == DIAG_BATT_CAP) ? s_batt_head : 0u;
            pt = s_batt[(cur_oldest + idx) % DIAG_BATT_CAP];
            portEXIT_CRITICAL(&s_lock);
            put_u32(out + pos, pt.uptime_s);
            put_u16(out + pos + 4, pt.mv);
            out[pos + 6] = pt.percent;
            out[pos + 7] = pt.flags;
            pos += 8u;
            emitted++;
            idx++;
        }
        out[4] = emitted;
        put_u16(out + 5, idx);
        return pos;
    }

    out[0] = LX_V3_ERR_INVALID_ARG;
    out[1] = op;
    return 2u;
}
