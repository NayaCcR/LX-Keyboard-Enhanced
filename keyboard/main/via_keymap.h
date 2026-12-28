#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_core.h"

#define LX_VIA_LAYERS 4u
#define LX_VIA_ROWS   6u
#define LX_VIA_COLS   16u
#define LX_VIA_MACRO_COUNT 16u
#define LX_VIA_MACRO_BUF_SIZE 512u

void via_keymap_init(bool v1_top_row);
void via_keymap_on_raw_hid(const uint8_t *data, uint16_t length);
void via_keymap_note_matrix(const uint8_t stable[LX_SCAN_BYTES], bool v1_top_row);
void via_keymap_flush_nvs(void);

/* Registered into lx_input_set_remap(); resolves dynamic 4-layer VIA keycode for a scan bit. */
uint16_t via_keymap_lookup(uint8_t raw_bit, bool fn_held, void *arg);

/* Copy macro string (0..15) into dst (NUL-terminated) for playback; returns length (0 if empty). */
size_t via_keymap_get_macro_text(uint8_t macro_id, char *dst, size_t dst_cap);

/* Reset dynamic keymap (and optionally all 16 macros) to defaults and persist to NVS immediately. */
esp_err_t via_keymap_reset_defaults(bool reset_macros);

/* Handle LX v3 0x5E (KEYMAP_OP) request and encode 0x5F (KEYMAP_REPLY) payload. */
size_t via_keymap_handle_v3(const uint8_t *req, size_t req_len, uint8_t *out, size_t out_cap);
