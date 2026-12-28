#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#define LX_OTA_MAX_CHUNK 224u

typedef enum {
    LX_OTA_STATE_IDLE      = 0,
    LX_OTA_STATE_RECEIVING = 1,
    LX_OTA_STATE_VERIFYING = 2,
    LX_OTA_STATE_REBOOTING = 3,
} lx_ota_state_t;

typedef struct {
    bool supported;       /* true if next OTA partition exists (e.g. ota_1 on 16MB table) */
    uint8_t running_slot; /* 0 = ota_0/factory, 1 = ota_1 */
    uint8_t state;        /* lx_ota_state_t */
    uint32_t part_size;
    uint32_t total_size;
    uint32_t received;
    char next_label[17];
    char last_error[64];
} lx_ota_status_t;

void ota_mgr_get_status(lx_ota_status_t *out);
esp_err_t ota_mgr_begin(uint32_t total_size, const uint8_t expected_sha256[32], bool has_sha256);
esp_err_t ota_mgr_write(uint32_t offset, const uint8_t *data, size_t len);
esp_err_t ota_mgr_finish_and_reboot(void);
void ota_mgr_abort(const char *reason);

/* LX v3 0x6C (OTA_CTRL) -> 0x6D (OTA_REPLY) handler */
size_t ota_mgr_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap);
