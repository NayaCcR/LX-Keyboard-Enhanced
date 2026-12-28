#include "ui_phase_b.h"

#include <stdio.h>
#include <string.h>

#include "battery_monitor.h"
#include "board.h"
#include "display.h"
#include "esp_timer.h"
#include "haptics.h"
#include "host_link.h"
#include "ui_i18n.h"
#include "ui_nav.h"
#include "ui_screens.h"
#include "ui_screens_internal.h"

/* ==================== Pomodoro State ==================== */
enum {
    POMO_IDLE = 0,
    POMO_RUNNING = 1,
    POMO_PAUSED = 2,
    POMO_DONE = 3,
};

static lv_obj_t *s_pomo_panel;
static lv_obj_t *s_pomo_arc;
static lv_obj_t *s_pomo_badge_lbl;
static lv_obj_t *s_pomo_time_lbl;
static lv_obj_t *s_pomo_hint_lbl;
static uint8_t s_pomo_target_min = 25;
static uint16_t s_pomo_rem_sec = 25 * 60;
static uint8_t s_pomo_state = POMO_IDLE;
static uint8_t s_pomo_done_pulses = 0;

/* ==================== Clock Screensaver State ==================== */
static lv_obj_t *s_clock_panel;
static lv_obj_t *s_clock_sec_arc;
static lv_obj_t *s_clock_hm_lbl;
static lv_obj_t *s_clock_sec_lbl;
static lv_obj_t *s_clock_date_lbl;
static lv_obj_t *s_clock_strokes_lbl;
static lv_obj_t *s_clock_batt_lbl;
static uint32_t s_sync_epoch = 0;
static int64_t s_sync_mono_us = 0;
static int16_t s_tz_min = 480;
static uint8_t s_kb_batt_pct = 0xFF;
static uint8_t s_kb_charging = 0;
static uint32_t s_kb_strokes = 0;
static uint8_t s_clock_view = 0; /* 0 = 极简数字表盘, 1 = 双电量桌面仪表 */

/* ==================== Physical Notification Center ==================== */
static lv_obj_t *s_notify_panel;
static lv_obj_t *s_notify_arc;
static lv_obj_t *s_notify_cat_lbl;
static lv_obj_t *s_notify_title_lbl;
static lv_obj_t *s_notify_body_lbl;
static lv_obj_t *s_notify_hint_lbl;
static volatile bool s_notify_active = false;
static int64_t s_notify_expire_us = 0;
static uint32_t s_notify_total_ms = 6000;

/* ==================== Global Status Pill & Dim Veil ==================== */
static lv_obj_t *s_status_pill;
static lv_obj_t *s_dim_veil;
static volatile bool s_dim_active = false;
static lv_timer_t *s_tick_timer;

static const char *const kNotifyCatNames[8] = {
    "NOTICE", "MESSAGE", "MAIL", "CALENDAR", "POMODORO", "ALERT", "MUSIC", "SMART HOME"
};

static lv_obj_t *create_round_panel(void)
{
    lv_obj_t *p = lv_obj_create(lv_scr_act());
    lv_obj_set_size(p, 240, 240);
    lv_obj_set_style_bg_color(p, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(p, LV_OPA_COVER, LV_PART_MAIN);
    lv_obj_set_style_border_width(p, 0, LV_PART_MAIN);
    lv_obj_set_style_pad_all(p, 0, LV_PART_MAIN);
    lv_obj_clear_flag(p, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_flag(p, LV_OBJ_FLAG_HIDDEN);
    return p;
}

static void pomo_refresh_locked(void)
{
    if (s_pomo_panel == NULL) return;
    uint16_t total_sec = (uint16_t)s_pomo_target_min * 60u;
    if (total_sec == 0) total_sec = 60;
    uint16_t disp_sec = (s_pomo_state == POMO_IDLE) ? total_sec : s_pomo_rem_sec;
    unsigned mm = disp_sec / 60u;
    unsigned ss = disp_sec % 60u;

    uint32_t col = 0x34D399; /* emerald */
    const char *badge = "POMODORO";
    const char *hint = "TURN MIN · PRESS START";
    if (s_pomo_state == POMO_RUNNING) {
        col = 0xF97316; /* focus orange */
        badge = "FOCUS RUNNING";
        hint = "PRESS PAUSE · HOLD EXIT";
    } else if (s_pomo_state == POMO_PAUSED) {
        col = 0xFBBF24; /* amber */
        badge = "PAUSED";
        hint = "PRESS RESUME · HOLD RESET";
    } else if (s_pomo_state == POMO_DONE) {
        col = 0x38BDF8; /* sky */
        badge = "FOCUS COMPLETE!";
        hint = "PRESS TO RESET";
    }

    if (s_pomo_arc != NULL) {
        int32_t arc_val = (int32_t)((uint32_t)disp_sec * 360u / total_sec);
        if (s_pomo_state == POMO_IDLE) {
            arc_val = (int32_t)((uint32_t)s_pomo_target_min * 360u / 60u);
        }
        lv_arc_set_value(s_pomo_arc, arc_val);
        lv_obj_set_style_arc_color(s_pomo_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
    if (s_pomo_badge_lbl != NULL) {
        lv_label_set_text(s_pomo_badge_lbl, badge);
        lv_obj_set_style_text_color(s_pomo_badge_lbl, lv_color_hex(col), LV_PART_MAIN);
    }
    if (s_pomo_time_lbl != NULL) {
        lv_label_set_text_fmt(s_pomo_time_lbl, "%02u:%02u", mm, ss);
    }
    if (s_pomo_hint_lbl != NULL) {
        lv_label_set_text(s_pomo_hint_lbl, hint);
    }
}

static void clock_refresh_locked(void)
{
    if (s_clock_panel == NULL) return;
    uint32_t hh = 0, mm = 0, ss = 0;
    bool valid = (s_sync_epoch > 1700000000u);
    if (valid) {
        int64_t elapsed_s = (esp_timer_get_time() - s_sync_mono_us) / 1000000LL;
        if (elapsed_s < 0) elapsed_s = 0;
        int64_t local_s = (int64_t)s_sync_epoch + elapsed_s + (int64_t)s_tz_min * 60LL;
        int64_t day_s = local_s % 86400LL;
        if (day_s < 0) day_s += 86400LL;
        hh = (uint32_t)(day_s / 3600LL);
        mm = (uint32_t)((day_s % 3600LL) / 60LL);
        ss = (uint32_t)(day_s % 60LL);
    } else {
        uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000LL);
        hh = (up / 3600u) % 24u;
        mm = (up / 60u) % 60u;
        ss = up % 60u;
    }

    if (s_clock_sec_arc != NULL) {
        lv_arc_set_value(s_clock_sec_arc, (int32_t)(ss * 6u));
        lv_obj_set_style_arc_color(s_clock_sec_arc,
                                   lv_color_hex(s_clock_view ? 0xA855F7 : 0x38BDF8),
                                   LV_PART_INDICATOR);
    }
    if (s_clock_hm_lbl != NULL) {
        lv_label_set_text_fmt(s_clock_hm_lbl, "%02lu:%02lu", (unsigned long)hh, (unsigned long)mm);
    }
    if (s_clock_sec_lbl != NULL) {
        lv_label_set_text_fmt(s_clock_sec_lbl, ":%02lu", (unsigned long)ss);
    }
    if (s_clock_date_lbl != NULL) {
        lv_label_set_text(s_clock_date_lbl, valid ? (s_clock_view ? "DESK HUD" : "SNTP LIVE") : "UPTIME");
    }
    if (s_clock_strokes_lbl != NULL) {
        lv_label_set_text_fmt(s_clock_strokes_lbl, "KEYS %lu", (unsigned long)s_kb_strokes);
    }
    if (s_clock_batt_lbl != NULL) {
        uint8_t kp = battery_monitor_percent();
        char kb_s[12], kn_s[12];
        if (s_kb_batt_pct <= 100u) {
            snprintf(kb_s, sizeof(kb_s), "KB %u%%%s", (unsigned)s_kb_batt_pct, s_kb_charging ? "+" : "");
        } else {
            snprintf(kb_s, sizeof(kb_s), "KB --");
        }
        if (kp <= 100u) {
            snprintf(kn_s, sizeof(kn_s), "KN %u%%", (unsigned)kp);
        } else {
            snprintf(kn_s, sizeof(kn_s), "KN --");
        }
        lv_label_set_text_fmt(s_clock_batt_lbl, "%s  ·  %s", kb_s, kn_s);
    }
}

static void status_pill_refresh_locked(void)
{
    if (s_status_pill == NULL) return;
    bool show = (ui_screens_current() == UI_SCR_MENU && !ui_screens_is_surface_dial() &&
                 !ui_screens_is_custom_mode() && !ui_screens_boot_splash_active());
    if (!show) {
        lv_obj_add_flag(s_status_pill, LV_OBJ_FLAG_HIDDEN);
        return;
    }
    bool rf = board_power_is_standalone() || !host_link_is_direct_rx_alive();
    uint8_t kp = battery_monitor_percent();
    char buf[28];
    if (s_pomo_state == POMO_RUNNING) {
        snprintf(buf, sizeof(buf), "%s %02u:%02u", rf ? "RF" : "TOM",
                 (unsigned)(s_pomo_rem_sec / 60u), (unsigned)(s_pomo_rem_sec % 60u));
    } else if (kp <= 100u) {
        snprintf(buf, sizeof(buf), "%s %u%%", rf ? "RF" : "BAT", (unsigned)kp);
    } else {
        snprintf(buf, sizeof(buf), "%s", rf ? "RF LINK" : "DOCKED");
    }
    lv_label_set_text(s_status_pill, buf);
    lv_obj_set_style_text_color(s_status_pill,
                                lv_color_hex(s_pomo_state == POMO_RUNNING ? 0xF97316
                                             : (rf ? 0x38BDF8 : 0x64748B)),
                                LV_PART_MAIN);
    lv_obj_clear_flag(s_status_pill, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_status_pill);
}

static void phase_b_tick_cb(lv_timer_t *timer)
{
    (void)timer;
    static int64_t s_last_sec_us = 0;
    int64_t now_us = esp_timer_get_time();

    /* 1-second tick for Pomodoro & Clock */
    if (s_last_sec_us == 0) {
        s_last_sec_us = now_us;
    } else if ((now_us - s_last_sec_us) >= 1000000LL) {
        s_last_sec_us += 1000000LL;
        if (s_pomo_state == POMO_RUNNING) {
            if (s_pomo_rem_sec > 0) {
                s_pomo_rem_sec--;
            }
            if (s_pomo_rem_sec == 0) {
                s_pomo_state = POMO_DONE;
                s_pomo_done_pulses = 3;
                (void)host_link_send_pomo_done(s_pomo_target_min, 0);
                ui_phase_b_show_notify(4, 52, 211, 153, 3, 8, "POMODORO DONE", "Take a short break!");
            }
            if (ui_screens_current() == UI_SCR_POMODORO) {
                pomo_refresh_locked();
            }
        }
        if (s_pomo_done_pulses > 0) {
            s_pomo_done_pulses--;
            haptics_remote_pulse(3);
        }
        if (ui_screens_current() == UI_SCR_CLOCK) {
            clock_refresh_locked();
        }
        status_pill_refresh_locked();
    }

    /* Update Notification countdown arc & auto-dismiss */
    if (s_notify_active && s_notify_panel != NULL) {
        int64_t rem_us = s_notify_expire_us - now_us;
        if (rem_us <= 0) {
            s_notify_active = false;
            lv_obj_add_flag(s_notify_panel, LV_OBJ_FLAG_HIDDEN);
        } else if (s_notify_arc != NULL && s_notify_total_ms > 0) {
            int32_t v = (int32_t)((rem_us / 1000LL) * 360LL / (int64_t)s_notify_total_ms);
            if (v < 0) v = 0;
            if (v > 360) v = 360;
            lv_arc_set_value(s_notify_arc, v);
        }
    }
}

void ui_phase_b_init(void)
{
    /* 1. Pomodoro Screen */
    s_pomo_panel = create_round_panel();
    s_pomo_arc = lv_arc_create(s_pomo_panel);
    lv_obj_set_size(s_pomo_arc, 224, 224);
    lv_arc_set_rotation(s_pomo_arc, 270);
    lv_arc_set_bg_angles(s_pomo_arc, 0, 360);
    lv_arc_set_range(s_pomo_arc, 0, 360);
    lv_obj_remove_style(s_pomo_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_pomo_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_pomo_arc, 10, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_pomo_arc, lv_color_hex(0x1E293B), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_pomo_arc, 10, LV_PART_INDICATOR);
    lv_obj_center(s_pomo_arc);

    s_pomo_badge_lbl = lv_label_create(s_pomo_panel);
    lv_obj_set_style_text_font(s_pomo_badge_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_pomo_badge_lbl, LV_ALIGN_CENTER, 0, -52);

    s_pomo_time_lbl = lv_label_create(s_pomo_panel);
    lv_obj_set_style_text_font(s_pomo_time_lbl, &lv_font_montserrat_34, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_pomo_time_lbl, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_pomo_time_lbl, LV_ALIGN_CENTER, 0, 0);

    s_pomo_hint_lbl = lv_label_create(s_pomo_panel);
    lv_obj_set_style_text_font(s_pomo_hint_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_pomo_hint_lbl, lv_color_hex(0x64748B), LV_PART_MAIN);
    lv_obj_align(s_pomo_hint_lbl, LV_ALIGN_CENTER, 0, 56);
    pomo_refresh_locked();

    /* 2. Clock Screensaver */
    s_clock_panel = create_round_panel();
    s_clock_sec_arc = lv_arc_create(s_clock_panel);
    lv_obj_set_size(s_clock_sec_arc, 228, 228);
    lv_arc_set_rotation(s_clock_sec_arc, 270);
    lv_arc_set_bg_angles(s_clock_sec_arc, 0, 360);
    lv_arc_set_range(s_clock_sec_arc, 0, 360);
    lv_obj_remove_style(s_clock_sec_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_clock_sec_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_clock_sec_arc, 5, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_clock_sec_arc, lv_color_hex(0x111827), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_clock_sec_arc, 5, LV_PART_INDICATOR);
    lv_obj_center(s_clock_sec_arc);

    s_clock_date_lbl = lv_label_create(s_clock_panel);
    lv_obj_set_style_text_font(s_clock_date_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_date_lbl, lv_color_hex(0x38BDF8), LV_PART_MAIN);
    lv_obj_align(s_clock_date_lbl, LV_ALIGN_CENTER, 0, -56);

    s_clock_hm_lbl = lv_label_create(s_clock_panel);
    lv_obj_set_style_text_font(s_clock_hm_lbl, &lv_font_montserrat_34, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_hm_lbl, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_clock_hm_lbl, LV_ALIGN_CENTER, -10, -8);

    s_clock_sec_lbl = lv_label_create(s_clock_panel);
    lv_obj_set_style_text_font(s_clock_sec_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_sec_lbl, lv_color_hex(0x94A3B8), LV_PART_MAIN);
    lv_obj_align(s_clock_sec_lbl, LV_ALIGN_CENTER, 56, 2);

    s_clock_strokes_lbl = lv_label_create(s_clock_panel);
    lv_obj_set_style_text_font(s_clock_strokes_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_strokes_lbl, lv_color_hex(0x94A3B8), LV_PART_MAIN);
    lv_obj_align(s_clock_strokes_lbl, LV_ALIGN_CENTER, 0, 34);

    s_clock_batt_lbl = lv_label_create(s_clock_panel);
    lv_obj_set_style_text_font(s_clock_batt_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_clock_batt_lbl, lv_color_hex(0x34D399), LV_PART_MAIN);
    lv_obj_align(s_clock_batt_lbl, LV_ALIGN_CENTER, 0, 62);
    clock_refresh_locked();

    /* 3. Physical Notification Center Overlay */
    s_notify_panel = create_round_panel();
    lv_obj_set_style_bg_color(s_notify_panel, lv_color_hex(0x070D19), LV_PART_MAIN);
    s_notify_arc = lv_arc_create(s_notify_panel);
    lv_obj_set_size(s_notify_arc, 232, 232);
    lv_arc_set_rotation(s_notify_arc, 270);
    lv_arc_set_bg_angles(s_notify_arc, 0, 360);
    lv_arc_set_range(s_notify_arc, 0, 360);
    lv_obj_remove_style(s_notify_arc, NULL, LV_PART_KNOB);
    lv_obj_clear_flag(s_notify_arc, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_style_arc_width(s_notify_arc, 8, LV_PART_MAIN);
    lv_obj_set_style_arc_color(s_notify_arc, lv_color_hex(0x162235), LV_PART_MAIN);
    lv_obj_set_style_arc_width(s_notify_arc, 8, LV_PART_INDICATOR);
    lv_obj_center(s_notify_arc);

    s_notify_cat_lbl = lv_label_create(s_notify_panel);
    lv_obj_set_style_text_font(s_notify_cat_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_align(s_notify_cat_lbl, LV_ALIGN_CENTER, 0, -64);

    s_notify_title_lbl = lv_label_create(s_notify_panel);
    lv_obj_set_width(s_notify_title_lbl, 184);
    lv_label_set_long_mode(s_notify_title_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_notify_title_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_notify_title_lbl, UI_FONT_MENU_CAPTION, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_notify_title_lbl, lv_color_white(), LV_PART_MAIN);
    lv_obj_align(s_notify_title_lbl, LV_ALIGN_CENTER, 0, -18);

    s_notify_body_lbl = lv_label_create(s_notify_panel);
    lv_obj_set_width(s_notify_body_lbl, 176);
    lv_label_set_long_mode(s_notify_body_lbl, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(s_notify_body_lbl, LV_TEXT_ALIGN_CENTER, LV_PART_MAIN);
    lv_obj_set_style_text_font(s_notify_body_lbl, UI_FONT_MENU_CAPTION, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_notify_body_lbl, lv_color_hex(0xCBD5E1), LV_PART_MAIN);
    lv_obj_align(s_notify_body_lbl, LV_ALIGN_CENTER, 0, 28);

    s_notify_hint_lbl = lv_label_create(s_notify_panel);
    lv_label_set_text(s_notify_hint_lbl, "PRESS TO DISMISS");
    lv_obj_set_style_text_font(s_notify_hint_lbl, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_notify_hint_lbl, lv_color_hex(0x64748B), LV_PART_MAIN);
    lv_obj_align(s_notify_hint_lbl, LV_ALIGN_CENTER, 0, 74);

    /* 4. Global top micro status pill (RF badge + knob battery %) */
    s_status_pill = lv_label_create(lv_scr_act());
    lv_obj_set_style_text_font(s_status_pill, &lv_font_montserrat_14, LV_PART_MAIN);
    lv_obj_set_style_text_color(s_status_pill, lv_color_hex(0x64748B), LV_PART_MAIN);
    lv_obj_align(s_status_pill, LV_ALIGN_TOP_MID, 0, 12);
    lv_obj_add_flag(s_status_pill, LV_OBJ_FLAG_HIDDEN);

    /* 5. Standalone 30s dim veil */
    s_dim_veil = lv_obj_create(lv_scr_act());
    lv_obj_set_size(s_dim_veil, 240, 240);
    lv_obj_set_style_bg_color(s_dim_veil, lv_color_black(), LV_PART_MAIN);
    lv_obj_set_style_bg_opa(s_dim_veil, LV_OPA_60, LV_PART_MAIN);
    lv_obj_set_style_border_width(s_dim_veil, 0, LV_PART_MAIN);
    lv_obj_clear_flag(s_dim_veil, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_add_flag(s_dim_veil, LV_OBJ_FLAG_HIDDEN);

    s_tick_timer = lv_timer_create(phase_b_tick_cb, 200, NULL);
}

void ui_phase_b_hide_screens(void)
{
    if (s_pomo_panel != NULL) lv_obj_add_flag(s_pomo_panel, LV_OBJ_FLAG_HIDDEN);
    if (s_clock_panel != NULL) lv_obj_add_flag(s_clock_panel, LV_OBJ_FLAG_HIDDEN);
}

lv_obj_t *ui_phase_b_get_panel(uint8_t screen_id)
{
    if (screen_id == (uint8_t)UI_SCR_POMODORO) return s_pomo_panel;
    if (screen_id == (uint8_t)UI_SCR_CLOCK) return s_clock_panel;
    return NULL;
}

void ui_phase_b_enter_pomodoro(void)
{
    ui_nav_clear_group();
    haptics_apply_profile_and_position(2, (int32_t)s_pomo_target_min);
    ui_nav_sync_position();
    pomo_refresh_locked();
}

void ui_phase_b_enter_clock(void)
{
    ui_nav_clear_group();
    haptics_set_profile(0);
    ui_nav_sync_position();
    clock_refresh_locked();
}

void ui_phase_b_pomodoro_on_encoder(int32_t delta)
{
    if (delta == 0 || ui_screens_current() != UI_SCR_POMODORO) return;
    if (s_pomo_state == POMO_RUNNING) {
        return; /* Lock target while actively counting */
    }
    int32_t next = (int32_t)s_pomo_target_min + delta;
    if (next < 1) next = 1;
    if (next > 60) next = 60;
    s_pomo_target_min = (uint8_t)next;
    s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
    s_pomo_state = POMO_IDLE;
    pomo_refresh_locked();
}

void ui_phase_b_pomodoro_on_press(void)
{
    if (s_pomo_state == POMO_IDLE) {
        s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
        s_pomo_state = POMO_RUNNING;
        haptics_remote_pulse(2);
    } else if (s_pomo_state == POMO_RUNNING) {
        s_pomo_state = POMO_PAUSED;
        haptics_remote_pulse(1);
    } else if (s_pomo_state == POMO_PAUSED) {
        s_pomo_state = POMO_RUNNING;
        haptics_remote_pulse(2);
    } else {
        s_pomo_state = POMO_IDLE;
        s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
        haptics_remote_pulse(1);
    }
    display_lock();
    pomo_refresh_locked();
    display_unlock();
}

void ui_phase_b_clock_on_encoder(int32_t delta)
{
    if (delta == 0 || ui_screens_current() != UI_SCR_CLOCK) return;
    s_clock_view = (uint8_t)((s_clock_view + 1u) & 1u);
    clock_refresh_locked();
}

void ui_phase_b_clock_on_press(void)
{
    ui_screens_show_menu();
    ui_screens_arm_menu_input_guard(300);
}

void ui_phase_b_pomodoro_remote(uint8_t cmd, uint8_t minutes)
{
    if (minutes >= 1 && minutes <= 60) {
        s_pomo_target_min = minutes;
        if (s_pomo_state != POMO_RUNNING || cmd == 0 || cmd == 3) {
            s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
        }
    }
    if (cmd == 0) {
        s_pomo_state = POMO_IDLE;
        s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
    } else if (cmd == 1) {
        if (s_pomo_rem_sec == 0) s_pomo_rem_sec = (uint16_t)s_pomo_target_min * 60u;
        s_pomo_state = POMO_RUNNING;
        haptics_remote_pulse(2);
    } else if (cmd == 2) {
        if (s_pomo_state == POMO_RUNNING) s_pomo_state = POMO_PAUSED;
        haptics_remote_pulse(1);
    } else if (cmd == 3) {
        s_pomo_state = POMO_IDLE;
        haptics_remote_pulse(1);
    }
    if (ui_screens_current() != UI_SCR_POMODORO) {
        ui_screens_show(UI_SCR_POMODORO);
    } else {
        display_lock();
        pomo_refresh_locked();
        display_unlock();
    }
}

void ui_phase_b_show_notify(uint8_t icon_id, uint8_t r, uint8_t g, uint8_t b,
                            uint8_t pulse_lvl, uint8_t dur_s,
                            const char *title, const char *body)
{
    if (s_notify_panel == NULL) return;
    if (dur_s < 2) dur_s = 2;
    if (dur_s > 30) dur_s = 30;
    uint32_t col = ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
    if (col == 0) col = 0x38BDF8;

    board_power_note_activity();
    ui_phase_b_set_dim(false);
    display_set_sleep(false);
    haptics_set_brake_enabled(true);
    if (pulse_lvl >= 1 && pulse_lvl <= 3) {
        haptics_remote_pulse(pulse_lvl);
    }

    display_lock();
    if (s_notify_arc != NULL) {
        lv_arc_set_value(s_notify_arc, 360);
        lv_obj_set_style_arc_color(s_notify_arc, lv_color_hex(col), LV_PART_INDICATOR);
    }
    if (s_notify_cat_lbl != NULL) {
        lv_label_set_text(s_notify_cat_lbl, kNotifyCatNames[icon_id & 7u]);
        lv_obj_set_style_text_color(s_notify_cat_lbl, lv_color_hex(col), LV_PART_MAIN);
    }
    if (s_notify_title_lbl != NULL) {
        lv_label_set_text(s_notify_title_lbl, (title && title[0]) ? title : "Notice");
    }
    if (s_notify_body_lbl != NULL) {
        lv_label_set_text(s_notify_body_lbl, body ? body : "");
    }
    s_notify_total_ms = (uint32_t)dur_s * 1000u;
    s_notify_expire_us = esp_timer_get_time() + (int64_t)s_notify_total_ms * 1000LL;
    s_notify_active = true;
    lv_obj_clear_flag(s_notify_panel, LV_OBJ_FLAG_HIDDEN);
    lv_obj_move_foreground(s_notify_panel);
    display_unlock();
}

bool ui_phase_b_dismiss_notify(void)
{
    if (!s_notify_active || s_notify_panel == NULL) return false;
    display_lock();
    s_notify_active = false;
    lv_obj_add_flag(s_notify_panel, LV_OBJ_FLAG_HIDDEN);
    display_unlock();
    haptics_remote_pulse(1);
    return true;
}

bool ui_phase_b_notify_active(void)
{
    return s_notify_active;
}

void ui_phase_b_on_clock_sync(uint32_t epoch, int16_t tz_min,
                              uint8_t kb_batt_pct, uint8_t kb_charging,
                              uint32_t strokes)
{
    if (epoch > 1700000000u) {
        s_sync_epoch = epoch;
        s_sync_mono_us = esp_timer_get_time();
    }
    s_tz_min = tz_min;
    s_kb_batt_pct = kb_batt_pct;
    s_kb_charging = kb_charging;
    s_kb_strokes = strokes;
    if (ui_screens_current() == UI_SCR_CLOCK) {
        display_lock();
        clock_refresh_locked();
        display_unlock();
    }
}

void ui_phase_b_set_dim(bool dim)
{
    if (s_dim_veil == NULL || s_dim_active == dim) return;
    s_dim_active = dim;
    display_lock();
    if (dim) {
        lv_obj_clear_flag(s_dim_veil, LV_OBJ_FLAG_HIDDEN);
        lv_obj_move_foreground(s_dim_veil);
    } else {
        lv_obj_add_flag(s_dim_veil, LV_OBJ_FLAG_HIDDEN);
    }
    display_unlock();
}

bool ui_phase_b_is_dim(void)
{
    return s_dim_active;
}

uint8_t ui_phase_b_pomo_minutes(void) { return s_pomo_target_min; }
uint8_t ui_phase_b_pomo_state(void) { return s_pomo_state; }
uint16_t ui_phase_b_pomo_rem_sec(void) { return s_pomo_rem_sec; }
bool ui_phase_b_pomo_running(void) { return s_pomo_state == POMO_RUNNING; }
uint8_t ui_phase_b_clock_view(void) { return s_clock_view; }
