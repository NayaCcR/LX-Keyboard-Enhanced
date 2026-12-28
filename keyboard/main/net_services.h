#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "lx_v3.h"

#define NET_SVC_FLAG_WEB_EN      (1u << 0)
#define NET_SVC_FLAG_MQTT_EN     (1u << 1)
#define NET_SVC_FLAG_HA_DISC     (1u << 2)
#define NET_SVC_FLAG_KNOB_HAPTIC (1u << 3)

#define NET_SVC_MDNS_HOST "lx-keyboard.local"
#define NET_SVC_UDP_STREAM_PORT 39572u

typedef struct {
    void (*get_status)(lx_v3_runtime_status_t *out);
    esp_err_t (*request_mode)(uint8_t mode);
    esp_err_t (*request_ble_slot)(uint8_t slot);
} net_services_hooks_t;

esp_err_t net_services_init(const net_services_hooks_t *hooks);
void net_services_stop(void);
bool net_services_web_running(void);
bool net_services_mqtt_connected(void);
bool net_services_storage_ready(void);
bool net_services_coredump_present(void);
uint16_t net_services_http_port(void);
void net_services_print(void);
void net_services_publish_knob_mqtt(uint8_t channel, uint8_t action);

/* LX v3 0x66 (WIFI_GET) / 0x67 (WIFI_SET) -> 0x68 (WIFI_REPLY) */
size_t net_services_handle_wifi_v3(bool is_set, const uint8_t *req, size_t req_len,
                                   uint8_t *out, size_t out_cap);

/* LX v3 0x69 (NOTIFY_CFG_GET) / 0x6A (NOTIFY_CFG_SET) -> 0x6B (NOTIFY_CFG_REPLY) */
size_t net_services_handle_notify_v3(bool is_set, const uint8_t *req, size_t req_len,
                                     uint8_t *out, size_t out_cap);
