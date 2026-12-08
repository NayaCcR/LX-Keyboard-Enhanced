#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "driver/i2c_master.h"
#include "esp_err.h"

/* SW6224 电源管理芯片驱动（V1 魔改硬件）。
 * 通过 board_init() 传入已创建好的 I2C 总线句柄，与 INA219 共用 s_power_bus。 */

#define SW6224_ADDR 0x3C

typedef enum {
    SW6224_ADC_V_BAT = 0,
    SW6224_ADC_V_OUT,
    SW6224_ADC_T_CHIP,
    SW6224_ADC_T_BAT,
    SW6224_ADC_I_IN,
    SW6224_ADC_I_OUT,
} sw6224_adc_t;

esp_err_t bsp_sw6224_init(i2c_master_bus_handle_t bus);
esp_err_t bsp_sw6224_read_power(uint16_t *mv, int16_t *ma);
uint8_t bsp_sw6224_percent(void);
bool bsp_sw6224_is_charging(void);
bool bsp_sw6224_vbus_present(void);
void bsp_sw6224_power_off(void);
