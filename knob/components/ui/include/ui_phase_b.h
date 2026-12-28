#pragma once

/**
 * @file ui_phase_b.h
 * @brief Phase B 旋钮圆屏扩展模块：
 *  1. FOC 物理番茄钟 (UI_SCR_POMODORO)
 *  2. SNTP 网络时钟与双电量桌面屏保 (UI_SCR_CLOCK)
 *  3. 全局物理通知中心弹卡 (0x89, 支持离座无线)
 *  4. 顶部离座无线角标 + 旋钮自身电量微状态栏 + 离座 30s 降暗遮罩
 */

#include <stdbool.h>
#include <stdint.h>

#include "lvgl.h"

#ifdef __cplusplus
extern "C" {
#endif

/** @brief 创建番茄钟、时钟屏保、通知中心覆盖层与顶栏电量/RF 微胶囊（在 display_lock 下调用） */
void ui_phase_b_init(void);

/** @brief 隐藏番茄钟与时钟面板（切屏时由 ui_screens_hide_all 调用） */
void ui_phase_b_hide_screens(void);

/** @brief 返回 UI_SCR_POMODORO / UI_SCR_CLOCK 面板句柄 */
lv_obj_t *ui_phase_b_get_panel(uint8_t screen_id);

/** @brief 进入番茄钟或时钟屏时配置棘轮与刷新 */
void ui_phase_b_enter_pomodoro(void);
void ui_phase_b_enter_clock(void);

/** @brief 编码器旋转与按压分发 */
void ui_phase_b_pomodoro_on_encoder(int32_t delta);
void ui_phase_b_pomodoro_on_press(void);
void ui_phase_b_clock_on_encoder(int32_t delta);
void ui_phase_b_clock_on_press(void);

/** @brief 上位机远程控制番茄钟 (op=11: a0=0 stop/reset, 1 start, 2 pause, 3 set_min; a1=minutes) */
void ui_phase_b_pomodoro_remote(uint8_t cmd, uint8_t minutes);

/** @brief 0x89：弹出物理通知卡片（线程安全，内部持锁并触发触觉） */
void ui_phase_b_show_notify(uint8_t icon_id, uint8_t r, uint8_t g, uint8_t b,
                            uint8_t pulse_lvl, uint8_t dur_s,
                            const char *title, const char *body);

/** @brief 消除当前通知卡片；返回 true 表示消费了按压事件 */
bool ui_phase_b_dismiss_notify(void);
bool ui_phase_b_notify_active(void);

/** @brief 0x8A：同步键盘 SNTP 网络时间、键盘电量与今日敲击数 */
void ui_phase_b_on_clock_sync(uint32_t epoch, int16_t tz_min,
                              uint8_t kb_batt_pct, uint8_t kb_charging,
                              uint32_t strokes);

/** @brief 离座 30s 降暗遮罩控制 */
void ui_phase_b_set_dim(bool dim);
bool ui_phase_b_is_dim(void);

/** @brief 导出镜像遥测字段：番茄钟状态(0 idle/1 run/2 pause/3 done)、剩余秒数、时钟视图与目标分钟 */
uint8_t ui_phase_b_pomo_minutes(void);
uint8_t ui_phase_b_pomo_state(void);
uint16_t ui_phase_b_pomo_rem_sec(void);
bool ui_phase_b_pomo_running(void);
uint8_t ui_phase_b_clock_view(void);

#ifdef __cplusplus
}
#endif
