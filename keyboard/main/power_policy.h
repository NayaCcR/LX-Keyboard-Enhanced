#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lx_protocol.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* 空闲秒数；0 表示该动作关闭（从不熄灯 / 从不伪关机待机 / 从不自动真关机）。 */
typedef struct {
    uint32_t lights_off_s;
    uint32_t standby_s;
    uint32_t shutdown_s;
    uint8_t low_battery_percent;
} power_settings_t;

esp_err_t power_settings_get(power_settings_t *out);
esp_err_t power_settings_set(const power_settings_t *value);
void power_settings_receive(const lx_packet_t *packet);
void power_policy_init(uint8_t mode,esp_err_t (*shutdown_request)(void));
void power_policy_set_mode(uint8_t mode);
void power_policy_set_wake_task(TaskHandle_t task);
void power_policy_activity(void);
void power_policy_mouse(bool held,bool moved);
/* Raw SW71 / scan bit 69, active low; boot-low waits for a stable release. */
void power_policy_button(bool down);
/* Called by the existing low-priority controls task. */
void power_policy_tick(void);
bool power_policy_dark(void);
bool power_policy_standby(void);
bool power_policy_shutting_down(void);
bool power_policy_commit_shutdown(void);
void power_policy_request_shutdown(void);
void power_policy_stats(void);
void power_policy_lights_test(void);
void power_policy_standby_test(void);
unsigned power_policy_selftest(void);
