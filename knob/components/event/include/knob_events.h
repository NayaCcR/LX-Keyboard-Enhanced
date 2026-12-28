#pragma once

/**
 * @file knob_events.h
 * @brief 旋钮事件类型、应用模式与事件载荷定义
 *
 * 各子系统通过 event_bus 传递 knob_event_t；app 层统一分发到 UI、haptics、BLE 等。
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 旋钮/系统事件类型 */
typedef enum {
    KNOB_EVT_ROTATION = 0,      /**< 编码器档位变化，data.rotation.delta_steps */
    KNOB_EVT_PRESS,             /**< 应变片按下边沿 */
    KNOB_EVT_RELEASE,           /**< 应变片释放边沿 */
    KNOB_EVT_LONG_PRESS,        /**< 长按 */
    KNOB_EVT_MODE_ENTER,        /**< 进入子模式，data.mode_change.mode */
    KNOB_EVT_MODE_EXIT,         /**< 返回主菜单（无载荷，由 app 处理） */
    KNOB_EVT_HOST_STATS,        /**< host→device 0x80：CPU/GPU/RAM % → 仪表三环 */
    KNOB_EVT_KEYBOARD_POWER,    /**< host→device 0x82：键盘母线 mV + 电流 mA → Power 屏 */
    KNOB_EVT_KEYBOARD_AUDIO,    /**< host→device 0x84：键盘 sound_on，仅刷新 Audio switch */
    KNOB_EVT_POWER_PREVIEW,     /**< host→device 0x83：键盘右键临时切 Power 屏 */
    KNOB_EVT_BLE_CONNECTED,
    KNOB_EVT_BLE_DISCONNECTED,
    KNOB_EVT_REMOTE_CMD,        /**< UI 远程控制命令转发给 host_link */
    KNOB_EVT_BATTERY_LOW,       /**< 低电量：关制动、显示低电 UI */
    KNOB_EVT_BATTERY_OK,
    KNOB_EVT_CUSTOM_CFG,        /**< host→device 0x85：自定义按键模式配置同步 */
    KNOB_EVT_REMOTE_MOTOR,      /**< host→device 0x86：上位机驱动 FOC 电机旋转/脉冲/按键 */
    KNOB_EVT_KEYBOARD_FW,       /**< host→device 0x87：键盘硬件类型与固件版本号同步 */
    KNOB_EVT_TYPING_HUD,        /**< host→device 0x88：实时 WPM 手速表与 KVM 目标主机 HUD */
    KNOB_EVT_NOTIFY_CARD,       /**< host→device 0x89：物理通知中心圆屏弹卡 + 触觉震动 */
    KNOB_EVT_CLOCK_SYNC,        /**< host→device 0x8A：SNTP 网络时钟 + 双电量 + 今日敲击数 */
} knob_event_type_t;

/** 应用 UI/触觉 模式（与菜单项、子屏对应） */
typedef enum {
    APP_MODE_MENU = 0,
    APP_MODE_CONNECTION,
    APP_MODE_LED,
    APP_MODE_LED_COLOR,
    APP_MODE_AUDIO,
    APP_MODE_STANDBY,
    APP_MODE_INSTRUMENT,
    APP_MODE_ASTRONAUT,
    APP_MODE_SURFACE_DIAL,
    APP_MODE_CUSTOM,            /**< 经键盘转发的自定义快捷键/滚轮/宏旋钮模式 */
} app_mode_t;

/** 经 UART 发给键盘的远程命令（映射为 HOST_MSG_*，见 proto.md） */
typedef enum {
    REMOTE_LINK_USB = 0,
    REMOTE_LINK_BLE,
    REMOTE_LINK_WIFI,
    REMOTE_LINK_ESPNOW,
    REMOTE_LED_HSV,
    REMOTE_LED_BREATH,
    REMOTE_LED_RHYTHM,
    REMOTE_AUDIO_MUTE,
    REMOTE_AUDIO_UNMUTE,
    REMOTE_LED_HSV_COMMIT,      /**< HSV 停旋后写 NVS */
    REMOTE_LINK_SLE,            /**< 切换星闪 SLE（mode=4） */
    REMOTE_LINK_BLE_SLOT,       /**< 直切蓝牙槽位 arg0=0..2（0x10 [1, 0x80|slot, 0]） */
    REMOTE_LED_MODE_EX,         /**< 全量灯效切换 arg0=0..18（0x21 [0x10, mode, 0]） */
} remote_cmd_t;

/** 统一事件结构：type + 按类型解释的 data 联合体 */
typedef struct {
    knob_event_type_t type;
    union {
        struct {
            int32_t delta_steps;
        } rotation;
        struct {
            app_mode_t mode;
        } mode_change;
        struct {
            uint8_t cpu_pct;
            uint8_t gpu_pct;
            uint8_t ram_pct;
        } host_stats;
        struct {
            uint16_t bus_mv;
            int16_t current_ma;
        } keyboard_power;
        struct {
            bool sound_on;
        } keyboard_audio;
        struct {
            bool pressed;
        } power_preview;
        struct {
            remote_cmd_t cmd;
            uint8_t arg0;
            uint8_t arg1;
            uint8_t arg2;
        } remote;
        struct {
            bool active;
            uint8_t haptic_profile;
            uint8_t preset_idx;
            char label[16];
        } custom_cfg;
        struct {
            uint8_t op;
            uint8_t a0;
            uint8_t a1;
            uint8_t a2;
        } remote_motor;
        struct {
            uint8_t hw_version;
            char version[32];
        } keyboard_fw;
        struct {
            uint16_t wpm;
            uint16_t peak_wpm;
            uint32_t strokes;
            uint8_t active_mode;
            uint8_t ble_slot;
            uint8_t flags;
            char kvm_label[16];
        } typing_hud;
        struct {
            uint8_t icon_id;
            uint8_t r;
            uint8_t g;
            uint8_t b;
            uint8_t pulse_lvl;
            uint8_t flags;
            uint8_t dur_s;
            char title[20];
            char body[26];
        } notify_card;
        struct {
            uint32_t epoch;
            int16_t tz_min;
            uint8_t kb_batt_pct;
            uint8_t kb_charging;
            uint32_t strokes;
        } clock_sync;
    } data;
} knob_event_t;

#ifdef __cplusplus
}
#endif
