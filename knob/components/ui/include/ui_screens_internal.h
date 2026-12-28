#pragma once

/**
 * @file ui_screens_internal.h
 * @brief UI 内部屏枚举与子屏 API（ui 组件内使用）
 */

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

/** 逻辑屏幕 ID（Connection 在 ui_screens.c，其余子屏多在 ui_screen_sub.c） */
typedef enum {
    UI_SCR_MENU = 0,
    UI_SCR_CONNECTION,
    UI_SCR_LED,
    UI_SCR_LED_HSV,
    UI_SCR_AUDIO,
    UI_SCR_STANDBY,
    UI_SCR_INSTRUMENT,
    UI_SCR_ASTRONAUT,
    UI_SCR_POWER,       /**< Standby→Power 或键盘 0x83 预览；显示键盘电压/电流 */
    UI_SCR_STRAIN_CAL,
    UI_SCR_VERSION,     /**< 旋钮与键盘双端固件版本号可滚动详情页（按下退出） */
    UI_SCR_POMODORO,    /**< Phase B: FOC 物理番茄钟 / 倒计时 */
    UI_SCR_CLOCK,       /**< Phase B: SNTP 网络时钟与双电量桌面仪表屏保 */
} ui_screen_t;

void ui_screens_hide_all(void);
void ui_screens_show(ui_screen_t screen);
ui_screen_t ui_screens_current(void);
lv_obj_t *ui_screens_get_title(void);

void ui_screen_sub_init(void);
void ui_screen_sub_ensure_init(void);
void ui_screen_sub_bind_nav(ui_screen_t screen);
void ui_screen_sub_hide_all(void);
lv_obj_t *ui_screen_sub_get_panel(ui_screen_t screen);
void ui_screen_sub_on_host_stats(uint8_t cpu, uint8_t gpu, uint8_t ram);
/** @brief 0x82：刷新 Power 屏电压/电流标签 */
void ui_screen_sub_on_keyboard_power(uint16_t bus_mv, int16_t current_ma);
/** @brief 0x84：更新 s_audio_muted 与 switch；进入 Audio 屏时 ui_screen_sub_audio_enter 再刷一次 */
void ui_screen_sub_on_keyboard_audio(bool sound_on);
/** @brief 0x87：缓存键盘硬件版本与固件版本号字符串 */
void ui_screen_sub_on_keyboard_fw(uint8_t hw_version, const char *version);
/** @brief 0x88：更新实时 WPM 手速表数据与 KVM 主机标签 */
void ui_screen_sub_on_typing_hud(uint16_t wpm, uint16_t peak_wpm, uint32_t strokes,
                                 uint8_t active_mode, uint8_t ble_slot, uint8_t flags,
                                 const char *kvm_label);
/** @brief Instrument 屏旋转切换 PC 负载三环 <-> WPM 实时手速表 */
void ui_screen_sub_instrument_on_encoder(int32_t delta);
/** @brief Version 屏旋转上下滚动 */
void ui_screen_sub_version_on_encoder(int32_t delta);
/** @brief Version 屏按下旋钮退出返回主菜单 */
void ui_screen_sub_version_on_press(void);
void ui_screen_sub_power_on_encoder(int32_t delta);
void ui_screen_sub_power_on_press(void);
void ui_screen_sub_instrument_smooth_start(void);
void ui_screen_sub_instrument_smooth_stop(void);
void ui_screen_sub_leave_instrument(void);
void ui_screen_sub_strain_cal_set_prompt(const char *text);
void ui_screen_sub_strain_cal_on_done(bool ok);
void ui_screen_sub_strain_cal_leave(void);
bool ui_screens_menu_cal_focused(void);
void ui_screens_menu_cal_suppress_auto_enter(void);
bool ui_screen_sub_handle_encoder(lv_obj_t *focused, int32_t delta);
void ui_screen_sub_hsv_flush(void);
void ui_screen_sub_hsv_on_press(void);
/** @return true 表示 release 已被 HSV 消费（如返回菜单），跳过 ui_nav_on_release */
bool ui_screen_sub_hsv_on_release(void);
void ui_screen_sub_hsv_exit_to_menu(void);
void ui_screen_sub_hsv_poll(void);
bool ui_screens_is_surface_dial(void);
bool ui_screens_is_custom_mode(void);
bool ui_screens_menu_nav_active(void);
void ui_screens_menu_on_encoder(int32_t delta);
void ui_screens_connection_on_encoder(int32_t delta);
void ui_screen_sub_led_on_encoder(int32_t delta);
void ui_screen_sub_audio_on_encoder(int32_t delta);
void ui_screen_sub_audio_on_press(void);
/** @brief 进入 Audio 屏时按 s_audio_muted 刷新 switch */
void ui_screen_sub_audio_enter(void);
void ui_screen_sub_standby_on_encoder(int32_t delta);
void ui_screen_sub_standby_feature_on_press(void);
uint8_t ui_screen_sub_get_led_focus(void);
uint8_t ui_screen_sub_get_standby_focus(void);
bool ui_screen_sub_is_audio_muted(void);
bool ui_screen_sub_is_wpm_view(void);
