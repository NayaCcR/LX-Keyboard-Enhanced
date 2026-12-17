#pragma once

#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 启动 HTTP 配置页 + REST API + WebSocket */
esp_err_t web_server_start(void);

/** 向所有上位机广播一个事件：{"type":type,"data":payload} */
void web_server_broadcast_event(const char *type, const char *payload);

/** 媒体控制（prev/play/next/volup/voldown/stop） */
void web_server_send_media(const char *action);

/** 无线模式下把按键发给上位机注入 */
void web_server_send_key(uint8_t mod, uint8_t key);

#ifdef __cplusplus
}
#endif
