#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define LX_HEATMAP_KEY_COUNT 80u

void typing_stats_init(void);
void typing_stats_note_key(uint8_t led_idx);
void typing_stats_reset(void);
void typing_stats_get_live(uint16_t *wpm, uint16_t *peak_wpm, uint32_t *total_strokes, bool *typing_now);

/* LX v3 0x58 TYPING_STATS_GET handler: encodes reply payload (starts with status byte). */
size_t typing_stats_handle_v3(const uint8_t *req, size_t req_len,
                              uint8_t active_mode, uint8_t ble_slot, uint8_t flags,
                              uint8_t *out, size_t out_cap);
