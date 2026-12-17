#pragma once

#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化 C6(ESP-Hosted) + WiFi STA/AP + SNTP + mDNS，并启动发现广播 */
esp_err_t wifi_manager_start(void);

bool wifi_manager_connected(void);

/** STA 获取到的 IP，未连接返回 "0.0.0.0" */
const char *wifi_manager_ip(void);

/** AP 名称，例如 HubKeyboard-A1B2 */
const char *wifi_manager_ap_ssid(void);

/** STA 信号强度 dBm，未连接返回 0 */
int wifi_manager_rssi(void);

/** 保存新的 WiFi 账号并重连（会写入 NVS） */
esp_err_t wifi_manager_set_credentials(const char *ssid, const char *pass);

#ifdef __cplusplus
}
#endif
