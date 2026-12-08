#pragma once
#include <stdint.h>
#include "esp_err.h"

/* 扫描定时器：GPTimer 驱动，支持运行时动态调整扫描周期。 */
void keyboard_timer_wait_scan(uint32_t timeout_ms);
void keyboard_timer_wake_scan(void);
esp_err_t app_timer_init_us(uint64_t alarm_us);
esp_err_t app_timer_set_period_us(uint64_t alarm_us);
esp_err_t app_timer_start(void);
esp_err_t app_timer_stop(void);
esp_err_t app_timer_deinit(void);
