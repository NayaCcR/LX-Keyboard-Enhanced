#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_core.h"
#include "hid_mouse.h"
#include "lx_protocol.h"

typedef struct {
    bool bonded;
    uint8_t peer_addr_type;
    uint8_t peer_addr[6];
} ble_v3_slot_info_t;

typedef struct {
    bool ble_running;
    bool connected;
    bool encrypted;
    bool advertising;
    bool pairing_open;
    bool bas_subscribed;
    bool mgmt_subscribed;
    uint8_t active_slot;
    uint8_t bond_count;
    int8_t rssi;
    uint8_t power_mode;
    uint8_t current_tx_dbm;
    char name[LX_V3_BLE_NAME_MAX + 1];
    ble_v3_slot_info_t slots[LX_V3_BLE_SLOT_COUNT];
} ble_v3_status_t;

void ble_keys_config_init(void);
esp_err_t ble_keys_start(void);
esp_err_t ble_keys_set_active(bool active);
void ble_keys_submit(const lx_key_report_t *report, uint32_t sequence, int64_t event_us);
bool ble_keys_text_room(bool *pending);
void ble_keys_cancel_pending(void);
void ble_consumer_submit(uint16_t usage);
void ble_mouse_submit(const lx_mouse_sample_t *sample);
void ble_keys_power(bool high);
void ble_keys_shutdown(void);
void ble_keys_power_tick(void);
void ble_keys_sleep(bool enabled);
void ble_keys_standby(bool enabled);
void ble_keys_notify_battery(uint8_t percent);
void ble_keys_v3_status(ble_v3_status_t *out);
lx_v3_status_t ble_keys_v3_action(uint8_t op, const uint8_t *args, size_t arg_len,
                                  uint8_t *out_active_slot, uint8_t *out_bond_count);
void ble_keys_v3_apply_pending(void);
bool ble_keys_v3_send(uint8_t type, uint32_t sequence, uint32_t session,
                      const void *payload, uint16_t length);
unsigned ble_keys_policy_selftest(void);
void ble_keys_stats(void);
void ble_keys_trace_clear(void);
void ble_keys_trace_print(void);
