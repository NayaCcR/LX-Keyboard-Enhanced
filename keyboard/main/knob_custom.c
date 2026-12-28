#include "knob_custom.h"
#include <stdio.h>
#include <string.h>
#include "knob_link.h"
#include "net_services.h"
#include "user_controls.h"
#include "touch_bar.h"
#include "power_policy.h"
#include "device_setup.h"
#include "esp_timer.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

typedef struct {
    lx_knob_binding_t binding;
    uint8_t count;
} queued_action_t;

static lx_knob_config_t s_cfg;
static lx_knob_callbacks_t s_cbs;
static SemaphoreHandle_t s_mtx;
static QueueHandle_t s_act_q;
static uint8_t s_live_haptic_override = 0xFF;
static struct {
    uint8_t mode;
    uint8_t pressed;
    int16_t angle_decideg;
    int16_t position;
    uint8_t strain_press_pct;
    uint8_t strain_debounce_ms;
    uint8_t strain_live_load_pct;
    uint16_t strain_span_div16;
    uint8_t screen_id;
    uint8_t focus_idx;
    uint8_t sub_value;
    uint8_t knob_batt_pct;
    uint8_t ui_flags;
    uint16_t pomo_rem_sec;
    int64_t last_rx_us;
} s_telem;

static void load_default_config(lx_knob_config_t *cfg)
{
    memset(cfg, 0, sizeof(*cfg));
    cfg->version = LX_KNOB_CFG_VERSION;
    cfg->flags = 0; /* Default starts in standard knob menu until user activates Custom Mode */
    cfg->active_preset = 0;

    /* Preset 0: MEDIA (Volume / Play-Pause / Prev-Next Track, 3.6deg stepless 100 steps/rev) */
    cfg->presets[0].haptic_profile = 0;
    cfg->presets[0].step_multiplier = 1;
    strncpy(cfg->presets[0].name, "MEDIA", LX_KNOB_NAME_BYTES);
    cfg->presets[0].triggers[LX_KNOB_TRIG_CW]       = (lx_knob_binding_t){LX_KNOB_ACT_CONSUMER, 0xE9, 0x00, 0};
    cfg->presets[0].triggers[LX_KNOB_TRIG_CCW]      = (lx_knob_binding_t){LX_KNOB_ACT_CONSUMER, 0xEA, 0x00, 0};
    cfg->presets[0].triggers[LX_KNOB_TRIG_CLICK]    = (lx_knob_binding_t){LX_KNOB_ACT_CONSUMER, 0xCD, 0x00, 0};
    cfg->presets[0].triggers[LX_KNOB_TRIG_HOLD_CW]  = (lx_knob_binding_t){LX_KNOB_ACT_CONSUMER, 0xB5, 0x00, 0};
    cfg->presets[0].triggers[LX_KNOB_TRIG_HOLD_CCW] = (lx_knob_binding_t){LX_KNOB_ACT_CONSUMER, 0xB6, 0x00, 0};

    /* Preset 1: TIMELINE (Video/Audio scrub <- / ->, Space, Hold=Ctrl+Zoom, 3deg fine detent) */
    cfg->presets[1].haptic_profile = 4;
    cfg->presets[1].step_multiplier = 1;
    strncpy(cfg->presets[1].name, "TIMELINE", LX_KNOB_NAME_BYTES);
    cfg->presets[1].triggers[LX_KNOB_TRIG_CW]       = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x00, 0x4F, 1};
    cfg->presets[1].triggers[LX_KNOB_TRIG_CCW]      = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x00, 0x50, 1};
    cfg->presets[1].triggers[LX_KNOB_TRIG_CLICK]    = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x00, 0x2C, 1};
    cfg->presets[1].triggers[LX_KNOB_TRIG_HOLD_CW]  = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x2E, 1};
    cfg->presets[1].triggers[LX_KNOB_TRIG_HOLD_CCW] = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x2D, 1};

    /* Preset 2: BRUSH (PS/Figma brush [ / ], Ctrl+0 fit, Hold=Ctrl+Y/Ctrl+Z redo/undo) */
    cfg->presets[2].haptic_profile = 8;
    cfg->presets[2].step_multiplier = 1;
    strncpy(cfg->presets[2].name, "BRUSH", LX_KNOB_NAME_BYTES);
    cfg->presets[2].triggers[LX_KNOB_TRIG_CW]       = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x00, 0x30, 1};
    cfg->presets[2].triggers[LX_KNOB_TRIG_CCW]      = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x00, 0x2F, 1};
    cfg->presets[2].triggers[LX_KNOB_TRIG_CLICK]    = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x27, 1};
    cfg->presets[2].triggers[LX_KNOB_TRIG_HOLD_CW]  = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x1C, 1};
    cfg->presets[2].triggers[LX_KNOB_TRIG_HOLD_CCW] = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x1D, 1};

    /* Preset 3: SCROLL (Smooth vertical scroll, Hold=Ctrl+Tab / Ctrl+Shift+Tab, Click=Next Preset) */
    cfg->presets[3].haptic_profile = 0;
    cfg->presets[3].step_multiplier = 1;
    strncpy(cfg->presets[3].name, "SCROLL", LX_KNOB_NAME_BYTES);
    cfg->presets[3].triggers[LX_KNOB_TRIG_CW]       = (lx_knob_binding_t){LX_KNOB_ACT_MOUSE, 0, (uint8_t)(int8_t)-2, 0};
    cfg->presets[3].triggers[LX_KNOB_TRIG_CCW]      = (lx_knob_binding_t){LX_KNOB_ACT_MOUSE, 0, (uint8_t)(int8_t)2, 0};
    cfg->presets[3].triggers[LX_KNOB_TRIG_CLICK]    = (lx_knob_binding_t){LX_KNOB_ACT_BUILTIN, 7, 0, 0};
    cfg->presets[3].triggers[LX_KNOB_TRIG_HOLD_CW]  = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x01, 0x2B, 1};
    cfg->presets[3].triggers[LX_KNOB_TRIG_HOLD_CCW] = (lx_knob_binding_t){LX_KNOB_ACT_KEY, 0x03, 0x2B, 1};
}

static void serialize_cfg(const lx_knob_config_t *cfg, uint8_t out[LX_KNOB_WIRE_BYTES])
{
    out[0] = LX_KNOB_CFG_VERSION;
    out[1] = cfg->flags & 0x01;
    out[2] = cfg->active_preset & 0x03;
    out[3] = cfg->trigger_mode < LX_KNOB_MODE_COUNT ? cfg->trigger_mode : 0;
    size_t off = 4;
    for (unsigned i = 0; i < LX_KNOB_PRESET_COUNT; i++) {
        const lx_knob_preset_t *pr = &cfg->presets[i];
        out[off++] = pr->haptic_profile <= 10 ? pr->haptic_profile : 0;
        out[off++] = (pr->step_multiplier >= 1 && pr->step_multiplier <= 8) ? pr->step_multiplier : 1;
        memcpy(out + off, pr->name, LX_KNOB_NAME_BYTES);
        off += LX_KNOB_NAME_BYTES;
        for (unsigned t = 0; t < LX_KNOB_TRIGGER_COUNT; t++) {
            out[off++] = pr->triggers[t].kind;
            out[off++] = pr->triggers[t].p0;
            out[off++] = pr->triggers[t].p1;
            out[off++] = pr->triggers[t].p2;
        }
    }
}

static bool deserialize_and_validate(const uint8_t *in, size_t len, lx_knob_config_t *out)
{
    if (!in || len != LX_KNOB_WIRE_BYTES || in[0] != LX_KNOB_CFG_VERSION) return false;
    if (in[2] >= LX_KNOB_PRESET_COUNT || in[3] >= LX_KNOB_MODE_COUNT) return false;
    lx_knob_config_t tmp;
    memset(&tmp, 0, sizeof(tmp));
    tmp.version = LX_KNOB_CFG_VERSION;
    tmp.flags = in[1] & 0x01;
    tmp.active_preset = in[2];
    tmp.trigger_mode = in[3];
    size_t off = 4;
    for (unsigned i = 0; i < LX_KNOB_PRESET_COUNT; i++) {
        lx_knob_preset_t *pr = &tmp.presets[i];
        uint8_t hp = in[off++];
        uint8_t mult = in[off++];
        if (hp > 10 || mult < 1 || mult > 8) return false;
        pr->haptic_profile = hp;
        pr->step_multiplier = mult;
        memcpy(pr->name, in + off, LX_KNOB_NAME_BYTES);
        off += LX_KNOB_NAME_BYTES;
        for (unsigned t = 0; t < LX_KNOB_TRIGGER_COUNT; t++) {
            uint8_t kind = in[off++];
            uint8_t p0 = in[off++];
            uint8_t p1 = in[off++];
            uint8_t p2 = in[off++];
            if (kind > LX_KNOB_ACT_BUILTIN) return false;
            pr->triggers[t] = (lx_knob_binding_t){kind, p0, p1, p2};
        }
    }
    *out = tmp;
    return true;
}

static esp_err_t save_cfg_nvs(const lx_knob_config_t *cfg)
{
    uint8_t wire[LX_KNOB_WIRE_BYTES];
    serialize_cfg(cfg, wire);
    nvs_handle_t h;
    esp_err_t rc = nvs_open("lx_dev", NVS_READWRITE, &h);
    if (rc != ESP_OK) return rc;
    rc = nvs_set_blob(h, "knob_cfg", wire, sizeof(wire));
    if (rc == ESP_OK) rc = nvs_commit(h);
    nvs_close(h);
    return rc;
}

void knob_custom_sync_to_knob(void)
{
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool active = (s_cfg.flags & 0x01) != 0;
    uint8_t idx = s_cfg.active_preset & 0x03;
    uint8_t hp = s_live_haptic_override <= 10 ? s_live_haptic_override : s_cfg.presets[idx].haptic_profile;
    char label[LX_KNOB_NAME_BYTES + 1];
    memcpy(label, s_cfg.presets[idx].name, LX_KNOB_NAME_BYTES);
    label[LX_KNOB_NAME_BYTES] = '\0';
    xSemaphoreGive(s_mtx);
    (void)knob_send_custom_cfg(active, hp, idx, label);
}

static void execute_builtin_op(uint8_t op, uint8_t p1)
{
    user_lighting_t lit;
    if (op >= 1 && op <= 5) {
        if (user_controls_lighting_get(&lit) != ESP_OK) return;
        if (op == 1) {
            unsigned v = (unsigned)lit.v + 20;
            lit.v = v > 255 ? 255 : (uint8_t)v;
        } else if (op == 2) {
            lit.v = lit.v > 20 ? (uint8_t)(lit.v - 20) : 0;
        } else if (op == 3) {
            lit.h = (uint8_t)(lit.h + 12);
        } else if (op == 4) {
            lit.h = (uint8_t)(lit.h - 12);
        } else if (op == 5) {
            lit.mode = (uint8_t)((lit.mode + 1u) % (LX_LIGHTING_MODE_MAX + 1u));
        }
        (void)user_controls_lighting_set(&lit);
    } else if (op == 6) {
        uint8_t cmd_p[3] = {user_controls_sound_on() ? 7 : 8, 0, 0};
        (void)user_controls_command(0x30, cmd_p, 3);
    } else if (op == 7) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        s_cfg.active_preset = (uint8_t)((s_cfg.active_preset + 1) % LX_KNOB_PRESET_COUNT);
        s_live_haptic_override = 0xFF;
        (void)save_cfg_nvs(&s_cfg);
        xSemaphoreGive(s_mtx);
        knob_custom_sync_to_knob();
    } else if (op == 8) {
        knob_power_preview(true);
        vTaskDelay(pdMS_TO_TICKS(1200));
        knob_power_preview(false);
    } else if (op == 9) {
        (void)touch_bar_cycle_mode(1);
        user_controls_wake();
    } else if (op == 10) {
        if (s_cbs.play_macro && p1 < 16) {
            s_cbs.play_macro(p1);
        }
    } else if (op == 11) {
        net_services_publish_knob_mqtt((uint8_t)(p1 & 0x0Fu), (uint8_t)((p1 >> 4) & 0x03u));
    }
}

static void execute_one_binding(const lx_knob_binding_t *b)
{
    if (!b || b->kind == LX_KNOB_ACT_NONE) return;
    power_policy_activity();
    if (b->kind == LX_KNOB_ACT_KEY) {
        if (!s_cbs.submit_key_report || (b->p0 == 0 && b->p1 == 0)) return;
        unsigned reps = b->p2 >= 1 && b->p2 <= 4 ? b->p2 : 1;
        for (unsigned r = 0; r < reps; r++) {
            lx_key_report_t down = { .modifiers = b->p0, .keys = { b->p1 } };
            lx_key_report_t up = {0};
            s_cbs.submit_key_report(&down);
            vTaskDelay(pdMS_TO_TICKS(14));
            s_cbs.submit_key_report(&up);
            vTaskDelay(pdMS_TO_TICKS(12));
        }
    } else if (b->kind == LX_KNOB_ACT_CONSUMER) {
        uint16_t usage = (uint16_t)b->p0 | ((uint16_t)b->p1 << 8);
        if (!s_cbs.submit_consumer || !usage) return;
        s_cbs.submit_consumer(usage);
        vTaskDelay(pdMS_TO_TICKS(22));
        s_cbs.submit_consumer(0);
        vTaskDelay(pdMS_TO_TICKS(10));
    } else if (b->kind == LX_KNOB_ACT_MOUSE) {
        if (!s_cbs.submit_mouse) return;
        lx_mouse_sample_t s = {0};
        if (b->p0 == 0) {
            s.wheel = (int8_t)b->p1;
            s_cbs.submit_mouse(&s);
        } else if (b->p0 == 1) {
            s.pan = (int8_t)b->p1;
            s_cbs.submit_mouse(&s);
        } else if (b->p0 == 2) {
            s.buttons = b->p1 & 0x1F;
            s_cbs.submit_mouse(&s);
            vTaskDelay(pdMS_TO_TICKS(18));
            lx_mouse_sample_t rel = {0};
            s_cbs.submit_mouse(&rel);
        }
        vTaskDelay(pdMS_TO_TICKS(8));
    } else if (b->kind == LX_KNOB_ACT_BUILTIN) {
        execute_builtin_op(b->p0, b->p1);
    }
}

static void knob_action_worker(void *arg)
{
    (void)arg;
    queued_action_t item;
    while (xQueueReceive(s_act_q, &item, portMAX_DELAY) == pdTRUE) {
        unsigned n = item.count ? item.count : 1;
        if (n > 12) n = 12;
        for (unsigned i = 0; i < n; i++) {
            execute_one_binding(&item.binding);
        }
    }
}

static void enqueue_trigger(lx_knob_trigger_t trig, unsigned steps)
{
    if (!s_mtx || !s_act_q) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    uint8_t idx = s_cfg.active_preset & 0x03;
    const lx_knob_preset_t *pr = &s_cfg.presets[idx];
    lx_knob_binding_t b = pr->triggers[trig];
    /* If hold+rotate layer is unmapped, fall back gracefully to normal CW/CCW. */
    if (b.kind == LX_KNOB_ACT_NONE && trig == LX_KNOB_TRIG_HOLD_CW) {
        b = pr->triggers[LX_KNOB_TRIG_CW];
    } else if (b.kind == LX_KNOB_ACT_NONE && trig == LX_KNOB_TRIG_HOLD_CCW) {
        b = pr->triggers[LX_KNOB_TRIG_CCW];
    }
    unsigned mult = (trig == LX_KNOB_TRIG_CLICK) ? 1 : (pr->step_multiplier >= 1 ? pr->step_multiplier : 1);
    xSemaphoreGive(s_mtx);

    if (b.kind == LX_KNOB_ACT_NONE) return;
    unsigned total = steps * mult;
    if (total > 12) total = 12;
    queued_action_t q = { .binding = b, .count = (uint8_t)total };
    (void)xQueueSend(s_act_q, &q, 0);
}

esp_err_t knob_custom_init(const lx_knob_callbacks_t *cbs)
{
    if (cbs) s_cbs = *cbs;
    load_default_config(&s_cfg);

    nvs_handle_t h;
    if (nvs_open("lx_dev", NVS_READONLY, &h) == ESP_OK) {
        uint8_t wire[LX_KNOB_WIRE_BYTES];
        size_t sz = sizeof(wire);
        if (nvs_get_blob(h, "knob_cfg", wire, &sz) == ESP_OK && sz == LX_KNOB_WIRE_BYTES) {
            (void)deserialize_and_validate(wire, sz, &s_cfg);
        }
        nvs_close(h);
    }
    /* 开机默认停留在旋钮主菜单，不自动劫持进入自定义子屏；仅预同步预设名称与手感档位 */
    s_cfg.flags &= (uint8_t)~0x01;

    s_mtx = xSemaphoreCreateMutex();
    if (!s_mtx) return ESP_ERR_NO_MEM;
    s_act_q = xQueueCreate(16, sizeof(queued_action_t));
    if (!s_act_q) return ESP_ERR_NO_MEM;
    if (xTaskCreatePinnedToCore(knob_action_worker, "knob_act", 3072, NULL, 3, NULL, 0) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    knob_custom_sync_to_knob();
    return ESP_OK;
}

size_t knob_custom_encode_wire(uint8_t out[LX_KNOB_WIRE_BYTES])
{
    if (!s_mtx) {
        lx_knob_config_t def;
        load_default_config(&def);
        serialize_cfg(&def, out);
        return LX_KNOB_WIRE_BYTES;
    }
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    serialize_cfg(&s_cfg, out);
    xSemaphoreGive(s_mtx);
    return LX_KNOB_WIRE_BYTES;
}

lx_v3_status_t knob_custom_save_wire(const uint8_t *data, size_t len)
{
    if (!s_mtx) return LX_V3_ERR_FAILED;
    if (device_setup_busy() || power_policy_shutting_down()) return LX_V3_ERR_BUSY;
    lx_knob_config_t parsed;
    if (!deserialize_and_validate(data, len, &parsed)) return LX_V3_ERR_INVALID_ARG;

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    uint8_t cur_wire[LX_KNOB_WIRE_BYTES], next_wire[LX_KNOB_WIRE_BYTES];
    serialize_cfg(&s_cfg, cur_wire);
    serialize_cfg(&parsed, next_wire);
    esp_err_t rc = ESP_OK;
    if (memcmp(cur_wire, next_wire, LX_KNOB_WIRE_BYTES) != 0) {
        rc = save_cfg_nvs(&parsed);
        if (rc == ESP_OK) {
            s_cfg = parsed;
            s_live_haptic_override = 0xFF;
        }
    }
    xSemaphoreGive(s_mtx);

    if (rc != ESP_OK) return LX_V3_ERR_FAILED;
    knob_custom_sync_to_knob();
    return LX_V3_OK;
}

static void cycle_preset_and_sync(int delta_dir)
{
    if (!s_mtx) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    int next = ((int)s_cfg.active_preset + (delta_dir >= 0 ? 1 : -1)) % (int)LX_KNOB_PRESET_COUNT;
    if (next < 0) next += (int)LX_KNOB_PRESET_COUNT;
    s_cfg.active_preset = (uint8_t)next;
    s_live_haptic_override = 0xFF;
    xSemaphoreGive(s_mtx);
    power_policy_activity();
    knob_custom_sync_to_knob();
}

static void fire_wheel_primary(lx_knob_trigger_t fallback_trig)
{
    if (!s_mtx || !s_act_q) return;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    const lx_knob_preset_t *pr = &s_cfg.presets[s_cfg.active_preset & 0x03];
    lx_knob_binding_t b = pr->triggers[LX_KNOB_TRIG_CLICK];
    if (b.kind == LX_KNOB_ACT_NONE) b = pr->triggers[fallback_trig];
    if (b.kind == LX_KNOB_ACT_NONE) b = pr->triggers[LX_KNOB_TRIG_CW];
    xSemaphoreGive(s_mtx);
    if (b.kind == LX_KNOB_ACT_NONE) return;
    queued_action_t q = { .binding = b, .count = 1 };
    (void)xQueueSend(s_act_q, &q, 0);
}

esp_err_t knob_custom_reset_defaults(void)
{
    if (!s_mtx) return ESP_ERR_INVALID_STATE;
    lx_knob_config_t def;
    load_default_config(&def);
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    esp_err_t rc = save_cfg_nvs(&def);
    if (rc == ESP_OK) {
        s_cfg = def;
        s_live_haptic_override = 0xFF;
    }
    xSemaphoreGive(s_mtx);
    if (rc == ESP_OK) knob_custom_sync_to_knob();
    return rc;
}

esp_err_t knob_custom_on_uart_input(const uint8_t *payload, size_t len)
{
    if (!payload || len < 3 || !s_mtx) return ESP_ERR_INVALID_ARG;
    uint8_t kind = payload[0];
    int8_t delta = (int8_t)payload[1];
    uint8_t held = payload[2];

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    uint8_t trig_mode = s_cfg.trigger_mode;
    xSemaphoreGive(s_mtx);

    if (kind == 1 && delta != 0) {
        if (trig_mode == LX_KNOB_MODE_WHEEL_CLICK) {
            cycle_preset_and_sync(delta > 0 ? 1 : -1);
            return ESP_OK;
        }
        if (trig_mode == LX_KNOB_MODE_WHEEL_CCW_FIRE) {
            if (delta > 0) {
                cycle_preset_and_sync(1);
            } else {
                fire_wheel_primary(LX_KNOB_TRIG_CCW);
            }
            return ESP_OK;
        }
        unsigned steps = (unsigned)(delta > 0 ? delta : -delta);
        lx_knob_trigger_t trig = delta > 0
                                     ? (held ? LX_KNOB_TRIG_HOLD_CW : LX_KNOB_TRIG_CW)
                                     : (held ? LX_KNOB_TRIG_HOLD_CCW : LX_KNOB_TRIG_CCW);
        enqueue_trigger(trig, steps);
        return ESP_OK;
    }
    if (kind == 2) {
        if (trig_mode == LX_KNOB_MODE_WHEEL_CLICK || trig_mode == LX_KNOB_MODE_WHEEL_CCW_FIRE) {
            fire_wheel_primary(LX_KNOB_TRIG_CW);
        } else {
            enqueue_trigger(LX_KNOB_TRIG_CLICK, 1);
        }
        return ESP_OK;
    }
    if (kind == 3) {
        xSemaphoreTake(s_mtx, portMAX_DELAY);
        if (delta != 0) s_cfg.flags |= 0x01;
        else s_cfg.flags &= (uint8_t)~0x01;
        (void)save_cfg_nvs(&s_cfg);
        xSemaphoreGive(s_mtx);
        /* 无论进入还是长按退出自定义模式，均同步更新 knob_link 中的 s_latest_cfg 缓存 */
        knob_custom_sync_to_knob();
        return ESP_OK;
    }
    return ESP_ERR_INVALID_ARG;
}

esp_err_t knob_custom_on_uart_telemetry(const uint8_t *payload, size_t len)
{
    if (!payload || len < 6 || !s_mtx) return ESP_ERR_INVALID_ARG;
    int16_t ang = (int16_t)((uint16_t)payload[2] | ((uint16_t)payload[3] << 8));
    int16_t pos = (int16_t)((uint16_t)payload[4] | ((uint16_t)payload[5] << 8));
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_telem.mode = payload[0];
    s_telem.pressed = (uint8_t)(payload[1] & 0x01u);
    s_telem.angle_decideg = ang;
    s_telem.position = pos;
    if (len >= 11) {
        s_telem.strain_press_pct = payload[6];
        s_telem.strain_debounce_ms = payload[7];
        s_telem.strain_live_load_pct = payload[8];
        s_telem.strain_span_div16 = (uint16_t)payload[9] | ((uint16_t)payload[10] << 8);
    }
    if (len >= 18) {
        s_telem.screen_id = payload[11];
        s_telem.focus_idx = payload[12];
        s_telem.sub_value = payload[13];
        s_telem.knob_batt_pct = payload[14];
        s_telem.ui_flags = payload[15];
        s_telem.pomo_rem_sec = (uint16_t)payload[16] | ((uint16_t)payload[17] << 8);
    } else {
        s_telem.knob_batt_pct = 0xFFu;
    }
    s_telem.last_rx_us = esp_timer_get_time();
    xSemaphoreGive(s_mtx);
    return ESP_OK;
}

size_t knob_custom_encode_telemetry(uint8_t out[LX_KNOB_TELEM_BYTES])
{
    memset(out, 0, LX_KNOB_TELEM_BYTES);
    out[0] = LX_V3_OK;
    if (!s_mtx) return LX_KNOB_TELEM_BYTES;
    int64_t now_us = esp_timer_get_time();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    bool rx_fresh = s_telem.last_rx_us > 0 && (now_us - s_telem.last_rx_us) <= 2500000LL;
    uint8_t preset = s_cfg.active_preset & 0x03;
    uint8_t custom_en = (s_cfg.flags & 0x01) ? 1 : 0;
    bool is_online = knob_link_online() && rx_fresh;
    out[1] = (uint8_t)((is_online ? 1u : 0u) | (knob_link_wireless_active() ? 2u : 0u));
    out[2] = s_telem.mode;
    out[3] = s_telem.pressed;
    out[4] = preset;
    out[5] = custom_en;
    out[6] = (uint8_t)(s_telem.angle_decideg & 0xFF);
    out[7] = (uint8_t)((uint16_t)s_telem.angle_decideg >> 8);
    out[8] = (uint8_t)(s_telem.position & 0xFF);
    out[9] = (uint8_t)((uint16_t)s_telem.position >> 8);
    out[10] = s_telem.strain_press_pct;
    out[11] = s_telem.strain_debounce_ms;
    out[12] = s_telem.strain_live_load_pct;
    out[13] = (uint8_t)(s_telem.strain_span_div16 & 0xFF);
    out[14] = (uint8_t)(s_telem.strain_span_div16 >> 8);
    out[15] = s_telem.screen_id;
    out[16] = s_telem.focus_idx;
    out[17] = s_telem.sub_value;
    out[18] = s_telem.knob_batt_pct ? s_telem.knob_batt_pct : (is_online ? 0 : 0xFFu);
    out[19] = (uint8_t)(s_telem.ui_flags | (knob_link_wireless_active() ? 0x01u : 0u));
    out[20] = (uint8_t)(s_telem.pomo_rem_sec & 0xFF);
    out[21] = (uint8_t)(s_telem.pomo_rem_sec >> 8);
    xSemaphoreGive(s_mtx);
    return LX_KNOB_TELEM_BYTES;
}

lx_v3_status_t knob_custom_v3_action(const uint8_t *payload, size_t len, uint8_t reply_out[6])
{
    memset(reply_out, 0, 6);
    if (!payload || len < 2 || !s_mtx) {
        reply_out[0] = LX_V3_ERR_INVALID_ARG;
        return LX_V3_ERR_INVALID_ARG;
    }
    uint8_t op = payload[0];
    uint8_t a0 = payload[1];
    uint8_t a1 = len >= 3 ? payload[2] : 0;
    uint8_t a2 = len >= 4 ? payload[3] : 0;

    lx_v3_status_t st = LX_V3_OK;
    if (op == 1) {
        /* Rotate by delta_steps: a0 = int8 steps, a1 = bit0(trigger_action) */
        int8_t steps = (int8_t)a0;
        if (steps == 0 || steps < -32 || steps > 32) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            bool trig = (a1 & 1) != 0;
            bool custom_on = false;
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            custom_on = (s_cfg.flags & 0x01) != 0;
            xSemaphoreGive(s_mtx);
            /* Forward physical spin to FOC knob; if Custom Mode is on and trigger requested,
             * execute the bound key/action directly so it works even if UART RX is idle! */
            (void)knob_send_motor_cmd(1, a0, (trig && !custom_on) ? 1 : 0, 0);
            if (trig && custom_on) {
                unsigned abs_s = (unsigned)(steps > 0 ? steps : -steps);
                enqueue_trigger(steps > 0 ? LX_KNOB_TRIG_CW : LX_KNOB_TRIG_CCW, abs_s);
            }
        }
    } else if (op == 2) {
        /* Rotate by degrees: a0..a1 = int16 LE deg (-360..360), a2 = bit0(trigger_action) */
        if (len < 3) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            int16_t deg = (int16_t)((uint16_t)a0 | ((uint16_t)a1 << 8));
            if (deg < -720 || deg > 720 || deg == 0) {
                st = LX_V3_ERR_INVALID_ARG;
            } else {
                (void)knob_send_motor_cmd(2, a0, a1, a2);
            }
        }
    } else if (op == 3) {
        /* Haptic pulse: a0 = 1..3 */
        if (a0 < 1 || a0 > 3) st = LX_V3_ERR_INVALID_ARG;
        else (void)knob_send_motor_cmd(3, a0, 0, 0);
    } else if (op == 4) {
        /* Virtual press: a0 = 1(short click), 2(long press/back) */
        if (a0 == 1) {
            bool custom_on = false;
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            custom_on = (s_cfg.flags & 0x01) != 0;
            xSemaphoreGive(s_mtx);
            if (custom_on) {
                (void)knob_send_motor_cmd(3, 1, 0, 0);
                enqueue_trigger(LX_KNOB_TRIG_CLICK, 1);
            } else {
                (void)knob_send_motor_cmd(4, 1, 0, 0);
            }
        } else if (a0 == 2) {
            (void)knob_send_motor_cmd(4, 2, 0, 0);
        } else {
            st = LX_V3_ERR_INVALID_ARG;
        }
    } else if (op == 5) {
        /* Select preset (a0 = 0..3 or 0xFF keep) & toggle custom mode (a1 = 0/1/0xFF keep) */
        if ((a0 != 0xFF && a0 >= LX_KNOB_PRESET_COUNT) || (a1 != 0 && a1 != 1 && a1 != 0xFF)) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            if (a0 < LX_KNOB_PRESET_COUNT) s_cfg.active_preset = a0;
            if (a1 == 1) s_cfg.flags |= 0x01;
            else if (a1 == 0) s_cfg.flags &= (uint8_t)~0x01;
            s_live_haptic_override = 0xFF;
            (void)save_cfg_nvs(&s_cfg);
            xSemaphoreGive(s_mtx);
            knob_custom_sync_to_knob();
        }
    } else if (op == 6) {
        /* Live haptic profile preview (a0 = 0..10) */
        if (a0 > 10) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            s_live_haptic_override = a0;
            xSemaphoreGive(s_mtx);
            (void)knob_send_motor_cmd(4, 5, a0, 0);
        }
    } else if (op == 7) {
        /* Strain gauge sensitivity tuning & zero tare:
         * a0 = press_pct (0=keep, 15..160), a1 = debounce_ms (0=keep, 40..240),
         * a2 = flags (bit0=save_nvs, bit1=tare_zero) */
        bool ok_p = (a0 == 0) || (a0 >= 15 && a0 <= 160);
        bool ok_d = (a1 == 0) || (a1 >= 40 && a1 <= 240);
        bool has_op = (a0 != 0) || (a1 != 0) || ((a2 & 0x03) != 0);
        if (!ok_p || !ok_d || !has_op || (a2 & ~0x03u) != 0) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            (void)knob_send_motor_cmd(7, a0, a1, a2);
        }
    } else if (op == 8) {
        /* 1:1 live absolute target angle servo follow:
         * a0..a1 = uint16 LE target_decideg (0..3599 = 0.0°..359.9°),
         * a2 = flags (bit0=emit_detents, bit1=release) */
        if (len < 3 || (a2 & ~0x03u) != 0) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            uint16_t ddeg = (uint16_t)a0 | ((uint16_t)a1 << 8);
            if (ddeg >= 3600u) {
                st = LX_V3_ERR_INVALID_ARG;
            } else {
                (void)knob_send_motor_cmd(8, a0, a1, a2);
            }
        }
    } else if (op == 9) {
        /* Set knob off-dock battery hold mode:
         * a0 = 0(dial_only) | 1(idle_10m) | 2(follow_kb) | 3(dial_and_custom), a2 = bit0(save_nvs) */
        if (a0 > 3 || (a2 & ~0x01u) != 0) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            (void)knob_send_motor_cmd(9, a0, 0, a2);
        }
    } else if (op == 10) {
        /* Phase B: Mirror navigate round screen: a0 = screen_id (0..14), a1 = focus_idx (or 0xFF), a2 = sub_value (or 0xFF) */
        if (a0 > 14) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            (void)knob_send_motor_cmd(10, a0, len >= 3 ? a1 : 0xFF, len >= 4 ? a2 : 0xFF);
        }
    } else if (op == 11) {
        /* Phase B: Pomodoro control: a0 = 0(stop/reset) | 1(start) | 2(pause) | 3(set_min), a1 = minutes (1..60 or 0 keep) */
        if (a0 > 3 || a1 > 60) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            (void)knob_send_motor_cmd(11, a0, a1, a2);
        }
    } else if (op == 12) {
        /* Phase B: Dismiss active physical notification card on knob round screen */
        (void)knob_send_motor_cmd(12, 0, 0, 0);
    } else if (op == 13) {
        /* Phase B: Push physical notification card to knob over LX v3:
         * [13, icon_id, r, g, b, pulse_lvl, dur_s, title_len, title..., body...] */
        if (len < 8) {
            st = LX_V3_ERR_INVALID_ARG;
        } else {
            uint8_t icon_id = payload[1];
            uint8_t r = payload[2], g = payload[3], b = payload[4];
            uint8_t pulse_lvl = payload[5];
            uint8_t dur_s = payload[6];
            uint8_t tlen = payload[7];
            if (8u + tlen > len || tlen > 24u) {
                st = LX_V3_ERR_INVALID_ARG;
            } else {
                char title[25] = {0};
                char body[33] = {0};
                if (tlen) memcpy(title, payload + 8, tlen);
                size_t blen = len - (8u + tlen);
                if (blen > 32u) blen = 32u;
                if (blen) memcpy(body, payload + 8u + tlen, blen);
                (void)knob_send_notify_card(icon_id, r, g, b, pulse_lvl, 0, dur_s, title, body);
                user_controls_trigger_notify(LX_NOTIFY_FX_WAVE, r, g, b, 1800, 0);
            }
        }
    } else {
        st = LX_V3_ERR_UNSUPPORTED;
    }

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    uint8_t preset = s_cfg.active_preset & 0x03;
    uint8_t custom_en = (s_cfg.flags & 0x01) ? 1 : 0;
    uint8_t hp = s_live_haptic_override <= 10 ? s_live_haptic_override : s_cfg.presets[preset].haptic_profile;
    xSemaphoreGive(s_mtx);

    reply_out[0] = (uint8_t)st;
    reply_out[1] = op;
    reply_out[2] = preset;
    reply_out[3] = custom_en;
    reply_out[4] = hp;
    reply_out[5] = knob_link_online() ? 1 : 0;
    return st;
}
