#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "esp_err.h"
#include "input_core.h"
#include "hid_mouse.h"

/* 星闪 SLE 无线传输（魔改）：通过 I2C(0x08) 把 HID 报告转发给星闪芯片。 */
esp_err_t sle_keys_start(void);
void sle_keys_submit(const lx_key_report_t *report,uint32_t sequence,int64_t event_us);
void sle_consumer_submit(uint16_t usage);
void sle_mouse_submit(const lx_mouse_sample_t *sample);
bool sle_keys_text_room(bool *pending);
void sle_keys_cancel_pending(void);
bool sle_keys_active(void);
void sle_keys_shutdown(void);
