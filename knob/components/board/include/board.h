#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief 旋钮内置锂电离座供电保持策略（控制 GPIO45 电源自锁）
 */
typedef enum {
    /** 默认：日常随主键盘断电即关；进入「拨盘 (Surface Dial)」自动锁电离座可用（离座静置 10m 自动关） */
    BOARD_PWR_HOLD_DIAL_ONLY = 0,
    /** 常开保持：键盘关机或拔离键盘后任意界面均可继续使用，离座静置满 10 分钟自动断电关机 */
    BOARD_PWR_HOLD_IDLE_10M = 1,
    /** 严格跟随键盘：全程不锁内置电池，主键盘断电或离座立即关机 */
    BOARD_PWR_HOLD_FOLLOW_KB = 2,
    /** 拨盘 + 无线自定义：进入 Surface Dial 或自定义快捷键模式均自动锁电离座可用（离座静置 10m 自动关） */
    BOARD_PWR_HOLD_DIAL_AND_CUSTOM = 3,
    BOARD_PWR_HOLD_MODE_COUNT = 4,
} board_power_hold_mode_t;

/** @brief 初始化板级 GPIO 与离座供电保持策略（从 NVS 读取，默认仅拨盘保持） */
esp_err_t board_init(void);

/** @brief 直接控制底层供电自锁脚 GPIO45 */
void board_set_rf_enable(bool enable);

/** @brief 获取/设置离座供电保持策略（save_nvs=true 时持久化至旋钮 NVS） */
board_power_hold_mode_t board_power_get_hold_mode(void);
void board_power_set_hold_mode(board_power_hold_mode_t mode, bool save_nvs);

/** @brief 更新拨盘/自定义无线模式状态、低电量保护状态、用户交互活跃时间与主键盘心跳时间 */
void board_power_set_dial_active(bool dial_active);
void board_power_set_custom_active(bool custom_active);
void board_power_set_battery_low(bool battery_low);
void board_power_note_activity(void);
void board_power_note_kb_alive(void);
void board_power_refresh_latch(void);
/** @brief 是否处于离座独立供电（>3s 未收到键盘心跳）及距上次交互的空闲毫秒数 */
bool board_power_is_standalone(void);
uint32_t board_power_idle_ms(void);

#ifdef __cplusplus
}
#endif
