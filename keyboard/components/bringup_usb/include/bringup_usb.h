#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lx_protocol.h"

typedef void (*bringup_usb_raw_hid_cb_t)(const uint8_t *data, uint16_t length);

void bringup_usb_set_handler(lx_packet_callback_t handler, void *arg);
void bringup_usb_set_raw_hid_handler(bringup_usb_raw_hid_cb_t cb);
void bringup_usb_on_raw_hid_rx(const uint8_t *data, uint16_t length);
bool bringup_usb_raw_hid_send(const uint8_t data[32]);
bool bringup_usb_raw_hid_supported(void);
bool bringup_usb_packet(uint8_t type, uint32_t sequence, const void *payload, uint16_t length);
bool bringup_usb_packet_v3(uint8_t type, uint32_t sequence, uint32_t session,
                           const void *payload, uint16_t length);
esp_err_t bringup_usb_start(bool receiver);
esp_err_t bringup_usb_start_ex(bool receiver, bool cdc_only);
esp_err_t bringup_usb_stop(void);
void bringup_usb_connect(void);
void bringup_usb_disconnect(void);
bool bringup_usb_mounted(void);
bool bringup_usb_suspended(void);
bool bringup_usb_hid_enabled(void);
void bringup_usb_set_hid_enabled(bool enabled);
bool bringup_usb_cdc_active(void);
const uint8_t *bringup_hid_descriptor(uint16_t *length);
