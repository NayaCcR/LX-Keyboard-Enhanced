#pragma once

#include <stdbool.h>
#include "esp_err.h"
#include "driver/i2c_master.h"

#ifdef __cplusplus
extern "C" {
#endif

/** 初始化板级公共资源：I2C0/I2C1、音频电源等（电源锁存需在调用前完成） */
esp_err_t board_init(void);

/** 共享 I2C0：触摸 / 充电管理 / NFC */
i2c_master_bus_handle_t board_i2c0_bus(void);

/** I2C1：音频 ES8311 / ES7210 */
i2c_master_bus_handle_t board_i2c1_bus(void);

/** 音频 3V3 与 PA 电源使能 */
void board_audio_power(bool on);

#ifdef __cplusplus
}
#endif
