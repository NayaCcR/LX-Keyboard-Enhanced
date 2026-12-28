#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    DIAG_LVL_INFO = 0,
    DIAG_LVL_WARN = 1,
    DIAG_LVL_ERR  = 2,
} diag_log_level_t;

typedef enum {
    DIAG_CAT_SYS  = 0,
    DIAG_CAT_MODE = 1,
    DIAG_CAT_USB  = 2,
    DIAG_CAT_BLE  = 3,
    DIAG_CAT_WIFI = 4,
    DIAG_CAT_PWR  = 5,
    DIAG_CAT_KNOB = 6,
    DIAG_CAT_VIA  = 7,
} diag_log_cat_t;

void diag_log_init(void);
void diag_log_add(diag_log_level_t level, diag_log_cat_t cat, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
void diag_log_record_battery(bool valid, uint16_t mv, uint8_t percent, bool charging, bool estimated);
void diag_log_clear(void);
void diag_log_print_cli(void);

/* LX v3 0x56 DIAG_LOG_GET handler: encodes reply payload (starts with status byte). */
size_t diag_log_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap);
