#pragma once

/**
 * @file input_strain.h
 * @brief 应变片按压检测与校准流程 API
 */

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t input_strain_init(void);
esp_err_t input_strain_start(void);

/** @brief NVS 中已有当前 build 的按压/释放阈值 */
bool input_strain_is_calibrated(void);

/** @brief 注册校准文案与完成回调（由 app 接到 UI） */
void input_strain_cal_set_ui_hooks(void (*on_prompt)(const char *text), void (*on_done)(bool ok));
/** @brief 进入「旋转启动」等待态，关制动并显示提示 */
void input_strain_cal_prepare(void);
void input_strain_cal_start(void);
void input_strain_cal_cancel(void);
bool input_strain_cal_active(void);
/** @brief 是否在等待旋转或已调度 Starting */
bool input_strain_cal_armed(void);

/** @brief 运行时长按阈值（轮询周期 HX711_POLL_MS=20ms） */
void input_strain_set_long_press_ms(uint32_t ms);
/** @brief 模式切换后清零长按计数 */
void input_strain_reset_long_press_progress(void);

/**
 * @brief 读取当前应变片灵敏度配置与实时按压负载
 * @param press_pct      按压触发阈值百分比（15..160，相对于校准跨度 |pressed-released|；100=校准力度，125=原版默认重按）
 * @param debounce_ms    按下确认防抖时长（40..240 ms）
 * @param live_load_pct  当前手指实时按压负载百分比（0..250；>= press_pct 时触发按下）
 * @param span_div16     校准原始跨度 |pressed-released| / 16（0..65535，供上位机展示量程健康度）
 */
void input_strain_get_tuning(uint8_t *press_pct,
                             uint8_t *debounce_ms,
                             uint8_t *live_load_pct,
                             uint16_t *span_div16);

/** @brief 修改按压触发阈值百分比（15..160）与防抖时长（40..240 ms），可选持久化写入 NVS */
esp_err_t input_strain_set_tuning(uint8_t press_pct, uint8_t debounce_ms, bool save_nvs);

/** @brief 空载去皮归零：在保持校准跨度 span 不变的前提下将当前滤波读数对齐为新的松开零点，消除温漂 */
esp_err_t input_strain_tare_zero(bool save_nvs);

#ifdef __cplusplus
}
#endif
