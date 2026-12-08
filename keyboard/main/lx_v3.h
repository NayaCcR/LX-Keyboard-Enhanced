#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "lx_protocol.h"

typedef enum {
    LX_V3_ROUTE_USB = 1,
    LX_V3_ROUTE_BLE = 2,
} lx_v3_route_t;

typedef struct {
    uint8_t active_input;
    uint8_t saved_input;
    uint8_t active_usb_policy;
    uint8_t saved_usb_policy;
    uint8_t usb_role; /* 0 = device, 1 = host */
    bool switching;
} lx_v3_runtime_status_t;

typedef struct {
    lx_v3_status_t status;
    uint8_t target_input;
    uint8_t target_usb_policy;
    uint8_t active_input;
    uint8_t active_usb_policy;
} lx_v3_mode_result_t;

typedef void (*lx_v3_status_fn_t)(lx_v3_runtime_status_t *out);
typedef lx_v3_mode_result_t (*lx_v3_mode_set_fn_t)(uint8_t input_transport, uint8_t usb_policy);

void lx_v3_set_handlers(lx_v3_status_fn_t get_status, lx_v3_mode_set_fn_t set_mode);
esp_err_t lx_v3_start(void);
void lx_v3_receive(lx_v3_route_t route, const lx_packet_t *packet);

/* Pure combination validator shared by runtime and self-tests. */
lx_v3_status_t lx_v3_resolve_mode_policy(uint8_t cur_input, uint8_t cur_policy,
                                         uint8_t req_input, uint8_t req_policy,
                                         bool sle_supported,
                                         uint8_t *out_input, uint8_t *out_policy);

unsigned lx_v3_selftest(void);
