/**
 * @file app.c
 * @brief 应用编排：子系统 init/start 与全局事件分发
 *
 * app_dispatch_task（core 1）从 event_bus 取事件，按类型驱动 UI、haptics、
 * BLE Surface Dial、host_link、板级 RF 等。模式切换的副作用集中在此处理。
 */

#include <math.h>
#include "app.h"

#include "battery_monitor.h"
#include "ble_dial.h"
#include "board.h"
#include "display.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "event_bus.h"
#include "haptics.h"
#include "host_link.h"
#include "input_strain.h"
#include "knob_events.h"
#include "led_ring.h"
#include "ui.h"
#include "ui_nav.h"
#include "ui_phase_b.h"
#include "ui_screens.h"
#include "ui_screens_internal.h"

static const char *TAG = "app";

/** 当前 UI/触觉模式，与 KNOB_EVT_MODE_ENTER 同步 */
static app_mode_t s_current_mode = APP_MODE_MENU;

/** 自定义快捷键模式运行时缓存（与键盘 UART 0x85 同步；默认 0 = 纯无极 3.6° 100步/圈） */
static uint8_t s_custom_haptic_profile = 0;
static uint8_t s_custom_preset_idx = 0;
static char s_custom_label[16] = "MEDIA";
static int32_t s_custom_step_accum = 0;
static bool s_custom_held = false;
static bool s_custom_rotated_while_held = false;
static bool s_live_pressed = false;
static int64_t s_last_telem_us = 0;
static int16_t s_last_telem_decideg = -9999;
static int16_t s_last_telem_pos = -9999;
static uint8_t s_last_telem_mode = 0xFF;
static uint8_t s_last_telem_pressed = 0xFF;
static uint8_t s_last_telem_press_pct = 0xFF;
static uint8_t s_last_telem_db_ms = 0xFF;
static uint8_t s_last_telem_load_pct = 0xFF;
static uint16_t s_last_telem_span_div16 = 0xFFFF;
static uint8_t s_last_telem_screen = 0xFF;
static uint8_t s_last_telem_focus = 0xFF;
static uint8_t s_last_telem_sub = 0xFF;
static uint8_t s_last_telem_flags = 0xFF;
static uint16_t s_last_telem_pomo = 0xFFFF;
static volatile bool s_force_telem_push = false;
static bool s_standalone_sleeping = false;

static void app_wake_from_standalone_sleep(void)
{
    board_power_note_activity();
    ui_phase_b_set_dim(false);
    if (s_standalone_sleeping) {
        s_standalone_sleeping = false;
        display_set_sleep(false);
        if (!battery_monitor_is_low()) {
            haptics_set_brake_enabled(true);
        }
    }
}

static void app_poll_standalone_power_save(void)
{
    if (input_strain_cal_active() || ui_phase_b_notify_active() || battery_monitor_is_low()) {
        return;
    }
    bool standalone = board_power_is_standalone();
    uint32_t idle_ms = board_power_idle_ms();
    if (!standalone) {
        if (s_standalone_sleeping || ui_phase_b_is_dim()) {
            app_wake_from_standalone_sleep();
        }
        return;
    }
    if (idle_ms >= 60000U) {
        if (!s_standalone_sleeping) {
            s_standalone_sleeping = true;
            ui_phase_b_set_dim(true);
            display_set_sleep(true);
            haptics_set_brake_enabled(false);
        }
    } else if (idle_ms >= 30000U) {
        ui_phase_b_set_dim(true);
    }
}

static void app_poll_encoder_telemetry(void)
{
    if (input_strain_cal_active()) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    bool direct_rx = host_link_is_direct_rx_alive();
    bool remote_active = host_link_is_remote_motor_active();
    int64_t min_interval_us = (!direct_rx && remote_active) ? 24000LL : 40000LL;
    if (!s_force_telem_push && (now_us - s_last_telem_us < min_interval_us)) {
        return;
    }
    /* AS5047 shaft angle decreases on CW rotation; negate so CW increases 0..359.9° */
    float rad = haptics_get_ui_telemetry_angle_rad();
    float ddeg_f = fmodf(-rad * (1800.0f / 3.14159265f), 3600.0f);
    if (ddeg_f < 0.0f) {
        ddeg_f += 3600.0f;
    }
    int16_t decideg = (int16_t)lrintf(ddeg_f);
    if (decideg >= 3600) {
        decideg = 0;
    }
    int32_t raw_pos = (s_current_mode == APP_MODE_CUSTOM) ? s_custom_step_accum : haptics_get_position();
    int16_t pos16 = (int16_t)(raw_pos > 32000 ? 32000 : (raw_pos < -32000 ? -32000 : raw_pos));
    uint8_t mode_u8 = (uint8_t)s_current_mode;
    uint8_t pressed_u8 = s_live_pressed ? 1 : 0;

    uint8_t press_pct = 65;
    uint8_t db_ms = 90;
    uint8_t load_pct = 0;
    uint16_t span_div16 = 0;
    input_strain_get_tuning(&press_pct, &db_ms, &load_pct, &span_div16);

    int16_t ang_diff = decideg - s_last_telem_decideg;
    if (ang_diff < 0) ang_diff = -ang_diff;
    if (ang_diff > 1800) ang_diff = (int16_t)(3600 - ang_diff);

    int load_diff = (int)load_pct - (int)s_last_telem_load_pct;
    if (load_diff < 0) load_diff = -load_diff;
    bool load_changed = (load_diff >= 2) ||
                        (load_pct == 0 && s_last_telem_load_pct != 0 && s_last_telem_load_pct != 0xFF);

    uint8_t screen_id = 0, focus_idx = 0, sub_val = 0, ui_flags = 0;
    uint16_t pomo_rem = 0;
    ui_screens_get_mirror_state(&screen_id, &focus_idx, &sub_val, &ui_flags, &pomo_rem);
    uint8_t knob_batt = battery_monitor_percent();

    bool changed = s_force_telem_push ||
                   (ang_diff >= 3) || (pos16 != s_last_telem_pos) ||
                   (mode_u8 != s_last_telem_mode) || (pressed_u8 != s_last_telem_pressed) ||
                   (press_pct != s_last_telem_press_pct) || (db_ms != s_last_telem_db_ms) ||
                   (span_div16 != s_last_telem_span_div16) || load_changed ||
                   (screen_id != s_last_telem_screen) || (focus_idx != s_last_telem_focus) ||
                   (sub_val != s_last_telem_sub) || (ui_flags != s_last_telem_flags) ||
                   (pomo_rem != s_last_telem_pomo);
    int64_t hb_interval_us = direct_rx ? 600000LL : (remote_active ? 26000LL : 80000LL);
    bool heartbeat = (now_us - s_last_telem_us >= hb_interval_us);
    if (changed || heartbeat) {
        s_force_telem_push = false;
        s_last_telem_us = now_us;
        s_last_telem_decideg = decideg;
        s_last_telem_pos = pos16;
        s_last_telem_mode = mode_u8;
        s_last_telem_pressed = pressed_u8;
        s_last_telem_press_pct = press_pct;
        s_last_telem_db_ms = db_ms;
        s_last_telem_load_pct = load_pct;
        s_last_telem_span_div16 = span_div16;
        s_last_telem_screen = screen_id;
        s_last_telem_focus = focus_idx;
        s_last_telem_sub = sub_val;
        s_last_telem_flags = ui_flags;
        s_last_telem_pomo = pomo_rem;
        (void)host_link_send_knob_telemetry(mode_u8, pressed_u8, decideg, pos16,
                                            press_pct, db_ms, load_pct, span_div16,
                                            screen_id, focus_idx, sub_val,
                                            knob_batt, ui_flags, pomo_rem);
    }
}

/** 事件分发任务句柄 */
static TaskHandle_t s_dispatch_task;

/** @brief 应变校准文案回调，转给 UI 子屏 */
static void app_strain_cal_prompt(const char *text)
{
    ui_screen_sub_strain_cal_set_prompt(text);
}

/** @brief 应变校准结束回调 */
static void app_strain_cal_done(bool ok)
{
    ui_screen_sub_strain_cal_on_done(ok);
}

/** @brief 低电量时屏蔽按压类事件，避免误触 */
static bool app_battery_blocks_press(knob_event_type_t type)
{
    if (!battery_monitor_is_low()) {
        return false;
    }
    return type == KNOB_EVT_PRESS || type == KNOB_EVT_RELEASE || type == KNOB_EVT_LONG_PRESS;
}

/** @brief 开机 Welcome 闪屏期间屏蔽按压，避免打断启动流程 */
static bool app_boot_splash_blocks_press(knob_event_type_t type)
{
    if (!ui_screens_boot_splash_active()) {
        return false;
    }
    return type == KNOB_EVT_PRESS || type == KNOB_EVT_RELEASE || type == KNOB_EVT_LONG_PRESS;
}

/**
 * @brief 单事件处理：模式切换、旋转/按压路由、host/键盘同步、远程命令
 *
 * Surface Dial 模式下旋转/短按交给 BLE。
 * host→device：HOST_STATS、POWER_STATS、AUDIO_STATUS、POWER_PREVIEW 转 UI。
 */
static void app_handle_event(const knob_event_t *event)
{
    switch (event->type) {
    case KNOB_EVT_MODE_ENTER:
        s_current_mode = event->data.mode_change.mode;
        ESP_LOGI(TAG, "Enter mode %d", (int)s_current_mode);
        board_power_note_activity();
        board_power_set_dial_active(s_current_mode == APP_MODE_SURFACE_DIAL);
        board_power_set_custom_active(s_current_mode == APP_MODE_CUSTOM);
        host_link_set_ble_coex_mode(s_current_mode == APP_MODE_SURFACE_DIAL);
        if (s_current_mode == APP_MODE_CUSTOM) {
            host_link_ensure_rf_bridge();
        }
        led_ring_set_dial_active(s_current_mode == APP_MODE_SURFACE_DIAL);
        ble_dial_set_active(s_current_mode == APP_MODE_SURFACE_DIAL);
        haptics_set_instrument_active(s_current_mode == APP_MODE_INSTRUMENT);
        if (s_current_mode == APP_MODE_SURFACE_DIAL) {
            haptics_set_profile(4);
            input_strain_set_long_press_ms(3000);
            input_strain_reset_long_press_progress();
        } else if (s_current_mode == APP_MODE_CUSTOM) {
            haptics_set_profile(s_custom_haptic_profile);
            input_strain_set_long_press_ms(1400);
            input_strain_reset_long_press_progress();
            s_custom_held = false;
            s_custom_rotated_while_held = false;
            (void)host_link_send_knob_input(3, 1, s_custom_preset_idx);
        }
        ui_on_event(event);
        if (s_current_mode == APP_MODE_CUSTOM) {
            ui_screens_update_custom_overlay(s_custom_preset_idx, s_custom_label,
                                             s_custom_step_accum, false);
        }
        break;
    case KNOB_EVT_MODE_EXIT:
        {
            bool from_dial = (s_current_mode == APP_MODE_SURFACE_DIAL);
            bool from_custom = (s_current_mode == APP_MODE_CUSTOM);
            s_current_mode = APP_MODE_MENU;
            board_power_note_activity();
            board_power_set_dial_active(false);
            board_power_set_custom_active(false);
            led_ring_set_dial_active(false);
            haptics_set_instrument_active(false);
            if (from_dial) {
                ui_screens_on_dial_mode_exit();
                input_strain_set_long_press_ms(1400);
                input_strain_reset_long_press_progress();
            } else if (from_custom) {
                s_custom_held = false;
                s_custom_rotated_while_held = false;
                ui_screens_on_custom_mode_exit();
                input_strain_set_long_press_ms(1400);
                input_strain_reset_long_press_progress();
                (void)host_link_send_knob_input(3, 0, s_custom_preset_idx);
            }
            /* 先同步恢复菜单档位，避免异步 set_position 导致首帧旋转跳到图标 0 */
            ui_screens_apply_menu_haptics();
            /* 先恢复菜单 UI 再关 BLE，降低峰值堆占用 */
            ui_request_on_mode(APP_MODE_MENU);
            ble_dial_set_active(false);
            host_link_set_ble_coex_mode(false);
            ESP_LOGI(TAG, "Back to menu");
        }
        break;
    case KNOB_EVT_REMOTE_CMD: {
        esp_err_t err = host_link_send_remote_cmd(event->data.remote.cmd,
                                                  event->data.remote.arg0,
                                                  event->data.remote.arg1,
                                                  event->data.remote.arg2);
        if (err != ESP_OK) {
            ESP_LOGW(TAG, "remote cmd %u tx failed: %s",
                     (unsigned)event->data.remote.cmd, esp_err_to_name(err));
        }
        break;
    }
    case KNOB_EVT_HOST_STATS:
        haptics_set_cpu_load((float)event->data.host_stats.cpu_pct);
        ui_screens_on_host_stats(event->data.host_stats.cpu_pct,
                                 event->data.host_stats.gpu_pct,
                                 event->data.host_stats.ram_pct);
        break;
    case KNOB_EVT_KEYBOARD_POWER:
        ui_screens_on_keyboard_power(event->data.keyboard_power.bus_mv,
                                     event->data.keyboard_power.current_ma);
        break;
    case KNOB_EVT_KEYBOARD_AUDIO:
        ui_screens_on_keyboard_audio(event->data.keyboard_audio.sound_on);
        break;
    case KNOB_EVT_KEYBOARD_FW:
        ui_screens_on_keyboard_fw(event->data.keyboard_fw.hw_version,
                                  event->data.keyboard_fw.version);
        break;
    case KNOB_EVT_TYPING_HUD:
        ui_screens_on_typing_hud(event->data.typing_hud.wpm,
                                 event->data.typing_hud.peak_wpm,
                                 event->data.typing_hud.strokes,
                                 event->data.typing_hud.active_mode,
                                 event->data.typing_hud.ble_slot,
                                 event->data.typing_hud.flags,
                                 event->data.typing_hud.kvm_label);
        break;
    case KNOB_EVT_NOTIFY_CARD:
        app_wake_from_standalone_sleep();
        ui_phase_b_show_notify(event->data.notify_card.icon_id,
                               event->data.notify_card.r,
                               event->data.notify_card.g,
                               event->data.notify_card.b,
                               event->data.notify_card.pulse_lvl,
                               event->data.notify_card.dur_s,
                               event->data.notify_card.title,
                               event->data.notify_card.body);
        s_force_telem_push = true;
        break;
    case KNOB_EVT_CLOCK_SYNC:
        ui_phase_b_on_clock_sync(event->data.clock_sync.epoch,
                                 event->data.clock_sync.tz_min,
                                 event->data.clock_sync.kb_batt_pct,
                                 event->data.clock_sync.kb_charging,
                                 event->data.clock_sync.strokes);
        break;
    case KNOB_EVT_POWER_PREVIEW:
        ui_screens_power_preview(event->data.power_preview.pressed);
        break;
    case KNOB_EVT_ROTATION:
        app_wake_from_standalone_sleep();
        if (s_current_mode == APP_MODE_CUSTOM) {
            int32_t d = event->data.rotation.delta_steps;
            if (d != 0) {
                int8_t clamped = (int8_t)(d > 32 ? 32 : (d < -32 ? -32 : d));
                s_custom_step_accum += d;
                if (s_custom_held) {
                    s_custom_rotated_while_held = true;
                }
                (void)host_link_send_knob_input(1, clamped, s_custom_held ? 1 : 0);
                ui_screens_update_custom_overlay(s_custom_preset_idx, s_custom_label,
                                                 s_custom_step_accum, s_custom_held);
            }
            break;
        }
        if (s_current_mode != APP_MODE_SURFACE_DIAL) {
            ui_on_event(event);
        }
        ble_dial_on_event(event);
        break;
    case KNOB_EVT_PRESS:
        if (app_battery_blocks_press(event->type) || app_boot_splash_blocks_press(event->type)) {
            break;
        }
        app_wake_from_standalone_sleep();
        s_live_pressed = true;
        if (s_current_mode == APP_MODE_CUSTOM) {
            s_custom_held = true;
            s_custom_rotated_while_held = false;
            ui_screens_update_custom_overlay(s_custom_preset_idx, s_custom_label,
                                             s_custom_step_accum, true);
            break;
        }
        if (s_current_mode != APP_MODE_SURFACE_DIAL) {
            ui_on_event(event);
        }
        ble_dial_on_event(event);
        break;
    case KNOB_EVT_RELEASE:
        if (app_battery_blocks_press(event->type) || app_boot_splash_blocks_press(event->type)) {
            break;
        }
        board_power_note_activity();
        s_live_pressed = false;
        if (s_current_mode == APP_MODE_CUSTOM) {
            bool fire_click = s_custom_held && !s_custom_rotated_while_held;
            s_custom_held = false;
            s_custom_rotated_while_held = false;
            if (fire_click) {
                (void)host_link_send_knob_input(2, 0, 0);
            }
            ui_screens_update_custom_overlay(s_custom_preset_idx, s_custom_label,
                                             s_custom_step_accum, false);
            break;
        }
        if (s_current_mode != APP_MODE_SURFACE_DIAL) {
            ui_on_event(event);
        }
        ble_dial_on_event(event);
        break;
    case KNOB_EVT_LONG_PRESS:
        if (app_battery_blocks_press(event->type) || app_boot_splash_blocks_press(event->type)) {
            break;
        }
        board_power_note_activity();
        haptics_on_long_press();
        if (s_current_mode == APP_MODE_SURFACE_DIAL || s_current_mode == APP_MODE_CUSTOM) {
            ESP_LOGI(TAG, "Submode long press -> exit");
            knob_event_t exit_evt = { .type = KNOB_EVT_MODE_EXIT };
            app_handle_event(&exit_evt);
        } else {
            ui_on_event(event);
        }
        ble_dial_on_event(event);
        break;
    case KNOB_EVT_CUSTOM_CFG: {
        s_custom_preset_idx = event->data.custom_cfg.preset_idx & 0x03;
        if (event->data.custom_cfg.haptic_profile <= 10) {
            s_custom_haptic_profile = event->data.custom_cfg.haptic_profile;
        }
        if (event->data.custom_cfg.label[0] != '\0') {
            size_t j = 0;
            for (size_t i = 0; i < sizeof(event->data.custom_cfg.label) &&
                               event->data.custom_cfg.label[i] != '\0' &&
                               j + 1 < sizeof(s_custom_label);
                 i++) {
                unsigned char ch = (unsigned char)event->data.custom_cfg.label[i];
                if (ch >= 0x20 && ch <= 0x7E) {
                    s_custom_label[j++] = (char)ch;
                }
            }
            if (j > 0) {
                s_custom_label[j] = '\0';
            }
        }
        if (event->data.custom_cfg.active) {
            if (s_current_mode != APP_MODE_CUSTOM) {
                knob_event_t enter_evt = {};
                enter_evt.type = KNOB_EVT_MODE_ENTER;
                enter_evt.data.mode_change.mode = APP_MODE_CUSTOM;
                app_handle_event(&enter_evt);
            } else {
                haptics_set_profile(s_custom_haptic_profile);
                ui_screens_update_custom_overlay(s_custom_preset_idx, s_custom_label,
                                                 s_custom_step_accum, s_custom_held);
            }
        } else if (s_current_mode == APP_MODE_CUSTOM) {
            knob_event_t exit_evt = { .type = KNOB_EVT_MODE_EXIT };
            app_handle_event(&exit_evt);
        }
        break;
    }
    case KNOB_EVT_REMOTE_MOTOR: {
        uint8_t op = event->data.remote_motor.op;
        uint8_t a0 = event->data.remote_motor.a0;
        uint8_t a1 = event->data.remote_motor.a1;
        uint8_t a2 = event->data.remote_motor.a2;
        if (op == 1) {
            haptics_remote_rotate_steps((int16_t)(int8_t)a0, (a1 & 1) != 0);
        } else if (op == 2) {
            int16_t deg = (int16_t)((uint16_t)a0 | ((uint16_t)a1 << 8));
            haptics_remote_rotate_degrees(deg);
        } else if (op == 3) {
            haptics_remote_pulse(a0);
        } else if (op == 4) {
            if (a0 == 1) {
                haptics_remote_pulse(1);
                knob_event_t pe = { .type = KNOB_EVT_PRESS };
                knob_event_t re = { .type = KNOB_EVT_RELEASE };
                app_handle_event(&pe);
                app_handle_event(&re);
            } else if (a0 == 2) {
                knob_event_t le = { .type = KNOB_EVT_LONG_PRESS };
                app_handle_event(&le);
            } else if (a0 == 3) {
                if (s_current_mode != APP_MODE_CUSTOM) {
                    knob_event_t ce = {};
                    ce.type = KNOB_EVT_MODE_ENTER;
                    ce.data.mode_change.mode = APP_MODE_CUSTOM;
                    app_handle_event(&ce);
                }
            } else if (a0 == 4) {
                knob_event_t xe = { .type = KNOB_EVT_MODE_EXIT };
                app_handle_event(&xe);
            } else if (a0 == 5 && a1 <= 10) {
                s_custom_haptic_profile = a1;
                haptics_set_profile(a1);
            }
        } else if (op == 7) {
            bool save_nvs = (a2 & 0x01) != 0;
            bool tare_zero = (a2 & 0x02) != 0;
            if (tare_zero) {
                (void)input_strain_tare_zero(save_nvs);
            }
            bool has_tuning = (a0 >= 15 && a0 <= 160) || (a1 >= 40 && a1 <= 240);
            if (has_tuning || (save_nvs && !tare_zero)) {
                uint8_t cur_p = 65;
                uint8_t cur_d = 90;
                input_strain_get_tuning(&cur_p, &cur_d, NULL, NULL);
                uint8_t new_p = (a0 >= 15 && a0 <= 160) ? a0 : cur_p;
                uint8_t new_d = (a1 >= 40 && a1 <= 240) ? a1 : cur_d;
                (void)input_strain_set_tuning(new_p, new_d, save_nvs);
            }
            if (save_nvs || tare_zero) {
                haptics_remote_pulse(2);
            }
            s_force_telem_push = true;
        } else if (op == 8) {
            uint16_t ddeg = (uint16_t)(((uint16_t)a0 | ((uint16_t)a1 << 8)) % 3600U);
            bool emit_detents = (a2 & 0x01) != 0;
            bool release = (a2 & 0x02) != 0;
            haptics_remote_follow_decideg(ddeg, emit_detents, release);
        } else if (op == 9) {
            if (a0 < (uint8_t)BOARD_PWR_HOLD_MODE_COUNT) {
                board_power_set_hold_mode((board_power_hold_mode_t)a0, (a2 & 0x01) != 0);
            }
        } else if (op == 10) {
            app_wake_from_standalone_sleep();
            ui_screens_remote_navigate(a0, a1, a2);
            haptics_remote_pulse(1);
            s_force_telem_push = true;
        } else if (op == 11) {
            app_wake_from_standalone_sleep();
            ui_phase_b_pomodoro_remote(a0, a1);
            s_force_telem_push = true;
        } else if (op == 12) {
            (void)ui_phase_b_dismiss_notify();
            s_force_telem_push = true;
        }
        break;
    }
    case KNOB_EVT_BATTERY_LOW:
        board_power_set_battery_low(true);
        haptics_set_brake_enabled(false);
        ui_screens_set_low_power(true);
        break;
    case KNOB_EVT_BATTERY_OK:
        board_power_set_battery_low(false);
        haptics_set_brake_enabled(true);
        ui_screens_set_low_power(false);
        break;
    default:
        break;
    }
}

/** @brief 阻塞读取 event_bus 并分发 */
static void app_dispatch_task(void *arg)
{
    knob_event_t event;
    (void)arg;

    while (true) {
        TickType_t wait_ticks = (!host_link_is_direct_rx_alive() && host_link_is_remote_motor_active())
                                    ? pdMS_TO_TICKS(18)
                                    : pdMS_TO_TICKS(35);
        if (event_bus_subscribe(&event, wait_ticks)) {
            app_handle_event(&event);
        }
        board_power_refresh_latch();
        app_poll_standalone_power_save();
        app_poll_encoder_telemetry();
    }
}

esp_err_t app_init(void)
{
    ESP_ERROR_CHECK(event_bus_init());
    ESP_ERROR_CHECK(board_init());
    ESP_ERROR_CHECK(battery_monitor_init());
    ESP_ERROR_CHECK(haptics_init());
    ESP_ERROR_CHECK(haptics_start());
    ESP_ERROR_CHECK(host_link_init());
    ESP_ERROR_CHECK(input_strain_init());
    ESP_ERROR_CHECK(led_ring_init());
    ESP_ERROR_CHECK(ui_init());
    input_strain_cal_set_ui_hooks(app_strain_cal_prompt, app_strain_cal_done);
    return ESP_OK;
}

esp_err_t app_start(void)
{
    ESP_ERROR_CHECK(ui_start());
    ESP_ERROR_CHECK(battery_monitor_start());
    ESP_ERROR_CHECK(input_strain_start());
    ESP_ERROR_CHECK(led_ring_start());
    BaseType_t ok = xTaskCreatePinnedToCore(
        app_dispatch_task, "app_dispatch", 8192, NULL, 5, &s_dispatch_task, 1);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "Application dispatcher started");
    return ESP_OK;
}

app_mode_t app_get_mode(void)
{
    return s_current_mode;
}
