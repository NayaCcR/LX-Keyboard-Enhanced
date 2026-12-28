#pragma once

/**
 * @file host_link.h
 * @brief 上位机 UART 链路协议与 API
 *
 * 帧格式：SOF(2) + VER(1) + TYPE(1) + LEN(1) + PAYLOAD + CRC8
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"
#include "knob_events.h"

#ifdef __cplusplus
extern "C" {
#endif

#define HOST_LINK_SOF0 0x4C
#define HOST_LINK_SOF1 0x58
#define HOST_LINK_VERSION 0x01

/** 主机 ↔ 设备 消息类型（完整定义见 docs/host_link/proto.md） */
typedef enum {
    /* device → host（旋钮 UI / 自定义快捷键操作 / 实时轴角遥测） */
    HOST_MSG_REMOTE_LINK = 0x10,
    HOST_MSG_KNOB_INPUT = 0x12,    /**< 自定义模式编码器步进 / 短按 / 模式状态上报 */
    HOST_MSG_KNOB_TELEMETRY = 0x13,/**< 实时 AS5047 0.1° 轴角、档位、应变片与圆屏镜像遥测（18B） */
    HOST_MSG_POMO_DONE = 0x14,     /**< 番茄钟倒计时结束通知键盘闪柔和提示波 */
    HOST_MSG_REMOTE_LED_COLOR = 0x20,
    HOST_MSG_REMOTE_LED_MODE = 0x21,
    HOST_MSG_REMOTE_AUDIO = 0x30,
    HOST_MSG_DEVICE_STATUS = 0x40, /**< 预留，未实现 */
    /* host → device（键盘/PC 下发） */
    HOST_MSG_HOST_STATS = 0x80,    /**< PC/工具：CPU/GPU/RAM % */
    HOST_MSG_HEARTBEAT = 0x81,     /**< 预留，RX 未解析 */
    HOST_MSG_POWER_STATS = 0x82,   /**< 键盘 INA219 母线 mV + 电流 mA */
    HOST_MSG_POWER_PREVIEW = 0x83, /**< 键盘右键预览 Power 屏 */
    HOST_MSG_AUDIO_STATUS = 0x84,  /**< 键盘静音状态 sound_on（仅同步 UI） */
    HOST_MSG_KNOB_CFG = 0x85,      /**< 自定义旋钮模式开关、FOC 阻尼档与预设标题 */
    HOST_MSG_KNOB_MOTOR = 0x86,    /**< 上位机远程驱动 FOC 电机旋转 / 触觉脉冲 / 虚拟按压 */
    HOST_MSG_KEYBOARD_FW = 0x87,   /**< 键盘硬件版本与固件版本号字符串同步 */
    HOST_MSG_TYPING_HUD = 0x88,    /**< 键盘实时 WPM 手速与 KVM 目标主机 HUD */
    HOST_MSG_NOTIFY_CARD = 0x89,   /**< 键盘 WS/MQTT 物理通知中心圆屏弹卡 */
    HOST_MSG_CLOCK_SYNC = 0x8A,    /**< 键盘 SNTP 网络时钟 + 双电量 + 今日敲击数 */
} host_msg_type_t;

/** 0x13 KNOB_TELEMETRY byte[1] 状态位：bit0=物理按压，bit6=单线半双工RX在线，bit7=双线RX44在线 */
#define HOST_LINK_TELEM_PRESSED_MASK   0x01u
#define HOST_LINK_TELEM_HDX_RX_OK      0x40u
#define HOST_LINK_TELEM_DIRECT_RX_OK   0x80u

/** @brief 初始化 UART 并启动 RX 解析任务（支持 RX44 断线时自动回退至 TX43 单线半双工） */
esp_err_t host_link_init(void);
/** @brief 原生双线 RX (GPIO44) 近期是否收到过有效协议帧 */
bool host_link_is_direct_rx_alive(void);
/** @brief 近期是否收到过上位机远程电机/应变片控制指令（用于提速单线轮询率） */
bool host_link_is_remote_motor_active(void);
/** @brief 蓝牙 Surface Dial 模式激活时切换 Wi-Fi 省电共存策略，退出时恢复低延迟接收 */
void host_link_set_ble_coex_mode(bool ble_active);
/** @brief 主动确保 2.4GHz 双向 ESP-NOW 无线桥已就绪（供离座自定义快捷键使用） */
void host_link_ensure_rf_bridge(void);
/** @brief 将 UI remote_cmd_t 映射为协议帧发送 */
esp_err_t host_link_send_remote_cmd(remote_cmd_t cmd, uint8_t arg0, uint8_t arg1, uint8_t arg2);
/** @brief 发送任意类型协议帧 */
esp_err_t host_link_send_frame(host_msg_type_t type, const uint8_t *payload, uint8_t len);
/** @brief 上报自定义旋钮模式输入事件 (1=旋转, 2=短按, 3=模式进出) */
esp_err_t host_link_send_knob_input(uint8_t kind, int8_t delta, uint8_t held);
/** @brief 上报番茄钟完成事件 (0x14) 触发键盘柔和提示光波 */
esp_err_t host_link_send_pomo_done(uint8_t minutes, uint8_t kind);
/** @brief 上报旋钮实时 0.1° 轴角、应变片与圆屏镜像遥测（18 字节，前 11 字节向下兼容） */
esp_err_t host_link_send_knob_telemetry(uint8_t mode,
                                        uint8_t pressed,
                                        int16_t angle_decideg,
                                        int16_t position,
                                        uint8_t strain_press_pct,
                                        uint8_t strain_debounce_ms,
                                        uint8_t strain_live_load_pct,
                                        uint16_t strain_span_div16,
                                        uint8_t screen_id,
                                        uint8_t focus_idx,
                                        uint8_t sub_value,
                                        uint8_t knob_batt_pct,
                                        uint8_t ui_flags,
                                        uint16_t pomo_rem_sec);

#ifdef __cplusplus
}
#endif
