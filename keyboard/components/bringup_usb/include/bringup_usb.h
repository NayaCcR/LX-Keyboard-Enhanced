#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lx_protocol.h"

void bringup_usb_set_handler(lx_packet_callback_t handler, void *arg);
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
bool bringup_usb_cdc_active(void);
const uint8_t *bringup_hid_descriptor(uint16_t *length);
