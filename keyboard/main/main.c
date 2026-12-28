#include <stdio.h>
#include <string.h>
#include <inttypes.h>
#include "esp_app_desc.h"
#include "board.h"
#include "battery_led.h"
#include "status_led.h"
#include "activation_ui.h"
#include "power_policy.h"
#include "bsp_rocker.h"
#include "app_timer.h"
#include "sle_keys.h"
#include "bringup_usb.h"
#include "usb_keys.h"
#include "input_core.h"
#include "custom_keys.h"
#include "lighting_settings.h"
#include "unicode_keys.h"
#include "text_keys.h"
#include "voice_focus.h"
#include "voice_capture.h"
#include "voice_duplex.h"
#include "chat_official.h"
#include "asr_baidu.h"
#include "chat_client.h"
#include "chat_protocol.h"
#include "voice_opus.h"
#include "radio_keys.h"
#include "lx_protocol.h"
#include "ble_keys.h"
#include "hid_mouse.h"
#include "mouse_queue.h"
#include "consumer_queue.h"
#include "knob_link.h"
#include "knob_custom.h"
#include "touch_bar.h"
#include "diag_log.h"
#include "typing_stats.h"
#include "via_keymap.h"
#include "keypad_link.h"
#include "user_controls.h"
#include "network_link.h"
#include "device_setup.h"
#include "link_control.h"
#include "lx_v3.h"
#include "net_services.h"
#include "esp_ota_ops.h"
#include "sdkconfig.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "driver/uart_vfs.h"
#include "esp_attr.h"
#include "esp_flash.h"
#include "esp_heap_caps.h"
#include "esp_idf_version.h"
#include "esp_psram.h"
#include "esp_sleep.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

static volatile bool s_host;
static uint8_t s_mode;
static uint8_t s_usb_policy = LX_USB_POLICY_HID_CDC;
static uint8_t s_saved_mode;
static uint8_t s_saved_usb_policy = LX_USB_POLICY_HID_CDC;
static volatile bool s_switching;
static SemaphoreHandle_t s_usb_role_lock;
#define LX_RTC_VBUS_PROBE_MAGIC 0x4C585642u
static RTC_NOINIT_ATTR uint32_t s_rtc_vbus_probe_magic;

typedef struct {
    uint8_t mode;
    uint8_t usb_policy;
    uint8_t ble_slot; /* 0..2 for KVM direct BLE slot jump, 0xFF = unchanged */
    bool already_saved;
    uint16_t defer_ms;
} mode_req_t;

#ifdef CONFIG_LX_EDITION_PURE
#define LX_PURE_HOT_SWITCH 1
#else
#define LX_PURE_HOT_SWITCH 0
#endif

static SemaphoreHandle_t s_mode_switch_lock;
static volatile uint32_t s_mode_epoch;
static volatile bool s_eager_press = true;
static volatile bool s_nkro_enabled = true;

static void push_knob_hud(bool kvm_toast)
{
    uint16_t wpm = 0, peak = 0;
    uint32_t strokes = 0;
    bool typing_now = false;
    typing_stats_get_live(&wpm, &peak, &strokes, &typing_now);
    ble_v3_status_t ble = {0};
    ble_keys_v3_status(&ble);
    char label[14];
    switch (s_mode) {
        case LX_INPUT_USB:    snprintf(label, sizeof(label), "USB PC"); break;
        case LX_INPUT_BLE:    snprintf(label, sizeof(label), "BLE #%u", (unsigned)(ble.active_slot + 1u)); break;
        case LX_INPUT_WIFI:   snprintf(label, sizeof(label), "Wi-Fi"); break;
        case LX_INPUT_ESPNOW: snprintf(label, sizeof(label), "ESP-NOW"); break;
        case LX_INPUT_SLE:    snprintf(label, sizeof(label), "SLE"); break;
        default:              snprintf(label, sizeof(label), "MODE %u", s_mode); break;
    }
    uint8_t flags = (uint8_t)((typing_now ? 1u : 0u) |
                              (kvm_toast ? 2u : 0u) |
                              (LX_PURE_HOT_SWITCH ? 4u : 0u) |
                              (s_nkro_enabled ? 8u : 0u) |
                              (s_eager_press ? 16u : 0u));
    knob_send_typing_hud(wpm, peak, strokes, s_mode, ble.active_slot, flags, label);
}

static void v3_get_input_cfg(lx_v3_input_cfg_t *out)
{
    if (!out) return;
    out->eager_press = s_eager_press;
    out->nkro_enabled = s_nkro_enabled;
}

static lx_v3_status_t v3_set_input_cfg(uint8_t eager_req, uint8_t nkro_req, lx_v3_input_cfg_t *out)
{
    if ((eager_req != 0 && eager_req != 1 && eager_req != 0xFF) ||
        (nkro_req != 0 && nkro_req != 1 && nkro_req != 0xFF)) {
        return LX_V3_ERR_INVALID_ARG;
    }
    bool next_eager = (eager_req == 0xFF) ? s_eager_press : (eager_req == 1);
    bool next_nkro = (nkro_req == 0xFF) ? s_nkro_enabled : (nkro_req == 1);
    nvs_handle_t h;
    if (nvs_open("lx_dev", NVS_READWRITE, &h) == ESP_OK) {
        (void)nvs_set_u8(h, "eager_db", next_eager ? 1 : 0);
        (void)nvs_set_u8(h, "usb_nkro", next_nkro ? 1 : 0);
        (void)nvs_commit(h);
        nvs_close(h);
    }
    s_eager_press = next_eager;
    s_nkro_enabled = next_nkro;
    usb_keys_set_nkro(next_nkro);
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "input cfg eager=%u nkro=%u", next_eager ? 1 : 0, next_nkro ? 1 : 0);
    if (out) {
        out->eager_press = next_eager;
        out->nkro_enabled = next_nkro;
    }
    return LX_V3_OK;
}

static esp_err_t text_encoding_setting(uint8_t encoding);
static bool text_request(const char *utf8);

static void knob_play_macro(uint8_t macro_id)
{
    char mtxt[128];
    if (via_keymap_get_macro_text(macro_id, mtxt, sizeof(mtxt)) > 0) {
        (void)text_request(mtxt);
    }
}

static lx_v3_status_t v3_reset_module(uint8_t module_id)
{
    if (device_setup_busy() || s_switching || power_policy_shutting_down()) {
        return LX_V3_ERR_BUSY;
    }
    bool all = (module_id == LX_RESET_MOD_ALL);
    if (!all && (module_id < LX_RESET_MOD_LIGHTING || module_id > LX_RESET_MOD_INPUT)) {
        return LX_V3_ERR_INVALID_ARG;
    }
    esp_err_t rc = ESP_OK;
    if (all || module_id == LX_RESET_MOD_LIGHTING) {
        esp_err_t r1 = user_controls_lighting_reset();
        esp_err_t r2 = battery_led_palette_reset_defaults();
        battery_led_display_set(true);
        battery_led_display_save();
        if (rc == ESP_OK && r1 != ESP_OK) rc = r1;
        if (rc == ESP_OK && r2 != ESP_OK) rc = r2;
    }
    if (all || module_id == LX_RESET_MOD_KEYMAP) {
        esp_err_t r1 = via_keymap_reset_defaults(true);
        const uint8_t def_custom[LX_CUSTOM_KEY_COUNT] = {0x4c, LX_CUSTOM_POWER_PREVIEW};
        esp_err_t r2 = custom_keys_save(def_custom);
        if (rc == ESP_OK && r1 != ESP_OK) rc = r1;
        if (rc == ESP_OK && r2 != ESP_OK) rc = r2;
    }
    if (all || module_id == LX_RESET_MOD_KNOB) {
        esp_err_t r1 = knob_custom_reset_defaults();
        if (rc == ESP_OK && r1 != ESP_OK) rc = r1;
    }
    if (all || module_id == LX_RESET_MOD_POWER) {
        const power_settings_t def_pwr = {
            .lights_off_s = 180,
            .standby_s = 600,
            .shutdown_s = 1800,
            .low_battery_percent = 0,
        };
        esp_err_t r1 = power_settings_set(&def_pwr);
        if (rc == ESP_OK && r1 != ESP_OK) rc = r1;
    }
    if (all || module_id == LX_RESET_MOD_TOUCH_BAR) {
        esp_err_t r1 = touch_bar_reset_defaults();
        if (rc == ESP_OK && r1 != ESP_OK) rc = r1;
    }
    if (all || module_id == LX_RESET_MOD_INPUT) {
        lx_v3_status_t st = v3_set_input_cfg(1, 1, NULL);
        esp_err_t r2 = text_encoding_setting(LX_TEXT_GBK);
        if (rc == ESP_OK && st != LX_V3_OK) rc = ESP_FAIL;
        if (rc == ESP_OK && r2 != ESP_OK) rc = r2;
    }
    user_controls_wake();
    power_policy_activity();
    diag_log_add(rc == ESP_OK ? DIAG_LVL_INFO : DIAG_LVL_WARN, DIAG_CAT_SYS,
                 "reset mod=0x%02X rc=%d", module_id, (int)rc);
    return (rc == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
}

/* USB stays at 2 kHz; wireless idle scanning steps down to 1000/500/250 Hz, and 50 Hz in pseudo-off standby. */
typedef enum {
    SCAN_STATE_ACTIVE = 0,
    SCAN_STATE_IDLE,
    SCAN_STATE_DEEP_IDLE,
    SCAN_STATE_SLEEP,
    SCAN_STATE_STANDBY,
} scan_state_t;
#define SCAN_PERIOD_ACTIVE_US     500       /* 2000 Hz */
#define SCAN_PERIOD_IDLE_US       1000      /* 1000 Hz */
#define SCAN_PERIOD_DEEP_IDLE_US  2000      /* 500 Hz */
#define SCAN_PERIOD_SLEEP_US      4000      /* 250 Hz */
#define SCAN_PERIOD_STANDBY_US    20000     /* 50 Hz (pseudo-off deep standby, <20 ms key wake) */
#define IDLE_US_TO_IDLE           30000000LL
#define IDLE_US_TO_DEEP_IDLE      90000000LL
#define IDLE_US_TO_SLEEP          300000000LL

/* 摇杆开关：0=屏蔽摇杆(不初始化、不读方向)，1=启用摇杆。 */
#define ROCKER_ENABLED 0

static lx_key_report_t s_test_report;
static bool s_test_physical;
static int64_t s_test_until;
static int64_t s_mouse_test_until;
static int64_t s_consumer_test_until;
static uint16_t s_consumer_test;
static void consumer_input(uint16_t usage);
static void mouse_input(const lx_mouse_sample_t *sample);
static uint32_t s_test_sequence;
static TaskHandle_t s_load_task;
static QueueHandle_t s_modes;
static esp_err_t save_mode_policy_nvs(uint8_t mode, uint8_t usb_policy)
{
    nvs_handle_t handle;
    esp_err_t result = nvs_open("lx_dev", NVS_READWRITE, &handle);
    if (result != ESP_OK) return result;
    result = nvs_set_u8(handle, "mode", mode);
    if (result == ESP_OK) result = nvs_set_u8(handle, "usb_pol", usb_policy);
    if (result == ESP_OK) result = nvs_set_u8(handle, "usb_policy", usb_policy);
    if (result == ESP_OK) result = nvs_commit(handle);
    nvs_close(handle);
    return result;
}
static esp_err_t request_mode(uint8_t mode)
{
    if(mode>4 && mode!=253 && mode!=254 && mode!=255) return ESP_ERR_NOT_SUPPORTED;
    if(power_policy_shutting_down()) return ESP_ERR_INVALID_STATE;
    mode_req_t req = {.mode = mode, .usb_policy = s_usb_policy, .ble_slot = 0xFF, .already_saved = false, .defer_ms = 0};
    if(mode<=4) {
        uint8_t next_in = 0, next_pol = 0;
        lx_v3_status_t st = lx_v3_resolve_mode_policy_ex(
            s_mode, s_usb_policy, mode, LX_USB_POLICY_KEEP,
            board_hw_version() == BOARD_HW_V1_SW6224, LX_PURE_HOT_SWITCH != 0,
            &next_in, &next_pol);
        if (st == LX_V3_ERR_UNSUPPORTED) return ESP_ERR_NOT_SUPPORTED;
        if (st != LX_V3_OK) return ESP_ERR_INVALID_ARG;
        req.mode = next_in;
        req.usb_policy = next_pol;
        power_policy_activity();
    }
    return s_modes && xQueueOverwrite(s_modes,&req)==pdTRUE?ESP_OK:ESP_ERR_INVALID_STATE;
}
static esp_err_t request_kvm_ble_slot(uint8_t slot)
{
    if (slot >= LX_V3_BLE_SLOT_COUNT) return ESP_ERR_INVALID_ARG;
    if (power_policy_shutting_down()) return ESP_ERR_INVALID_STATE;
    uint8_t next_in = LX_INPUT_BLE, next_pol = s_usb_policy;
    lx_v3_status_t st = lx_v3_resolve_mode_policy_ex(
        s_mode, s_usb_policy, LX_INPUT_BLE, LX_USB_POLICY_KEEP,
        board_hw_version() == BOARD_HW_V1_SW6224, LX_PURE_HOT_SWITCH != 0,
        &next_in, &next_pol);
    if (st != LX_V3_OK) return ESP_ERR_INVALID_ARG;
    mode_req_t req = {
        .mode = next_in,
        .usb_policy = next_pol,
        .ble_slot = slot,
        .already_saved = false,
        .defer_ms = 0,
    };
    power_policy_activity();
    return s_modes && xQueueOverwrite(s_modes, &req) == pdTRUE ? ESP_OK : ESP_ERR_INVALID_STATE;
}
static void v3_get_status(lx_v3_runtime_status_t *out)
{
    if (!out) return;
    out->active_input = s_mode;
    out->saved_input = s_saved_mode;
    out->active_usb_policy = s_usb_policy;
    out->saved_usb_policy = s_saved_usb_policy;
    out->usb_role = s_host ? 1 : 0;
    out->switching = s_switching;
}
#if LX_PURE_HOT_SWITCH
static esp_err_t hot_switch_mode(uint8_t mode, uint8_t usb_policy, bool already_saved, bool show_effect);
#endif
static lx_v3_mode_result_t v3_set_mode(lx_v3_route_t route, uint8_t req_input, uint8_t req_policy)
{
    lx_v3_mode_result_t res = {
        .status = LX_V3_ERR_FAILED,
        .target_input = s_saved_mode,
        .target_usb_policy = s_saved_usb_policy,
        .active_input = s_mode,
        .active_usb_policy = s_usb_policy,
    };
    if (device_setup_busy() || s_switching || power_policy_shutting_down()) {
        res.status = LX_V3_ERR_BUSY;
        return res;
    }
    uint8_t next_in = 0, next_pol = 0;
    lx_v3_status_t st = lx_v3_resolve_mode_policy_ex(
        s_mode, s_usb_policy, req_input, req_policy,
        board_hw_version() == BOARD_HW_V1_SW6224, LX_PURE_HOT_SWITCH != 0,
        &next_in, &next_pol);
    if (st != LX_V3_OK) {
        res.status = st;
        return res;
    }
    res.target_input = next_in;
    res.target_usb_policy = next_pol;
    if (next_in == s_mode && next_pol == s_usb_policy &&
        next_in == s_saved_mode && next_pol == s_saved_usb_policy) {
        res.status = LX_V3_OK;
        return res;
    }
    if (save_mode_policy_nvs(next_in, next_pol) != ESP_OK) {
        res.status = LX_V3_ERR_FAILED;
        return res;
    }
    s_saved_mode = next_in;
    s_saved_usb_policy = next_pol;
    power_policy_activity();
#if LX_PURE_HOT_SWITCH
    /* Pure 方案 A：USB CDC 常驻不掉线，同步热切后直接返回 OK 与新状态；
     * 若经 BLE 通道请求切离 BLE，则延后 120ms 在 mode_task 热切以确保 BLE 应答先发出。 */
    if (route == LX_V3_ROUTE_BLE && s_mode == LX_INPUT_BLE && next_in != LX_INPUT_BLE) {
        mode_req_t req = {.mode = next_in, .usb_policy = next_pol, .ble_slot = 0xFF, .already_saved = true, .defer_ms = 120};
        if (!s_modes || xQueueOverwrite(s_modes, &req) != pdTRUE) {
            res.status = LX_V3_ERR_BUSY;
            return res;
        }
        res.status = LX_V3_OK;
        return res;
    }
    if (hot_switch_mode(next_in, next_pol, true, true) != ESP_OK) {
        res.status = LX_V3_ERR_FAILED;
        return res;
    }
    res.active_input = s_mode;
    res.active_usb_policy = s_usb_policy;
    res.status = LX_V3_OK;
    return res;
#else
    (void)route;
    mode_req_t req = {.mode = next_in, .usb_policy = next_pol, .ble_slot = 0xFF, .already_saved = true, .defer_ms = 200};
    if (!s_modes || xQueueOverwrite(s_modes, &req) != pdTRUE) {
        res.status = LX_V3_ERR_BUSY;
        return res;
    }
    res.status = LX_V3_ACCEPTED_REBOOT;
    return res;
#endif
}
static esp_err_t request_shutdown(void) { return request_mode(254); }
static esp_err_t knob_command(uint8_t type,const uint8_t *p,size_t n)
{
    if(type==0x10 && n==3 && p[0]<=4) {
        if(p[0]==LX_INPUT_BLE && (p[1]&0x80u) && (p[1]&0x03u)<LX_V3_BLE_SLOT_COUNT) {
            mode_req_t req = {
                .mode = LX_INPUT_BLE,
                .usb_policy = LX_USB_POLICY_KEEP,
                .ble_slot = (uint8_t)(p[1] & 0x03u),
                .already_saved = false,
                .defer_ms = 0,
            };
            return (s_modes && xQueueOverwrite(s_modes, &req) == pdTRUE) ? ESP_OK : ESP_ERR_INVALID_STATE;
        }
        if(p[0]==s_mode && s_mode==s_saved_mode) return ESP_OK;
        return request_mode(p[0]);
    }
    if(type==0x12) return knob_custom_on_uart_input(p,n);
    if(type==0x13) return knob_custom_on_uart_telemetry(p,n);
    if(type==0x14 && n>=1) {
        uint8_t mins = p[0];
        user_controls_trigger_notify(LX_NOTIFY_FX_WAVE, 0, 229, 160, 2600, 0);
        diag_log_add(DIAG_LVL_INFO, DIAG_CAT_KNOB, "pomodoro done %um", (unsigned)mins);
        return ESP_OK;
    }
    return user_controls_command(type,p,n);
}
static volatile bool s_load_stop;
static uint32_t s_unicode_request;
static bool s_unicode_cancel;
static lx_text_t s_text;
static lx_text_encoding_t s_text_encoding=LX_TEXT_GBK;
static bool s_physical;
static bool s_pinyin_pending;
static bool s_voice_text;
static unsigned s_text_interval_us=2000;
/* Fast complete key edges within a code; allow the native IME to commit each
 * character before the next VUC. Unbounded bursts delayed Windows rendering. */
static unsigned s_text_gap_us=60000;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static bool text_request_impl(const char *utf8,bool voice)
{
    portENTER_CRITICAL(&s_lock);lx_text_encoding_t encoding=s_text_encoding;portEXIT_CRITICAL(&s_lock);
    /* All four modes deliver HID through the configured input method. */
    lx_text_t text={0};if(!lx_text_begin_encoded(&text,utf8,encoding)) return false;
    portENTER_CRITICAL(&s_lock);
    bool accept=(!voice || voice_audio_ready()) && !s_switching && !s_physical && !s_unicode_cancel && !lx_text_busy(&s_text) && s_text_encoding==encoding;
    if(accept) {
        s_text=text;
        if(accept) s_voice_text=voice;
    }
    portEXIT_CRITICAL(&s_lock);
    return accept;
}
static bool text_request(const char *utf8) { return text_request_impl(utf8,false); }
static bool voice_text_request(const char *utf8) { return text_request_impl(utf8,true); }
static void voice_text_cancel(void)
{
    portENTER_CRITICAL(&s_lock);
    if(s_voice_text) { s_unicode_cancel=true;s_unicode_request=0; }
    portEXIT_CRITICAL(&s_lock);
}
static esp_err_t text_encoding_setting(uint8_t encoding)
{
    if(encoding>LX_TEXT_PINYIN) return ESP_ERR_INVALID_ARG;
    nvs_handle_t h;esp_err_t result=nvs_open("lx_dev",NVS_READWRITE,&h);
    if(result!=ESP_OK) return result;
    result=nvs_set_u8(h,"text_encoding",encoding);
    if(result==ESP_OK) result=nvs_commit(h);
    nvs_close(h);
    if(result==ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        s_text_encoding=encoding;s_unicode_cancel=true;s_unicode_request=0;
        /* The scan task clears any uncommitted IME composition before cancel. */
        portEXIT_CRITICAL(&s_lock);
    }
    return result;
}
static bool text_busy(void)
{
    portENTER_CRITICAL(&s_lock);bool busy=lx_text_busy(&s_text);portEXIT_CRITICAL(&s_lock);return busy;
}
static esp_err_t voice_setting(uint8_t op,const uint8_t *data,size_t n)
{
    if(op==12) return n==1?text_encoding_setting(data[0]):ESP_ERR_INVALID_ARG;
    return op<=9?asr_baidu_setting(op,data,n):chat_setting(op,data,n);
}
static struct {
    uint32_t samples,errors,changed,max_read_us,max_gap_us,over_2ms;
    uint32_t gap_buckets[41];
    uint8_t latest[BOARD_SCAN_BYTES];
} s_stats;

static void keyboard_submit_ex(const lx_key_report_t *report,const lx_nkro_report_t *nkro,uint32_t sequence,int64_t event_us)
{
    if(s_mode==1) ble_keys_submit(report,sequence,event_us);
    else if(s_mode==2) wifi_keys_submit(report,sequence,event_us);
    else if(s_mode==3) radio_keys_submit(report,sequence,event_us);
    else if(s_mode==4) sle_keys_submit(report,sequence,event_us);
    else if(nkro) usb_keys_submit_nkro(report,nkro,sequence,event_us);
    else usb_keys_submit(report,sequence,event_us);
}
static void keyboard_submit(const lx_key_report_t *report,uint32_t sequence,int64_t event_us)
{
    keyboard_submit_ex(report,NULL,sequence,event_us);
}
static void merge_nkro_report(lx_nkro_report_t *dst, const lx_key_report_t *kp)
{
    dst->modifiers |= kp->modifiers;
    for (unsigned k = 0; k < 6; k++) {
        uint8_t code = kp->keys[k];
        if (code && code < (LX_NKRO_BITS_BYTES * 8u)) {
            dst->bits[code / 8u] |= (uint8_t)(1u << (code % 8u));
        }
    }
}
static lx_key_report_t s_keypad_report;
static bool s_keypad_edge;
static lx_key_report_t s_knob_report;
static bool s_knob_edge;
static void keypad_submit(const lx_key_report_t *report)
{
    if (!report || s_switching) return;
    portENTER_CRITICAL(&s_lock);
    if (memcmp(&s_keypad_report, report, sizeof(s_keypad_report)) != 0) {
        s_keypad_report = *report;
        s_keypad_edge = true;
    }
    portEXIT_CRITICAL(&s_lock);
    power_policy_activity();
    keyboard_timer_wake_scan();
}
static void knob_key_submit(const lx_key_report_t *report)
{
    if (!report || s_switching) return;
    portENTER_CRITICAL(&s_lock);
    if (memcmp(&s_knob_report, report, sizeof(s_knob_report)) != 0) {
        s_knob_report = *report;
        s_knob_edge = true;
    }
    portEXIT_CRITICAL(&s_lock);
    power_policy_activity();
    keyboard_timer_wake_scan();
}
static bool merge_keypad_report(lx_key_report_t *dst, const lx_key_report_t *kp)
{
    bool active = kp->modifiers != 0;
    dst->modifiers |= kp->modifiers;
    for (unsigned k = 0; k < 6; k++) {
        uint8_t code = kp->keys[k];
        if (!code) continue;
        active = true;
        bool present = false;
        for (unsigned i = 0; i < 6; i++) {
            if (dst->keys[i] == code) { present = true; break; }
        }
        if (!present) {
            for (unsigned i = 0; i < 6; i++) {
                if (!dst->keys[i]) { dst->keys[i] = code; break; }
            }
        }
    }
    return active;
}
static void ime_cancel(int64_t event_us)
{
    lx_key_report_t escape={.keys={0x29}},release={0};
    keyboard_submit(&escape,0,event_us);keyboard_submit(&release,0,event_us);
}
static bool text_output_room(bool *pending)
{
    if(s_mode==1) return ble_keys_text_room(pending);
    if(s_mode==2) return wifi_keys_text_room(pending);
    if(s_mode==3) return radio_keys_text_room(pending);
    if(s_mode==4) return sle_keys_text_room(pending);
    return usb_keys_text_room(pending);
}
static uint8_t rocker_usage(rocker_dir_t dir)
{
    switch(dir) {
        case ROCKER_UP:    return 0x4C; /* Delete */
        case ROCKER_DOWN:  return 0x35; /* Grave ` */
        case ROCKER_LEFT:  return 0x50; /* Left Arrow */
        case ROCKER_RIGHT: return 0x4F; /* Right Arrow */
        default:           return 0;
    }
}

static bool scan_raw_activity(const lx_input_t *input,const uint8_t raw[LX_SCAN_BYTES])
{
    for(unsigned bit=0;bit<(input->extra_keys?LX_KEY_COUNT:74);bit++) {
        /* Ignore power/status lines, but include non-HID switches. */
        if(!lx_key_usage(bit) && bit!=67 && bit!=69 && bit!=82 && bit!=84) continue;
        uint8_t mask=0x80u>>(bit%8);
        bool changed=((raw[bit/8]^input->candidate[bit/8])&mask)!=0;
        bool held=!(raw[bit/8]&mask) && !(input->boot_held[bit/8]&mask);
        if(changed || held) return true;
    }
    return false;
}

static void scan_task(void *arg)
{
    (void)arg;
    scan_state_t scan_state=SCAN_STATE_ACTIVE;
    int64_t last_activity_us=esp_timer_get_time();
    int64_t previous=0;
    uint8_t raw[BOARD_SCAN_BYTES];
    lx_input_t input;
    /* 开机预热：丢弃前几次扫描，避免 74HC165 移位寄存器上电初值不稳，
     * 导致开机瞬间误判按键按下（表现为自动触发 Delete 等删除键）。 */
    for (unsigned i = 0; i < 20; i++) {
        board_scan(raw);
        vTaskDelay(pdMS_TO_TICKS(2));
    }
    const bool is_v1_hw = (board_hw_version() == BOARD_HW_V1_SW6224);
    lx_input_init(&input,true); /* FPC9: six switches at raw bits 82..87. */
    lx_input_set_v1_top_row(&input, is_v1_hw);
    lx_input_set_eager_press(&input, s_eager_press);
    lx_input_set_remap(&input, via_keymap_lookup, NULL);
    bool last_power_preview=false,last_ptt_activity=false,last_battery_toggle=false;
    lx_key_report_t last={0};
    lx_nkro_report_t last_nkro={0};
    uint32_t seen_mode_epoch=s_mode_epoch;
    uint32_t sequence=0;
    lx_unicode_t unicode={0};
    lx_key_report_t generated={0};
    int64_t unicode_next=0;
    int64_t last_hud_push_us=0;
    bool hud_was_typing=false;
    bool automatic_pending=false;
    uint16_t last_consumer=0,last_keymap_consumer=0,touch_vol_usage=0;
    int64_t touch_vol_until_us=0;
    bool rocker_active=false;
    while(1) {
        const int64_t begin=esp_timer_get_time();
        rocker_active=false;
        esp_err_t result=board_scan(raw);
        const uint32_t duration=(uint32_t)(esp_timer_get_time()-begin);
        /* Inspect raw edges before lx_input_scan updates the debounce candidate.
         * Failed scans must never inspect stale or partially written raw data. */
        bool raw_active=result==ESP_OK && !s_switching && scan_raw_activity(&input,raw);
        bool kb_awake=!power_policy_dark() && !power_policy_standby() && !power_policy_shutting_down();
        int8_t touch_swipe=0;
        bool touch_edge=result==ESP_OK && !s_switching &&
                        touch_bar_scan(raw,begin,is_v1_hw,kb_awake,&touch_swipe);
        if(touch_vol_usage && begin>=touch_vol_until_us) {
            touch_vol_usage=0;
            touch_vol_until_us=0;
            consumer_input(0);
        }
        if(touch_swipe!=0 && kb_awake) {
            touch_bar_cfg_t tcfg={0};
            touch_bar_cfg_get(&tcfg);
            power_policy_activity();
            if(tcfg.mode==TOUCH_BAR_MODE_HSCROLL) {
                int8_t gain=(int8_t)(tcfg.sensitivity<=2?1:(tcfg.sensitivity<=4?2:3));
                lx_mouse_sample_t ms={.pan=(int8_t)(touch_swipe*gain)};
                mouse_input(&ms);
            } else if(tcfg.mode==TOUCH_BAR_MODE_VOLUME) {
                touch_vol_usage=(touch_swipe>0)?0x00E9u:0x00EAu;
                touch_vol_until_us=begin+26000LL;
                consumer_input(touch_vol_usage);
            } else if(tcfg.mode==TOUCH_BAR_MODE_BRIGHTNESS) {
                int step=(int)touch_swipe*(8+(int)tcfg.sensitivity*4);
                user_controls_step_brightness(step);
            }
        }
        bool keypad_edge=false,keypad_active=false,knob_edge=false,knob_active=false;
        lx_key_report_t keypad_snapshot={0},knob_snapshot={0};
        portENTER_CRITICAL(&s_lock);
        keypad_edge=s_keypad_edge;
        s_keypad_edge=false;
        keypad_snapshot=s_keypad_report;
        knob_edge=s_knob_edge;
        s_knob_edge=false;
        knob_snapshot=s_knob_report;
        portEXIT_CRITICAL(&s_lock);
        if(keypad_edge || knob_edge) raw_active=true;
        if(touch_edge && kb_awake) {
            user_controls_wake();
            if(touch_bar_pad_mask()) {
                raw_active=true;
                power_policy_activity();
            }
        }
        if(raw_active && (power_policy_standby() || power_policy_dark())) power_policy_activity();
        if(s_mode==0 || raw_active) {
            last_activity_us=begin;
            if(scan_state!=SCAN_STATE_ACTIVE && app_timer_set_period_us(SCAN_PERIOD_ACTIVE_US)==ESP_OK)
                scan_state=SCAN_STATE_ACTIVE;
        }
        uint32_t gap=previous?(uint32_t)(begin-previous):0;
        previous=begin;
        portENTER_CRITICAL(&s_lock);
        bool mouse_release=s_mouse_test_until && begin>=s_mouse_test_until;
        if(mouse_release) s_mouse_test_until=0;
        portEXIT_CRITICAL(&s_lock);
        if(mouse_release) { lx_mouse_sample_t release={0};mouse_input(&release); }
        portENTER_CRITICAL(&s_lock);
        uint16_t consumer=begin<s_consumer_test_until?s_consumer_test:0;
        portEXIT_CRITICAL(&s_lock);
        if(consumer!=last_consumer) { consumer_input(consumer);last_consumer=consumer; }
        if(result==ESP_OK && !s_switching) {
            /* SW71 is wired to the 74HC165 chain, raw bit 69 (MSB first).
             * The schematic's separate GPIO9 connection is absent on this PCB. */
            power_policy_button((raw[69/8] & (0x80u>>(69%8)))==0);
            uint8_t custom[2];custom_keys_get(custom);lx_input_set_custom(&input,custom);
            lx_input_set_eager_press(&input, s_eager_press);
            bool key_changed=lx_input_scan(&input,raw,(uint32_t)begin);
            via_keymap_note_matrix(input.stable, is_v1_hw);
            /* Trigger reactive typing RGB + typing heatmap/WPM on rising key edges */
            for (unsigned b = 0; b < LX_KEY_COUNT; b++) {
                if (input.pressed_edges[b / 8u] & (0x80u >> (b % 8u))) {
                    user_controls_notify_key((uint8_t)b, is_v1_hw);
                    uint8_t led = user_controls_bit_to_led((uint8_t)b, is_v1_hw);
                    if (led < LX_HEATMAP_KEY_COUNT) typing_stats_note_key(led);
                }
            }
            if (input.macro_request < LX_VIA_MACRO_COUNT) {
                char mtxt[128];
                if (via_keymap_get_macro_text(input.macro_request, mtxt, sizeof(mtxt)) > 0) {
                    (void)text_request(mtxt);
                }
            }
            if (input.consumer_request != last_keymap_consumer) {
                last_keymap_consumer = input.consumer_request;
                consumer_input(last_keymap_consumer);
            }
            /* V1 硬件：按住右自定义键(bit 84)让旋钮进入下载模式(GPIO45 拉低)，
             * 用于串口烧录旋钮；松开回到键盘控制模式。 */
            if (is_v1_hw) {
                board_knob_comm_ctrl((raw[10] & 0x08) ? 1 : 0);
            }
            /* 只按变化沿计活动：一直按着的键（含卡键）不应无限刷新空闲计时。 */
            if(key_changed || input.ptt!=last_ptt_activity || input.power_preview!=last_power_preview)
                power_policy_activity();
            last_ptt_activity=input.ptt;
        }
        if(result==ESP_OK && !s_switching) {
            voice_ptt(input.ptt);
            if(input.power_preview!=last_power_preview) {
                last_power_preview=input.power_preview;
                knob_power_preview(input.power_preview);
            }
            if(input.mode_request<=4 && input.mode_request!=s_mode) {
                printf("LX_MODE_KEY mode=%u\n",input.mode_request);
                request_mode(input.mode_request);
            }
            if(input.ble_slot_request<LX_V3_BLE_SLOT_COUNT) {
                printf("LX_KVM_BLE_SLOT slot=%u\n",input.ble_slot_request);
                (void)request_kvm_ble_slot(input.ble_slot_request);
            }
            if(input.battery_toggle!=last_battery_toggle) {
                last_battery_toggle=input.battery_toggle;
                if(input.battery_toggle) {
                    battery_led_display_toggle();
                    power_policy_activity();
                    printf("LX_BATTERY_DISPLAY enabled=%u\n",battery_led_display_enabled());
                }
            }
            if(input.touch_mode_delta!=0) {
                uint8_t new_tm=touch_bar_cycle_mode(input.touch_mode_delta);
                user_controls_wake();
                power_policy_activity();
                printf("LX_TOUCH_MODE mode=%u\n",new_tm);
            }
            lx_key_report_t report=input.report;
            lx_nkro_report_t nkro_report=input.nkro_report;
            keypad_active=merge_keypad_report(&report,&keypad_snapshot);
            knob_active=merge_keypad_report(&report,&knob_snapshot);
            if(keypad_active) merge_nkro_report(&nkro_report,&keypad_snapshot);
            if(knob_active) merge_nkro_report(&nkro_report,&knob_snapshot);
#if ROCKER_ENABLED
            if (board_hw_version() == BOARD_HW_V1_SW6224) {
                uint8_t rocker_key = rocker_usage(bsp_rocker_read());
                rocker_active = (rocker_key != 0);
                if (rocker_key) {
                    bool present = false;
                    for (unsigned i = 0; i < 6; i++) {
                        if (report.keys[i] == rocker_key) present = true;
                    }
                    if (!present) {
                        for (unsigned i = 0; i < 6; i++) {
                            if (!report.keys[i]) { report.keys[i] = rocker_key; break; }
                        }
                    }
                }
            }
#endif
            uint32_t test_sequence=0;
            bool cancel_output=false,cancel_ime=false;
            /* Automatic text uses a shallow queue and never blocks key scan.
             * Physical reports still cancel it and take the normal fast path. */
            bool output_pending=false;
            bool text_room=text_output_room(&output_pending);
            portENTER_CRITICAL(&s_lock);
            /* The final Space may still be queued after the generator ends.
             * Keep cancellation armed until all generated edges have left the
             * transport; otherwise dropping that Space leaves raw VUC in IME. */
            if(!lx_text_busy(&s_text) && !output_pending) s_pinyin_pending=false;
            /* Limited F13/F14 diagnostic fixture enters the physical-priority
             * branch. It validates arbitration, not switch electrical timing. */
            bool physical_fixture=s_test_physical && begin<s_test_until;
            if(physical_fixture) { report=s_test_report;test_sequence=s_test_sequence; }
            bool physical=report.modifiers || report.keys[0];
            s_physical=physical;
            if(s_voice_text && !voice_audio_ready()) s_unicode_cancel=true;
            if(s_unicode_cancel) {
                s_voice_text=false;
                /* Windows may still be processing a committed report. Clear
                 * composition throughout an active Pinyin phrase, including
                 * inter-character gaps, before handing over to physical keys. */
                cancel_ime=s_pinyin_pending;
                s_pinyin_pending=false;
                cancel_output=automatic_pending;automatic_pending=false;
                unicode.active=false;lx_text_cancel(&s_text);generated=(lx_key_report_t){0};s_unicode_cancel=false;
            }
            if(physical) {
                cancel_ime|=s_pinyin_pending;
                s_pinyin_pending=false;
                cancel_output|=automatic_pending;automatic_pending=false;
                unicode.active=false; s_unicode_request=0; generated=(lx_key_report_t){0};
                lx_text_cancel(&s_text);
                if(!physical_fixture) s_test_until=0;
            } else if(s_unicode_request && !lx_text_busy(&s_text)) {
                lx_unicode_begin(&unicode,s_unicode_request); s_unicode_request=0; unicode_next=0;
            }
            if(!physical && lx_text_busy(&s_text)) {
                automatic_pending=true;
                unicode.active=false;s_unicode_request=0;
                if(begin>=unicode_next && text_room) {
                    lx_text_next(&s_text,&generated);
                    if(s_text.encoding==LX_TEXT_PINYIN) s_pinyin_pending=true;
                    unicode_next=begin+(s_text.encoding==LX_TEXT_PINYIN?s_text_interval_us:12000);
                    if(s_text.encoding==LX_TEXT_PINYIN && !s_text.pinyin_active) unicode_next+=s_text_gap_us;
                }
                report=generated;
            } else if(!physical && unicode.active) {
                automatic_pending=true;
                if(begin>=unicode_next) { lx_unicode_next(&unicode,&generated); unicode_next=begin+12000; }
                report=generated;
            } else if(begin<s_test_until && !physical) {
                report=s_test_report; test_sequence=s_test_sequence;
            }
            bool power_text_active=lx_text_busy(&s_text) || unicode.active;
            portEXIT_CRITICAL(&s_lock);
            /* A stale last HID report while the PC is disconnected is not
             * ongoing user activity and must not defeat auto power-off. */
            if(power_text_active) power_policy_activity();
            if(cancel_output) {
                if(s_mode==1) ble_keys_cancel_pending();
                else if(s_mode==2) wifi_keys_cancel_pending();
                else if(s_mode==3) radio_keys_cancel_pending();
                else if(s_mode==4) sle_keys_cancel_pending();
                else usb_keys_cancel_pending();
            }
            if(cancel_ime) ime_cancel(begin);
            if(seen_mode_epoch!=s_mode_epoch) {
                seen_mode_epoch=s_mode_epoch;
                memset(&last,0,sizeof(last));
                memset(&last_nkro,0,sizeof(last_nkro));
            }
            bool use_nkro_now = (s_mode == 0 && s_nkro_enabled && !power_text_active && !physical_fixture && begin >= s_test_until);
            bool diff = cancel_output || memcmp(&report,&last,sizeof(report))!=0 ||
                        (use_nkro_now && memcmp(&nkro_report,&last_nkro,sizeof(nkro_report))!=0);
            if(diff) {
                last=report;
                last_nkro=nkro_report;
                uint32_t seq=test_sequence?test_sequence:++sequence;
                keyboard_submit_ex(&report, use_nkro_now ? &nkro_report : NULL, seq, begin);
            }
            /* Push live WPM telemetry to Knob screen at ~4 Hz while typing (and once on decay to 0). */
            if(begin - last_hud_push_us >= 250000LL) {
                uint16_t cur_wpm = 0;
                bool typing_now = false;
                typing_stats_get_live(&cur_wpm, NULL, NULL, &typing_now);
                if(typing_now || hud_was_typing) {
                    last_hud_push_us = begin;
                    hud_was_typing = typing_now;
                    push_knob_hud(false);
                }
            }
        }
        portENTER_CRITICAL(&s_lock);
        s_stats.samples++;
        if(result!=ESP_OK) s_stats.errors++;
        else {
            if(memcmp(raw,s_stats.latest,sizeof(raw))) s_stats.changed++;
            memcpy(s_stats.latest,raw,sizeof(raw));
        }
        if(duration>s_stats.max_read_us) s_stats.max_read_us=duration;
        if(gap) {
            if(gap>s_stats.max_gap_us) s_stats.max_gap_us=gap;
            if(gap>2000) s_stats.over_2ms++;
            unsigned bucket=gap/100;
            s_stats.gap_buckets[bucket>40?40:bucket]++;
        }
        portEXIT_CRITICAL(&s_lock);
        /* Raw input wakes the scanner, not the debounced HID report. Keep
         * stable keys active until release has also completed debounce. */
        bool active = s_mode==0 || raw_active || keypad_active || knob_active || input.report.modifiers || input.report.keys[0] || rocker_active;
        if (active) {
            last_activity_us = begin;
            if (scan_state != SCAN_STATE_ACTIVE && app_timer_set_period_us(SCAN_PERIOD_ACTIVE_US)==ESP_OK)
                scan_state = SCAN_STATE_ACTIVE;
        } else {
            int64_t idle_us = begin - last_activity_us;
            scan_state_t target;
            uint32_t period_us;
            if (power_policy_standby())               { target = SCAN_STATE_STANDBY;   period_us = SCAN_PERIOD_STANDBY_US; }
            else if (idle_us >= IDLE_US_TO_SLEEP)     { target = SCAN_STATE_SLEEP;     period_us = SCAN_PERIOD_SLEEP_US; }
            else if (idle_us >= IDLE_US_TO_DEEP_IDLE) { target = SCAN_STATE_DEEP_IDLE; period_us = SCAN_PERIOD_DEEP_IDLE_US; }
            else if (idle_us >= IDLE_US_TO_IDLE)      { target = SCAN_STATE_IDLE;      period_us = SCAN_PERIOD_IDLE_US; }
            else                                      { target = SCAN_STATE_ACTIVE;    period_us = SCAN_PERIOD_ACTIVE_US; }
            if (scan_state != target && app_timer_set_period_us(period_us)==ESP_OK)
                scan_state = target;
        }
        keyboard_timer_wait_scan(500);
    }
}
static void consumer_input(uint16_t usage)
{
    if(s_switching) return;
    power_policy_activity();
    if(s_mode==1) ble_consumer_submit(usage);
    else if(s_mode==2) wifi_consumer_submit(usage);
    else if(s_mode==3) radio_consumer_submit(usage);
    else if(s_mode==4) sle_consumer_submit(usage);
    else if(s_mode==0) usb_consumer_submit(usage);
}
static void mouse_input(const lx_mouse_sample_t *sample)
{
    if(s_switching) return;
    power_policy_mouse(sample->buttons!=0,sample->x || sample->y || sample->wheel || sample->pan);
    if(s_mode==1) ble_mouse_submit(sample);
    else if(s_mode==2) wifi_mouse_submit(sample);
    else if(s_mode==3) radio_mouse_submit(sample);
    else if(s_mode==4) sle_mouse_submit(sample);
    else if(s_mode==0) usb_mouse_submit(sample);
}
static void host_packet(const lx_packet_t *packet,void *arg)
{
    (void)arg;
    if(packet->version==LX_PROTOCOL_V3) { lx_v3_receive(LX_V3_ROUTE_USB,packet);return; }
    if(packet->type==LX_MSG_CUSTOM_KEYS) custom_keys_receive(packet);
    else if(packet->type==LX_MSG_LIGHTING) lighting_settings_receive(packet);
    else if(packet->type==LX_MSG_POWER) power_settings_receive(packet);
    else if(packet->type==LX_MSG_ACTIVATION) activation_ui_receive(packet);
    else if(packet->type==LX_MSG_CONTROL) link_control_receive(LX_CONTROL_USB,packet);
    else if(packet->type==LX_MSG_HOST_STATS && packet->length==3) {
        knob_host_stats(packet->payload);
        bringup_usb_packet(LX_MSG_ACK,packet->sequence,NULL,0);
    } else if(packet->type==LX_MSG_SETUP) {
        device_setup_receive(packet);
    } else if(packet->type==LX_MSG_CONFIG) {
        esp_err_t result=network_apply_config(packet->payload,packet->length);
        uint8_t status[2]={(uint8_t)result,(uint8_t)(result>>8)};
        bringup_usb_packet(LX_MSG_ACK,packet->sequence,status,2);
    }
}
static void info(void)
{
    uint32_t flash=0; esp_flash_get_size(NULL,&flash);
    printf("LX_M1 role=keyboard ver=%s idf=%s flash=%lu psram=%u usb_role=%s usb_policy=%u gpio4=%d usb_mounted=%u mode=%u voice=%u\n",
        esp_app_get_description()->version,esp_get_idf_version(),(unsigned long)flash,(unsigned)esp_psram_get_size(),
        s_host?"host":"device",s_usb_policy,gpio_get_level(PIN_USB_MODE),s_host?0:bringup_usb_mounted(),s_mode,
#ifdef CONFIG_LX_VOICE_ENABLED
        1u
#else
        0u
#endif
    );
    printf("LX_SD mode=%u gpio6=%d active_low=1\n",s_mode,gpio_get_level(PIN_USB_SD_EN));
}
static void print_scan(void)
{
    portENTER_CRITICAL(&s_lock);
    __typeof__(s_stats) copy=s_stats;
    portEXIT_CRITICAL(&s_lock);
    printf("LX_M0 scan samples=%lu errors=%lu changes=%lu max_read_us=%lu max_gap_us=%lu over_2ms=%lu raw=",
        (unsigned long)copy.samples,(unsigned long)copy.errors,(unsigned long)copy.changed,
        (unsigned long)copy.max_read_us,(unsigned long)copy.max_gap_us,(unsigned long)copy.over_2ms);
    for(unsigned i=0;i<BOARD_SCAN_BYTES;i++) printf("%02x",copy.latest[i]);
    printf(" sw71_raw_down=%u histogram_100us=",(copy.latest[69/8] & (0x80u>>(69%8)))==0);
    for(unsigned i=0;i<41;i++) printf("%s%lu",i?",":"",(unsigned long)copy.gap_buckets[i]);
    printf("\n");
}
static void mode_switch_effect(uint8_t mode)
{
    /* Keep decorative pixels at roughly 25% of the channel range. */
    static const uint8_t colors[][3] = {
        {0, 192, 255},  /* USB */
        {0, 255, 160},  /* BLE */
        {0, 220, 64},   /* Wi-Fi */
        {200, 64, 255}, /* ESP-NOW */
        {255, 128, 32}, /* SLE */
    };
    enum { EFFECT_BRIGHTNESS = 64 };
    if(mode >= sizeof(colors)/sizeof(colors[0])) return;
    board_lights_off();
    for(unsigned i=0; i<2; i++) {
        uint8_t r=(uint8_t)((colors[mode][0]*EFFECT_BRIGHTNESS+127)/255);
        uint8_t g=(uint8_t)((colors[mode][1]*EFFECT_BRIGHTNESS+127)/255);
        uint8_t b=(uint8_t)((colors[mode][2]*EFFECT_BRIGHTNESS+127)/255);
        board_led_rgb(r,g,b,64);
        vTaskDelay(pdMS_TO_TICKS(120));
        board_lights_off();
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    printf("LX_M0 mode_effect target=%u brightness=%u\n", mode, EFFECT_BRIGHTNESS);
}
static esp_err_t usb_device_attach(bool cdc_only, bool enable_sd)
{
    esp_err_t rc = bringup_usb_start_ex(false, cdc_only);
    if (rc != ESP_OK) return rc;
    /* Keep D+ pull-up off while routing ESP32-S3 onto FE1.1s Hub Port 1,
     * let the analog mux settle in clean SE0, then assert D+ pull-up. */
    bringup_usb_disconnect();
    vTaskDelay(pdMS_TO_TICKS(5));
    board_set_usb_mux(false, enable_sd);
    vTaskDelay(pdMS_TO_TICKS(25));
    bringup_usb_connect();
    return ESP_OK;
}
static void usb_device_detach_and_stop(void)
{
    if (!bringup_usb_cdc_active()) {
        board_set_usb_mux(true, false);
        return;
    }
    /* Hold clean SE0 on FE1.1s Hub Port 1 for 25 ms before flipping GPIO4 away
     * so the Hub and Windows register a clean port disconnect (preventing Code 43). */
    bringup_usb_disconnect();
    vTaskDelay(pdMS_TO_TICKS(25));
    board_set_usb_mux(true, false);
    vTaskDelay(pdMS_TO_TICKS(5));
    (void)bringup_usb_stop();
}
static void usb_auto_task(void *arg)
{
    (void)arg;
    /* Priority 1: probe whether a PC USB data host is present on FE1.1s Hub.
     * If PC enumerates: keep USB CDC active and let H1 mouse pass through FE1.1s Hub directly to PC.
     * Priority 2: if unplugged (or 5V wall charger without USB enumeration), close CDC and switch
     * GPIO4=1 to USB Host so H1 mouse forwards wirelessly over BLE / Wi-Fi / ESP-NOW. */
    if (s_usb_role_lock) xSemaphoreTake(s_usb_role_lock, portMAX_DELAY);
    if (!s_switching) {
        bringup_usb_disconnect();
        vTaskDelay(pdMS_TO_TICKS(5));
        board_set_usb_mux(false, false);
        vTaskDelay(pdMS_TO_TICKS(25));
        bringup_usb_connect();
    }
    if (s_usb_role_lock) xSemaphoreGive(s_usb_role_lock);

    bool pc_online = false;
    for (unsigned elapsed_ms = 0; elapsed_ms < 1800 && !s_switching; elapsed_ms += 25) {
        vTaskDelay(pdMS_TO_TICKS(25));
        if (bringup_usb_mounted() && !bringup_usb_suspended()) {
            pc_online = true;
            break;
        }
        if (elapsed_ms >= 850 && !bringup_usb_mounted() && !board_vbus_present()) {
            break;
        }
    }

    if (pc_online && !s_switching) {
        s_rtc_vbus_probe_magic = 0;
        printf("LX_USB_AUTO state=pc_cdc_hub mode=%u\n", s_mode);
        unsigned lost_ticks = 0;
        while (!s_switching) {
            vTaskDelay(pdMS_TO_TICKS(250));
            bool lost = !bringup_usb_mounted() || (bringup_usb_suspended() && !board_vbus_present());
            if (!lost) {
                lost_ticks = 0;
                continue;
            }
            if (++lost_ticks >= 5) {
                if (s_usb_role_lock) xSemaphoreTake(s_usb_role_lock, portMAX_DELAY);
                if (!s_switching) {
                    printf("LX_USB_AUTO pc_unplugged->h1_wireless_host mode=%u\n", s_mode);
                    usb_device_detach_and_stop();
                    s_host = true;
                    esp_err_t hrc = usb_host_base_start(s_mode == 4 ? NULL : mouse_input);
                    printf("LX_USB_AUTO host_start=%s\n", esp_err_to_name(hrc));
                }
                if (s_usb_role_lock) xSemaphoreGive(s_usb_role_lock);
                break;
            }
        }
    } else if (!s_switching) {
        if (s_usb_role_lock) xSemaphoreTake(s_usb_role_lock, portMAX_DELAY);
        if (!s_switching && !s_host) {
            usb_device_detach_and_stop();
            s_host = true;
            esp_err_t hrc = usb_host_base_start(s_mode == 4 ? NULL : mouse_input);
            printf("LX_USB_AUTO state=h1_wireless_host mode=%u host_start=%s\n",
                   s_mode, esp_err_to_name(hrc));
        }
        if (s_usb_role_lock) xSemaphoreGive(s_usb_role_lock);
    }

    /* In H1 wireless host mode, watch for a new Type-C VBUS cable plug-in (0 -> 1)
     * so plugging into a PC automatically hands back USB CDC + FE1.1s Hub mouse. */
    bool vbus_armed = !board_vbus_present() && (s_rtc_vbus_probe_magic != LX_RTC_VBUS_PROBE_MAGIC);
    unsigned low_cnt = 0, high_cnt = 0;
    while (!s_switching) {
        bool was_standby = power_policy_standby();
        vTaskDelay(pdMS_TO_TICKS(was_standby ? 1500 : 500));
        bool vbus = board_vbus_present();
        if (vbus && was_standby) {
            /* Guard against full-charge (SOC>=98%) light-load current drop masquerading as VBUS:
             * wake CPU to 240 MHz active load and re-confirm VBUS after 60 ms before probing USB. */
            power_policy_activity();
            vTaskDelay(pdMS_TO_TICKS(60));
            vbus = board_vbus_present();
        }
        if (!vbus) {
            high_cnt = 0;
            if (++low_cnt >= 2) {
                vbus_armed = true;
                s_rtc_vbus_probe_magic = 0;
            }
        } else {
            low_cnt = 0;
            if (vbus_armed && ++high_cnt >= 2) {
                bool safe = !s_switching && !s_physical && !text_busy() &&
                            !voice_busy() && !device_setup_busy() && !power_policy_shutting_down();
                if (safe) {
                    s_rtc_vbus_probe_magic = LX_RTC_VBUS_PROBE_MAGIC;
                    printf("LX_USB_AUTO vbus_plug_detected->probe_pc mode=%u\n", s_mode);
                    fflush(stdout);
                    request_mode(253);
                    vTaskSuspend(NULL);
                }
            }
        }
    }
    vTaskSuspend(NULL);
}
#if LX_PURE_HOT_SWITCH
static esp_err_t hot_switch_mode(uint8_t mode, uint8_t usb_policy, bool already_saved, bool show_effect)
{
    if (mode > 4) return ESP_ERR_INVALID_ARG;
    if (s_mode_switch_lock && xSemaphoreTake(s_mode_switch_lock, pdMS_TO_TICKS(1000)) != pdTRUE)
        return ESP_ERR_TIMEOUT;

    uint8_t resolved_policy = (mode == LX_INPUT_USB) ? LX_USB_POLICY_HID_CDC : LX_USB_POLICY_CDC_ONLY;
    (void)usb_policy;
    if (mode == s_mode && resolved_policy == s_usb_policy &&
        (already_saved || (mode == s_saved_mode && resolved_policy == s_saved_usb_policy))) {
        if (s_mode_switch_lock) xSemaphoreGive(s_mode_switch_lock);
        return ESP_OK;
    }

    esp_err_t rc = already_saved ? ESP_OK : save_mode_policy_nvs(mode, resolved_policy);
    if (rc != ESP_OK) {
        if (s_mode_switch_lock) xSemaphoreGive(s_mode_switch_lock);
        return rc;
    }
    s_saved_mode = mode;
    s_saved_usb_policy = resolved_policy;

    uint8_t prev_mode = s_mode;
    s_switching = true;

    bool output_pending = false;
    text_output_room(&output_pending);
    portENTER_CRITICAL(&s_lock);
    bool composing = s_pinyin_pending && (lx_text_busy(&s_text) || output_pending);
    s_pinyin_pending = false;
    lx_text_cancel(&s_text);
    s_unicode_request = 0;
    s_test_until = 0;
    portEXIT_CRITICAL(&s_lock);
    if (composing && prev_mode <= 4) ime_cancel(esp_timer_get_time());

    /* 1. 干净停用旧传输通道（先发全键/鼠标/消费类释放防卡键，不卸载常驻 TinyUSB Device）。 */
    if (prev_mode == LX_INPUT_USB) {
        usb_keys_set_active(false);
        bringup_usb_set_hid_enabled(false);
    } else if (prev_mode == LX_INPUT_BLE) {
        (void)ble_keys_set_active(false);
    } else if (prev_mode == LX_INPUT_WIFI) {
        wifi_keys_set_active(false);
        if (mode == LX_INPUT_ESPNOW) network_set_join_enabled(false);
    } else if (prev_mode == LX_INPUT_ESPNOW) {
        radio_keys_set_active(false);
    } else if (prev_mode == LX_INPUT_SLE) {
        sle_keys_shutdown();
    }

    /* 2. 原子更新全局运行态与各子系统模式标识。 */
    s_mode = mode;
    s_usb_policy = resolved_policy;
    s_host = false;
    s_text_interval_us = (mode == LX_INPUT_WIFI) ? 12000 : 2000;
    s_text_gap_us = (mode == LX_INPUT_WIFI) ? 0 : 60000;
    board_set_usb_mux(false, mode == LX_INPUT_USB);
    status_led_set_mode(mode);
    link_control_set_mode(mode);
    power_policy_set_mode(mode);

    /* 3. 秒级激活目标传输通道。 */
    esp_err_t act_rc = ESP_OK;
    if (mode == LX_INPUT_USB) {
        bringup_usb_set_hid_enabled(true);
        usb_keys_set_active(true);
    } else if (mode == LX_INPUT_BLE) {
        act_rc = ble_keys_set_active(true);
    } else if (mode == LX_INPUT_WIFI) {
        wifi_keys_set_active(true);
    } else if (mode == LX_INPUT_ESPNOW) {
        radio_keys_set_active(true);
    } else if (mode == LX_INPUT_SLE) {
        act_rc = sle_keys_start();
    }

    s_mode_epoch++;
    s_switching = false;
    keyboard_timer_wake_scan();
    if (show_effect) user_controls_flash_mode(mode);
    push_knob_hud(true);
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_MODE, "hot_switch %u->%u rc=%s", prev_mode, s_mode, esp_err_to_name(act_rc));
    printf("LX_M0 hot_switch=%s prev=%u mode=%u usb_policy=%u\n",
           esp_err_to_name(act_rc), prev_mode, s_mode, s_usb_policy);
    fflush(stdout);
    if (s_mode_switch_lock) xSemaphoreGive(s_mode_switch_lock);
    return act_rc;
}
#endif
static void change_mode_policy_ex(uint8_t mode,uint8_t usb_policy,bool already_saved,bool show_effect)
{
    if(mode>4) return;
    esp_err_t result = already_saved ? ESP_OK : save_mode_policy_nvs(mode, usb_policy);
    if (result == ESP_OK) { s_saved_mode = mode; s_saved_usb_policy = usb_policy; }
    printf("LX_M0 role_change=%s mode=%u usb_policy=%u\n",esp_err_to_name(result),mode,usb_policy); fflush(stdout);
    if(result==ESP_OK) {
        s_switching=true;
        if (!already_saved) s_rtc_vbus_probe_magic = 0;
        bool output_pending=false;text_output_room(&output_pending);
        portENTER_CRITICAL(&s_lock);
        bool composing=s_pinyin_pending && (lx_text_busy(&s_text) || output_pending);
        s_pinyin_pending=false;lx_text_cancel(&s_text);
        portEXIT_CRITICAL(&s_lock);
        voice_suspend();vTaskDelay(pdMS_TO_TICKS(40));
        lx_mouse_sample_t release={0};
        if(s_mode==1) { ble_keys_cancel_pending();ble_mouse_submit(&release);ble_consumer_submit(0); }
        else if(s_mode==2) { wifi_keys_cancel_pending();wifi_mouse_submit(&release);wifi_consumer_submit(0); }
        else if(s_mode==3) { radio_keys_cancel_pending();radio_mouse_submit(&release);radio_consumer_submit(0); }
        else if(s_mode==4) { sle_keys_cancel_pending(); }
        else if(s_usb_policy==LX_USB_POLICY_HID_CDC) { usb_keys_cancel_pending();usb_mouse_submit(&release);usb_consumer_submit(0); }
        if(composing && s_mode<=4) ime_cancel(esp_timer_get_time());
        board_audio_stop();
        if(show_effect) {
            mode_switch_effect(mode);
            vTaskDelay(pdMS_TO_TICKS(60));
        } else {
            vTaskDelay(pdMS_TO_TICKS(40));
        }
        if(s_usb_role_lock) xSemaphoreTake(s_usb_role_lock, portMAX_DELAY);
        if(!s_host) usb_device_detach_and_stop();
        if(s_usb_role_lock) xSemaphoreGive(s_usb_role_lock);
        esp_restart();
    }
}
static void change_mode_policy(uint8_t mode,uint8_t usb_policy,bool already_saved)
{
    change_mode_policy_ex(mode, usb_policy, already_saved, true);
}
static void change_mode(uint8_t mode)
{
    uint8_t next_in = mode, next_pol = s_usb_policy;
    if (lx_v3_resolve_mode_policy_ex(s_mode, s_usb_policy, mode, LX_USB_POLICY_KEEP,
            board_hw_version() == BOARD_HW_V1_SW6224, LX_PURE_HOT_SWITCH != 0,
            &next_in, &next_pol) != LX_V3_OK)
        return;
#if LX_PURE_HOT_SWITCH
    (void)hot_switch_mode(next_in, next_pol, false, true);
#else
    change_mode_policy(next_in, next_pol, false);
#endif
}
static void mode_task(void *arg)
{
    (void)arg;mode_req_t req;
    while(xQueueReceive(s_modes,&req,portMAX_DELAY)==pdTRUE) {
        uint16_t wait_ms = req.defer_ms ? req.defer_ms : (LX_PURE_HOT_SWITCH ? 0 : 200);
        if (wait_ms) vTaskDelay(pdMS_TO_TICKS(wait_ms)); /* Let configuration ACK leave USB/TCP/BLE when needed. */
        if(req.mode==254) {
            if(!power_policy_commit_shutdown()) continue;
            s_switching=true;s_load_stop=true;
            printf("LX_POWER shutdown_begin\n");
            voice_audio_enable(false);
            portENTER_CRITICAL(&s_lock);lx_text_cancel(&s_text);s_unicode_request=0;s_test_until=0;portEXIT_CRITICAL(&s_lock);
            lx_key_report_t release={0};lx_mouse_sample_t mouse_release={0};
            if(s_mode==1) { ble_keys_cancel_pending();ble_mouse_submit(&mouse_release);ble_consumer_submit(0); }
            else if(s_mode==2) { wifi_keys_cancel_pending();wifi_mouse_submit(&mouse_release);wifi_consumer_submit(0); }
            else if(s_mode==3) { radio_keys_cancel_pending();radio_mouse_submit(&mouse_release);radio_consumer_submit(0); }
            else if(s_mode==4) { sle_keys_cancel_pending(); }
            else if(s_usb_policy==LX_USB_POLICY_HID_CDC) { usb_keys_cancel_pending();usb_mouse_submit(&mouse_release);usb_consumer_submit(0); }
            if(s_mode<=4) keyboard_submit(&release,0,esp_timer_get_time());
            for(unsigned i=0;i<500 && !voice_audio_stopped();i++) vTaskDelay(pdMS_TO_TICKS(10));
            board_lights_off();vTaskDelay(pdMS_TO_TICKS(100));
            if(s_mode==1) ble_keys_shutdown();
            if(s_mode==2) wifi_keys_set_active(false);
            if(s_mode==3) radio_keys_set_active(false);
            if(s_mode==4) sle_keys_shutdown();
            net_services_stop();
            esp_wifi_stop();
            if(s_usb_role_lock) xSemaphoreTake(s_usb_role_lock, portMAX_DELAY);
            if(!s_host) usb_device_detach_and_stop();
            if(s_usb_role_lock) xSemaphoreGive(s_usb_role_lock);
            printf("LX_POWER latch_release audio_stopped=%u gpio39=1 gpio45=0\n",voice_audio_stopped());
            fflush(stdout);uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(200));
            board_power_off();
            vTaskDelay(pdMS_TO_TICKS(1000));
            puts("LX_POWER external_supply_or_held_button_keeps_mcu_alive entering_deep_sleep=1");
            fflush(stdout);uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(200));
            gpio_hold_en(PIN_RGB_POWER);
            gpio_hold_en(PIN_KNOB_POWER);
            gpio_hold_en(PIN_POWER);
            gpio_deep_sleep_hold_en();
            esp_deep_sleep_start();
        }
        s_load_stop=true;while(s_load_task) vTaskDelay(pdMS_TO_TICKS(10));
        if(req.mode==253) change_mode_policy_ex(s_mode, s_usb_policy, true, false);
        else if(req.mode==255) change_mode_policy(s_mode, s_usb_policy, true);
        else if(req.ble_slot < LX_V3_BLE_SLOT_COUNT) {
            uint8_t act_slot = 0, bond_cnt = 0;
            (void)ble_keys_v3_action(LX_V3_BLE_OP_SELECT_SLOT, &req.ble_slot, 1, &act_slot, &bond_cnt);
            if (s_mode == LX_INPUT_BLE) {
                /* Already on BLE: instant zero-reboot KVM slot switch on BOTH Pure & Nova! */
                ble_keys_v3_apply_pending();
                user_controls_flash_mode(LX_INPUT_BLE);
                push_knob_hud(true);
                diag_log_add(DIAG_LVL_INFO, DIAG_CAT_MODE, "kvm ble slot->#%u", (unsigned)(req.ble_slot + 1u));
            } else {
                diag_log_add(DIAG_LVL_INFO, DIAG_CAT_MODE, "kvm mode->BLE#%u", (unsigned)(req.ble_slot + 1u));
#if LX_PURE_HOT_SWITCH
                (void)hot_switch_mode(req.mode, req.usb_policy, req.already_saved, true);
#else
                change_mode_policy(req.mode, req.usb_policy, req.already_saved);
#endif
            }
        }
#if LX_PURE_HOT_SWITCH
        else (void)hot_switch_mode(req.mode, req.usb_policy, req.already_saved, true);
#else
        else change_mode_policy(req.mode, req.usb_policy, req.already_saved);
#endif
    }
}
static void load_task(void *arg)
{
    (void)arg;
    for(unsigned i=0;i<30 && !s_load_stop;i++) { board_audio_test(); board_led_test(); vTaskDelay(pdMS_TO_TICKS(10)); }
    s_load_task=NULL;
    puts("LX_LOAD done");
    vTaskDelete(NULL);
}
void app_main(void)
{
    /* Release any GPIO holds preserved across a USB-powered deep-sleep shutdown. */
    gpio_deep_sleep_hold_dis();
    gpio_hold_dis(PIN_RGB_POWER);
    gpio_hold_dis(PIN_KNOB_POWER);
    gpio_hold_dis(PIN_POWER);
    /* Hold board power before optional peripherals or USB initialization. */
    gpio_set_level(PIN_POWER,1); gpio_set_direction(PIN_POWER,GPIO_MODE_OUTPUT);
    /* Keep SD disabled and ESP32-S3 USB isolated from FE1.1s Hub until TinyUSB is ready. */
    ESP_ERROR_CHECK(gpio_set_level(PIN_USB_SD_EN,1));
    ESP_ERROR_CHECK(gpio_set_direction(PIN_USB_SD_EN,GPIO_MODE_OUTPUT));
    ESP_ERROR_CHECK(gpio_set_level(PIN_USB_MODE,1));
    ESP_ERROR_CHECK(gpio_set_direction(PIN_USB_MODE,GPIO_MODE_OUTPUT));
    /* Only our new partition after the app can be initialized/erased here. */
    esp_err_t nvs=nvs_flash_init();
    if(nvs==ESP_ERR_NVS_NO_FREE_PAGES || nvs==ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase()); nvs=nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs);
    nvs_handle_t handle;
    bool have_usb_policy = false;
    if(nvs_open("lx_dev",NVS_READONLY,&handle)==ESP_OK) {
        uint8_t encoding=LX_TEXT_GBK;
        uint8_t stored_policy=LX_USB_POLICY_HID_CDC;
        nvs_get_u8(handle,"mode",&s_mode);
        if(nvs_get_u8(handle,"usb_pol",&stored_policy)==ESP_OK && stored_policy<=LX_USB_POLICY_AUTO) {
            s_usb_policy=stored_policy;
            have_usb_policy=true;
        }
        nvs_get_u8(handle,"text_encoding",&encoding);
        if(encoding<=LX_TEXT_PINYIN) s_text_encoding=encoding;
        uint8_t eager_v = 1, nkro_v = 1;
        if(nvs_get_u8(handle,"eager_db",&eager_v)==ESP_OK && eager_v<=1) s_eager_press=(eager_v==1);
        if(nvs_get_u8(handle,"usb_nkro",&nkro_v)==ESP_OK && nkro_v<=1) s_nkro_enabled=(nkro_v==1);
        nvs_close(handle);
    }
    diag_log_init();
    typing_stats_init();
    device_setup_init(false);
    custom_keys_init();
    touch_bar_init();
    lighting_settings_init();
    battery_led_display_init();
    battery_led_palette_init();
    ble_keys_config_init();
    if(s_mode>4) s_mode=0;
#if LX_PURE_HOT_SWITCH
    s_usb_policy = (s_mode == 0) ? LX_USB_POLICY_HID_CDC : LX_USB_POLICY_CDC_ONLY;
    (void)have_usb_policy;
#else
    if(s_mode==0) {
        s_usb_policy=LX_USB_POLICY_HID_CDC;
    } else if(!have_usb_policy || s_usb_policy==LX_USB_POLICY_HID_CDC) {
        s_usb_policy=LX_USB_POLICY_AUTO;
    }
#endif
    s_saved_mode=s_mode;
    s_saved_usb_policy=s_usb_policy;
    link_control_set_palette_handlers(battery_led_palette_set,battery_led_palette_get);
    ESP_ERROR_CHECK(link_control_start(false,s_mode));
    /* Wi-Fi -> PC bypasses this generator. Keep the receiver HID route at
     * its original rate: sustained fast TCP VUC tests were not reliable. */
    if(s_mode==2) { s_text_interval_us=12000;s_text_gap_us=0; }
    s_host=(s_usb_policy==LX_USB_POLICY_HOST);
    ESP_ERROR_CHECK(board_init(s_host));
#if ROCKER_ENABLED
    if (board_hw_version() == BOARD_HW_V1_SW6224) {
        bsp_rocker_init();
    }
#endif
    status_led_set_mode(s_mode);
    ESP_ERROR_CHECK(board_audio_setup());
    s_modes=xQueueCreate(1,sizeof(mode_req_t));
    power_policy_init(s_mode,request_shutdown);
    /* This worker commits NVS before rebooting. Flash writes can disable cache
     * even with code/rodata in PSRAM (e.g. while the voice model is mapped).
     * Its stack must therefore remain in internal RAM. */
    if(!s_modes || xTaskCreatePinnedToCoreWithCaps(mode_task,"mode_change",4096,NULL,3,NULL,0,
        MALLOC_CAP_INTERNAL|MALLOC_CAP_8BIT)!=pdPASS) abort();
    network_set_mode_handler(request_mode);
    network_set_extra_config_handler(voice_setting);
    ESP_ERROR_CHECK(user_controls_start());
    knob_set_handler(knob_command);
    ESP_ERROR_CHECK(knob_link_start());
    const lx_knob_callbacks_t knob_cbs = {
        .submit_key_report = knob_key_submit,
        .submit_consumer = consumer_input,
        .submit_mouse = mouse_input,
        .play_macro = knob_play_macro,
    };
    ESP_ERROR_CHECK(knob_custom_init(&knob_cbs));
    link_control_set_stats_handler(knob_host_stats);
    radio_set_stats_handler(knob_host_stats);
    wifi_set_stats_handler(knob_host_stats);
    s_usb_role_lock = xSemaphoreCreateMutex();
    s_mode_switch_lock = xSemaphoreCreateMutex();
    if (!s_usb_role_lock || !s_mode_switch_lock) abort();
    lx_v3_set_handlers(v3_get_status,v3_set_mode);
    lx_v3_set_input_cfg_handlers(v3_get_input_cfg,v3_set_input_cfg);
    lx_v3_set_reset_handler(v3_reset_module);
    ESP_ERROR_CHECK(lx_v3_start());
    via_keymap_init(board_hw_version() == BOARD_HW_V1_SW6224);
    bringup_usb_set_handler(host_packet,NULL);
    bringup_usb_set_raw_hid_handler(via_keymap_on_raw_hid);
    usb_keys_set_nkro(s_nkro_enabled);
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_SYS, "boot %s mode=%u eager=%u nkro=%u",
                 esp_app_get_description()->version, s_mode, s_eager_press ? 1 : 0, s_nkro_enabled ? 1 : 0);
#if LX_PURE_HOT_SWITCH
    /* Pure 方案 A：常驻 TinyUSB Device（统一 HID+CDC 描述符），全程不卸载 USB；
     * 非 USB 模式通过 usb_keys_set_active(false) 静默 USB HID 输出，同时保留 CDC 管理口。 */
    ESP_ERROR_CHECK(usb_device_attach(s_mode != 0, s_mode == 0));
    ESP_ERROR_CHECK(usb_keys_start());
    usb_keys_set_active(s_mode == 0);
    if(s_mode==3) ESP_ERROR_CHECK(radio_keys_start(false));
    if(s_mode==1) ESP_ERROR_CHECK(ble_keys_start());
    if(s_mode==2) ESP_ERROR_CHECK(wifi_keys_start(false));
    if(s_mode==4) ESP_ERROR_CHECK(sle_keys_start());
    if((s_mode==0 || s_mode==1) && network_profile_present()) {
        network_auto_retry(true);
        ESP_ERROR_CHECK(network_start(true));
    }
#else
    if (s_usb_policy == LX_USB_POLICY_HOST) {
        board_set_usb_mux(true, false);
        ESP_ERROR_CHECK(usb_host_base_start(s_mode == 4 ? NULL : mouse_input));
    } else if (s_usb_policy == LX_USB_POLICY_AUTO) {
        ESP_ERROR_CHECK(bringup_usb_start_ex(false, true));
        if (xTaskCreatePinnedToCoreWithCaps(usb_auto_task, "usb_auto", 4096, NULL, 3, NULL, 0,
                MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) abort();
    } else {
        ESP_ERROR_CHECK(usb_device_attach(s_usb_policy == LX_USB_POLICY_CDC_ONLY,
                                          s_usb_policy == LX_USB_POLICY_HID_CDC));
    }
    if(s_usb_policy==LX_USB_POLICY_HID_CDC) ESP_ERROR_CHECK(usb_keys_start());
    if(s_mode==3) ESP_ERROR_CHECK(radio_keys_start(false));
    if(s_mode==1) ESP_ERROR_CHECK(ble_keys_start());
    if(s_mode==2) ESP_ERROR_CHECK(wifi_keys_start(false));
    if(s_mode==4) ESP_ERROR_CHECK(sle_keys_start());
    if(s_mode==0 || (s_mode==1 && network_profile_present())) {
        /* Voice still needs the router when input uses USB or BLE. */
        network_auto_retry(true);
        ESP_ERROR_CHECK(network_start(network_profile_present()));
    }
#endif
    const net_services_hooks_t net_hooks = {
        .get_status = v3_get_status,
        .request_mode = request_mode,
        .request_ble_slot = request_kvm_ble_slot,
    };
    ESP_ERROR_CHECK(net_services_init(&net_hooks));
    voice_set_text_handler(voice_text_request,text_busy,voice_text_cancel);
    ESP_ERROR_CHECK(voice_capture_start());
    ESP_ERROR_CHECK(keypad_link_start(keypad_submit));
    ESP_ERROR_CHECK(app_timer_init_us(SCAN_PERIOD_ACTIVE_US));
    if(xTaskCreatePinnedToCore(scan_task,"key_scan",4096,NULL,12,NULL,1)!=pdPASS) abort();
    ESP_ERROR_CHECK(uart_driver_install(UART_NUM_0,512,0,0,NULL,0));
    uart_vfs_dev_use_driver(UART_NUM_0);
    info(); board_print_i2c();
    (void)esp_ota_mark_app_valid_cancel_rollback();
    char line[512];
    while(1) {
        if(fgets(line,sizeof(line),stdin)==NULL) {
            clearerr(stdin);vTaskDelay(pdMS_TO_TICKS(20));continue;
        }
        line[strcspn(line,"\r\n")]=0;
        if(!strcmp(line,"scan")) print_scan();
        else if(!strcmp(line,"touch")) touch_bar_print();
        else if(!strcmp(line,"log")) diag_log_print_cli();
        else if(!strcmp(line,"log clear")) { diag_log_clear(); puts("LX_LOG_CLEARED"); }
        else if(!strcmp(line,"wpm")) {
            uint16_t wpm=0, peak=0; uint32_t strokes=0; bool act=false;
            typing_stats_get_live(&wpm,&peak,&strokes,&act);
            printf("LX_WPM live=%u peak=%u strokes=%lu active=%u\n", wpm, peak, (unsigned long)strokes, act?1:0);
        }
        else if(!strcmp(line,"nkro on")) { (void)v3_set_input_cfg(0xFF, 1, NULL); puts("LX_NKRO enabled=1"); }
        else if(!strcmp(line,"nkro off")) { (void)v3_set_input_cfg(0xFF, 0, NULL); puts("LX_NKRO enabled=0"); }
        else if(!strcmp(line,"eager on")) { (void)v3_set_input_cfg(1, 0xFF, NULL); puts("LX_EAGER enabled=1"); }
        else if(!strcmp(line,"eager off")) { (void)v3_set_input_cfg(0, 0xFF, NULL); puts("LX_EAGER enabled=0"); }
        else if(!strcmp(line,"power")) power_policy_stats();
        else if(!strcmp(line,"customkeys")) { custom_keys_print();printf("LX_BATTERY_DISPLAY enabled=%u\n",battery_led_display_enabled()); }
        else if(!strcmp(line,"power test")) printf("LX_POWER_TEST failures=%u hardware_cut=0\n",power_policy_selftest());
        else if(!strcmp(line,"power lights test")) { power_policy_lights_test();puts("LX_POWER_TEST lights_off_lease_ms=10000 hardware_cut=0"); }
        else if(!strcmp(line,"power standby test")) { power_policy_standby_test();puts("LX_POWER_TEST standby_lease_ms=15000 hardware_cut=0"); }
        else if(!strcmp(line,"power wake")) { power_policy_activity();puts("LX_POWER_TEST activity=1"); }
        else if(!strcmp(line,"power off") || !strcmp(line,"shutdown")) { puts("LX_POWER remote_shutdown=1"); power_policy_request_shutdown(); }
        else if(!strcmp(line,"serial test")) {
            for(unsigned i=0;i<1024;i++) printf("LX_SERIAL %04u 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\n",i);
            puts("LX_SERIAL_END 1024");
        }
        else if(!strcmp(line,"serial direct") || !strcmp(line,"serial loop")) {
            bool loop=!strcmp(line,"serial loop");unsigned matched=0;int received=0;
            char tx[96],rx[96];
            fflush(stdout);uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(1000));
            if(loop) { uart_flush_input(UART_NUM_0);uart_set_loop_back(UART_NUM_0,true); }
            for(unsigned i=0;i<1024;i++) {
                int n=snprintf(tx,sizeof(tx),"LX_SERIAL %04u 0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ\r\n",i);
                uart_write_bytes(UART_NUM_0,tx,n);
                if(loop) {
                    received=uart_read_bytes(UART_NUM_0,rx,n,pdMS_TO_TICKS(200));
                    if(received!=n || memcmp(tx,rx,n)) break;
                    matched++;
                }
            }
            uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(1000));
            if(loop) {
                uart_set_loop_back(UART_NUM_0,false);uart_flush_input(UART_NUM_0);
                printf("LX_SERIAL_LOOP matched=%u last_received=%d\n",matched,received);
            } else puts("LX_SERIAL_END 1024");
        }
        else if(!strncmp(line,"serial baud ",12)) {
            unsigned baud=0;
            if(sscanf(line+12,"%u",&baud)==1 && (baud==57600 || baud==115200 || baud==230400)) {
                printf("LX_SERIAL_BAUD %u\n",baud);fflush(stdout);
                uart_wait_tx_done(UART_NUM_0,pdMS_TO_TICKS(100));vTaskDelay(pdMS_TO_TICKS(100));
                uart_set_baudrate(UART_NUM_0,baud); /* RAM-only diagnostic; boot remains at configured rate. */
            } else puts("LX_SERIAL_BAUD invalid");
        }
        else if(!strcmp(line,"selftest")) printf("LX_SELFTEST failures=%u\n",ble_keys_policy_selftest()+network_discovery_selftest()+lx_consumer_selftest()+lx_input_selftest()+lx_unicode_selftest()+lx_gbk_selftest()+lx_text_selftest()+lx_voice_focus_selftest()+asr_baidu_selftest()+chat_protocol_selftest()+chat_official_selftest()+lx_protocol_selftest()+lx_v3_selftest()+lx_mouse_selftest()+lx_mouse_queue_selftest());
        else if(!strcmp(line,"opus test")) printf("LX_OPUS request=%s\n",esp_err_to_name(voice_test_opus()));
        else if(!strcmp(line,"asr test")) printf("LX_ASR_TEST request=%s\n",esp_err_to_name(voice_test_asr()));
        else if(!strncmp(line,"asr capture ",12)) {
            unsigned duration;
            printf("LX_ASR capture_request=%s\n",esp_err_to_name(sscanf(line+12,"%u",&duration)==1?voice_test_dictation(duration):ESP_ERR_INVALID_ARG));
        }
        else if(!strncmp(line,"voice codec ",12)) {
            unsigned duration=0;printf("LX_VOICE codec_request=%s\n",esp_err_to_name(sscanf(line+12,"%u",&duration)==1?voice_test_codec(duration):ESP_ERR_INVALID_ARG));
        }
        else if(!strcmp(line,"chat")) chat_stats();
        else if(!strcmp(line,"activation test")) printf("LX_ACTIVATION_TEST failures=%u hardware_output=0 cloud=0\n",activation_ui_selftest());
        else if(!strcmp(line,"chat start")) printf("LX_CHAT request=%s\n",esp_err_to_name(voice_chat_request()));
        else if(!strcmp(line,"chat capture")) printf("LX_CHAT_CAPTURE request=%s\n",esp_err_to_name(voice_chat_diagnostic(false)));
        else if(!strcmp(line,"chat capture test")) printf("LX_CHAT_CAPTURE request=%s\n",esp_err_to_name(voice_chat_diagnostic(true)));
        else if(!strcmp(line,"chat test")) printf("LX_CHAT_TEST request=%s\n",esp_err_to_name(voice_test_chat()));
        else if(!strcmp(line,"aec test")) printf("LX_AEC_TEST request=%s\n",esp_err_to_name(voice_test_aec()));
        else if(!strcmp(line,"chat setup")) printf("LX_CHAT_OFFICIAL request=%s\n",esp_err_to_name(voice_chat_setup(false)));
        else if(!strcmp(line,"chat code test")) printf("LX_ACTIVATION_AUDIO_TEST request=%s\n",esp_err_to_name(voice_test_activation()));
        else if(!strcmp(line,"chat probe")) printf("LX_CHAT_PROBE request=%s\n",esp_err_to_name(voice_chat_probe()));
        else if(!strcmp(line,"chat cloud on")) printf("LX_CHAT_CLOUD setting=%s\n",esp_err_to_name(chat_cloud_enable(true)));
        else if(!strcmp(line,"chat cloud off")) { voice_cancel();printf("LX_CHAT_CLOUD setting=%s\n",esp_err_to_name(chat_cloud_enable(false))); }
        else if(!strcmp(line,"chat activate")) printf("LX_CHAT_OFFICIAL request=%s\n",esp_err_to_name(voice_chat_setup(true)));
        else if(!strncmp(line,"chat url ",9)) printf("LX_CHAT setting=%s\n",esp_err_to_name(chat_setting(10,(const uint8_t*)line+9,strlen(line+9))));
        else if(!strncmp(line,"chat token ",11)) printf("LX_CHAT setting=%s\n",esp_err_to_name(chat_setting(11,(const uint8_t*)line+11,strlen(line+11))));
        else if(!strncmp(line,"asr key ",8)) printf("LX_ASR setting=%s\n",esp_err_to_name(asr_baidu_setting(8,(const uint8_t*)line+8,strlen(line+8))));
        else if(!strncmp(line,"asr secret ",11)) printf("LX_ASR setting=%s\n",esp_err_to_name(asr_baidu_setting(9,(const uint8_t*)line+11,strlen(line+11))));
        else if(!strcmp(line,"voice")) voice_capture_stats();
        else if(!strcmp(line,"playout test")) printf("LX_PLAYOUT_TEST failures=%u\n",voice_playout_selftest());
        else if(!strcmp(line,"voice cancel")) { voice_cancel();portENTER_CRITICAL(&s_lock);s_unicode_cancel=true;s_unicode_request=0;portEXIT_CRITICAL(&s_lock);puts("LX_VOICE cancelled"); }
        else if(!strcmp(line,"voice wake on")) { voice_wake_enable(true);puts("LX_WAKE enabled=1"); }
        else if(!strcmp(line,"voice wake off")) { voice_wake_enable(false);puts("LX_WAKE enabled=0"); }
        else if(!strcmp(line,"voice replay begin")) printf("LX_REPLAY %s\n",esp_err_to_name(voice_replay(0,NULL,0)));
        else if(!strcmp(line,"voice replay end")) printf("LX_REPLAY %s\n",esp_err_to_name(voice_replay(2,NULL,0)));
        else if(!strncmp(line,"voice pcm ",10)) {
            size_t n=strlen(line+10);int16_t pcm[80];bool valid=n && n<=320 && !(n%4);
            for(unsigned i=0;valid && i<n/4;i++) {
                char pair[3]={0};unsigned lo,hi;
                memcpy(pair,line+10+i*4,2);
                if(strspn(pair,"0123456789abcdefABCDEF")!=2 || sscanf(pair,"%x",&lo)!=1) { valid=false;break; }
                memcpy(pair,line+12+i*4,2);
                if(strspn(pair,"0123456789abcdefABCDEF")!=2 || sscanf(pair,"%x",&hi)!=1) { valid=false;break; }
                pcm[i]=(int16_t)(lo|(hi<<8));
            }
            printf("LX_REPLAY_PCM %s\n",esp_err_to_name(valid?voice_replay(1,pcm,n/4):ESP_ERR_INVALID_ARG));
        }
        else if(!strcmp(line,"voice dump")) voice_capture_dump();
        else if(!strncmp(line,"voice capture ",14)) {
            unsigned duration;
            printf("LX_VOICE capture_request=%s\n",esp_err_to_name(sscanf(line+14,"%u",&duration)==1?voice_test_capture(duration):ESP_ERR_INVALID_ARG));
        }
        else if(!strcmp(line,"textmode")) printf("LX_TEXT_MODE %s\n",s_text_encoding==LX_TEXT_GBK?"gbk":s_text_encoding==LX_TEXT_PINYIN?"pinyin":"unicode");
        else if(!strcmp(line,"textmode gbk")) printf("LX_TEXT_MODE setting=%s\n",esp_err_to_name(text_encoding_setting(LX_TEXT_GBK)));
        else if(!strcmp(line,"textmode unicode")) printf("LX_TEXT_MODE setting=%s\n",esp_err_to_name(text_encoding_setting(LX_TEXT_UNICODE)));
        else if(!strcmp(line,"textmode pinyin")) printf("LX_TEXT_MODE setting=%s\n",esp_err_to_name(text_encoding_setting(LX_TEXT_PINYIN)));
        else if(!strncmp(line,"textgap ",8)) {
            unsigned ms=0;
            if(sscanf(line+8,"%u",&ms)==1 && ms<=250) {
                portENTER_CRITICAL(&s_lock);s_text_gap_us=ms*1000;portEXIT_CRITICAL(&s_lock);
            }
            printf("LX_TEXT_GAP char_us=%u persistent=0\n",s_text_gap_us);
        }
        else if(!strncmp(line,"textpace ",9)) {
            unsigned ms=0;
            if(sscanf(line+9,"%u",&ms)==1 && ms>=1 && ms<=20) {
                portENTER_CRITICAL(&s_lock);s_text_interval_us=ms*1000;portEXIT_CRITICAL(&s_lock);
            }
            printf("LX_TEXT_PACE report_us=%u persistent=0\n",s_text_interval_us);
        }
        else if(!strncmp(line,"text ",5)) printf("LX_TEXT accepted=%u\n",text_request(line+5));
        else if(!strncmp(line,"unicode ",8)) {
            unsigned code; lx_unicode_t check;
            if(sscanf(line+8,"%x",&code)==1 && lx_unicode_begin(&check,code)) {
                portENTER_CRITICAL(&s_lock); s_unicode_request=code; portEXIT_CRITICAL(&s_lock);
                printf("LX_UNICODE %04x\n",code);
            } else puts("LX_UNICODE invalid");
        }
        else if(!strcmp(line,"cancel")) {
            portENTER_CRITICAL(&s_lock);
            s_unicode_cancel=true; s_unicode_request=0; s_test_until=0;s_mouse_test_until=1;s_consumer_test_until=0;
            portEXIT_CRITICAL(&s_lock);
            puts("LX_CANCELLED");
        }
        else if(!strcmp(line,"input")) { if(s_mode==1) ble_keys_stats(); else if(s_mode==2) wifi_keys_stats(); else if(s_mode==3) radio_keys_stats(); else usb_keys_print_stats(); }
        else if(!strcmp(line,"trace clear")) { if(s_mode==1) ble_keys_trace_clear(); else if(s_mode==2) wifi_keys_trace_clear(); else if(s_mode==3) radio_keys_trace_clear(); else usb_keys_trace_clear(); puts("LX_TRACE_CLEARED"); }
        else if(!strcmp(line,"trace")) { if(s_mode==1) ble_keys_trace_print(); else if(s_mode==2) wifi_keys_trace_print(); else if(s_mode==3) radio_keys_trace_print(); else usb_keys_trace_print(); }
        else if(!strcmp(line,"time")) printf("LX_TIME %lld\n",(long long)esp_timer_get_time());
        else if(!strcmp(line,"load")) {
            if(!s_load_task) { s_load_stop=false; xTaskCreatePinnedToCore(load_task,"peripheral_load",8192,NULL,2,&s_load_task,0); }
            puts("LX_LOAD started");
        }
        else if(!strcmp(line,"prepare")) {
            s_load_stop=true;
            while(s_load_task) vTaskDelay(pdMS_TO_TICKS(10));
            voice_suspend();vTaskDelay(pdMS_TO_TICKS(40));
            board_audio_stop(); puts("LX_PREPARED");
        }
        else if(!strncmp(line,"test ",5) || !strncmp(line,"ptest ",6)) {
            unsigned seq=0,key=0;
            /* Diagnostic injection is limited to F13/F14 or release; a lost host
             * automatically releases it within 300 ms. Physical keys win. */
            bool priority=line[0]=='p';
            if(sscanf(line+(priority?6:5),"%u %u",&seq,&key)==2 && (key==0 || key==0x68 || key==0x69)) {
                portENTER_CRITICAL(&s_lock);
                s_test_report=(lx_key_report_t){.keys={key}};
                s_test_physical=priority;
                s_test_sequence=seq;
                s_test_until=esp_timer_get_time()+300000;
                portEXIT_CRITICAL(&s_lock);
                printf("LX_TEST %u\n",seq);
            } else puts("LX_TEST invalid");
        }
        else if(!strncmp(line,"ctest ",6)) {
            unsigned usage;
            /* Reserved consumer usage: exercise Report 3 without changing volume or playback. */
            if(sscanf(line+6,"%u",&usage)==1 && (usage==0 || usage==0x3ff)) {
                portENTER_CRITICAL(&s_lock);
                s_consumer_test=usage;s_consumer_test_until=esp_timer_get_time()+300000;
                portEXIT_CRITICAL(&s_lock);printf("LX_CTEST %u\n",usage);
            } else puts("LX_CTEST invalid");
        }
        else if(!strncmp(line,"mtest ",6)) {
            unsigned seq,buttons;int x,y,wheel,pan;
            if(sscanf(line+6,"%u %u %d %d %d %d",&seq,&buttons,&x,&y,&wheel,&pan)==6 && buttons<=31 &&
                x>=-1024 && x<=1024 && y>=-1024 && y<=1024 && wheel>=-8 && wheel<=8 && pan>=-8 && pan<=8) {
                lx_mouse_sample_t sample={.buttons=buttons,.x=x,.y=y,.wheel=wheel,.pan=pan};
                portENTER_CRITICAL(&s_lock);s_mouse_test_until=esp_timer_get_time()+300000;portEXIT_CRITICAL(&s_lock);
                mouse_input(&sample);printf("LX_MTEST %u\n",seq);
            } else puts("LX_MTEST invalid");
        }
        else if(!strcmp(line,"i2c")) board_print_i2c();
        else if(!strcmp(line,"uart")) knob_link_stats();
        else if(!strcmp(line,"controls")) user_controls_stats();
        else if(!strncmp(line,"knob ",5)) {
            size_t n=strlen(line+5);uint8_t bytes[38];bool valid=n && n<=76 && !(n&1);
            for(size_t i=0;valid && i<n/2;i++) {
                unsigned value;char pair[]={line[5+i*2],line[6+i*2],0};
                if(strspn(pair,"0123456789abcdefABCDEF")!=2 || sscanf(pair,"%x",&value)!=1) valid=false;
                else bytes[i]=value;
            }
            printf("LX_KNOB_INJECT %s\n",esp_err_to_name(valid?knob_inject(bytes,n/2):ESP_ERR_INVALID_ARG));
        }
        else if(!strcmp(line,"mouse")) board_print_mouse();
        else if(!strcmp(line,"mouse recover")) printf("LX_MOUSE_ROOT request=%s\n",esp_err_to_name(board_mouse_recover(false)));
        else if(!strcmp(line,"mouse fault")) printf("LX_MOUSE_FAULT request=%s\n",esp_err_to_name(board_mouse_recover(true)));
        else if(!strcmp(line,"ble power 9") && s_mode==1) ble_keys_power(false);
        else if(!strcmp(line,"ble power 20") && s_mode==1) ble_keys_power(true);
        else if(!strcmp(line,"radio pause 1200") && s_mode==3) { radio_keys_pause(1200);puts("LX_RADIO_PAUSED 1200"); }
        else if(!strncmp(line,"radio rate ",11) && s_mode==3) {
            unsigned rate=0;printf("LX_RADIO_RATE %s\n",esp_err_to_name(sscanf(line+11,"%u",&rate)==1?radio_keys_rate(rate):ESP_ERR_INVALID_ARG));
        }
        else if(!strcmp(line,"network")) network_print();
        else if(!strcmp(line,"net")) net_services_print();
        else if(!strcmp(line,"wifi disconnect")) printf("LX_NETWORK disconnect_test=%s\n",esp_err_to_name(network_disconnect_test()));
        else if(!strcmp(line,"wifi retry")) printf("LX_NETWORK retry=%s\n",esp_err_to_name(network_retry()));
        else if(!strncmp(line,"wifi ",5)) {
            char *value=strchr(line+5,' ');
            if(value) { *value++=0;printf("LX_NETWORK setting=%s result=%s apply=restart\n",line+5,esp_err_to_name(network_setting(line+5,value))); }
        }
        else if(!strcmp(line,"battery")) battery_led_stats();
        else if(!strcmp(line,"battery test")) printf("LX_BATTERY_TEST failures=%u\n",battery_led_selftest());
        else if(!strcmp(line,"led")) board_led_test();
        else if(!strcmp(line,"sideled")) board_side_led_stats();
        else if(!strcmp(line,"audio") && !s_load_task) board_audio_test();
        else if(!strcmp(line,"audio channels") && !s_load_task) board_audio_channel_test();
        else if(!strcmp(line,"tone") && !s_load_task) printf("LX_TONE result=%s sound=%u\n",esp_err_to_name(board_audio_tone()),user_controls_sound_on());
        else if(!strncmp(line,"tone ",5) && !s_load_task) {
            unsigned volume=0;
            printf("LX_TONE result=%s sound=%u\n",esp_err_to_name(sscanf(line+5,"%u",&volume)==1?board_audio_tone_volume(volume):ESP_ERR_INVALID_ARG),user_controls_sound_on());
        }
        else if((!strcmp(line,"role device") || !strcmp(line,"mode usb")) && !s_load_task) change_mode(0);
        else if(!strcmp(line,"mode now") && !s_load_task) change_mode(3);
        else if(!strcmp(line,"mode ble") && !s_load_task) change_mode(1);
        else if(!strcmp(line,"mode wifi") && !s_load_task) change_mode(2);
        else if(!strcmp(line,"mode sle") && !s_load_task) change_mode(4);
        else info();
        fflush(stdout);
    }
}
