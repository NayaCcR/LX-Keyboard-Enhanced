#include <string.h>
#include "bsp_sw6224.h"
#include "sw6224_register.h"
#include "esp_log.h"

static const char *TAG = "sw6224";
static i2c_master_dev_handle_t s_dev;
static bool s_inited;

static esp_err_t sw6224_write_regs(uint8_t reg, const uint8_t *data, size_t len)
{
    uint8_t buf[len + 1];
    buf[0] = reg;
    memcpy(buf + 1, data, len);
    return i2c_master_transmit(s_dev, buf, len + 1, -1);
}

static esp_err_t sw6224_read_regs(uint8_t reg, uint8_t *data, size_t len)
{
    esp_err_t ret = i2c_master_transmit(s_dev, &reg, 1, -1);
    if (ret != ESP_OK) {
        return ret;
    }
    return i2c_master_receive(s_dev, data, len, -1);
}

static uint8_t sw6224_read_reg8(uint8_t reg)
{
    uint8_t data = 0;
    if (sw6224_read_regs(reg, &data, 1) != ESP_OK) {
        data = 0;
    }
    return data;
}

/* 读取 12-bit ADC（0x13 高 8 位 + 0x14 低 4 位）。 */
static uint16_t sw6224_read_adc(sw6224_adc_t type)
{
    uint8_t type_byte = (uint8_t)type;
    if (sw6224_write_regs(SW6224_REG_ADC_CONFIG, &type_byte, 1) != ESP_OK) {
        return 0;
    }
    uint8_t hi = sw6224_read_reg8(SW6224_REG_ADC_DATA_HIGH);
    uint8_t lo = sw6224_read_reg8(SW6224_REG_ADC_DATA_LOW);
    return (uint16_t)(((hi & 0xFF) << 4) | (lo & 0x0F));
}

esp_err_t bsp_sw6224_init(i2c_master_bus_handle_t bus)
{
    if (s_inited) {
        return ESP_OK;
    }
    i2c_device_config_t cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = SW6224_ADDR,
        .scl_speed_hz = 100000,
    };
    esp_err_t ret = i2c_master_bus_add_device(bus, &cfg, &s_dev);
    if (ret != ESP_OK) {
        return ret;
    }

    uint8_t data = sw6224_read_reg8(SW6224_REG_CHIP_VERSION);
    ESP_LOGI(TAG, "version=0x%02X", data);

    /* 关闭 A 口快充，避免误触 QC 协议。 */
    data = 0x80;
    sw6224_write_regs(SW6224_REG_QC_CONFIG1, &data, 1);

    /* 配置充电功率（电池最低电压 2.7V）。 */
    data = 0x20;
    sw6224_write_regs(SW6224_REG_BOOST_CONFIG0, &data, 1);

    /* 5V 充电限压门限 4.7V。 */
    data = 0x0B;
    sw6224_write_regs(SW6224_REG_CHARGER_CONFIG2, &data, 1);

    /* 标记初始化完成，避免开机重复配置。 */
    data = 0x08;
    sw6224_write_regs(SW6224_REG_LED_STATUS, &data, 1);

    s_inited = true;
    ESP_LOGI(TAG, "initialized");
    return ESP_OK;
}

esp_err_t bsp_sw6224_read_power(uint16_t *mv, int16_t *ma)
{
    if (!s_inited) {
        return ESP_ERR_INVALID_STATE;
    }
    /* V_BAT: 0.0012 V/LSB -> 1.2 mV/LSB。 */
    uint16_t vbat = sw6224_read_adc(SW6224_ADC_V_BAT);
    if (mv) {
        *mv = (uint16_t)(vbat * 1.2f);
    }
    /* I_OUT: 放电电流，25/11 mA/LSB（沿用旧 BSP 标定）。 */
    if (ma) {
        *ma = (int16_t)(sw6224_read_adc(SW6224_ADC_I_OUT) * 25 / 11);
    }
    return ESP_OK;
}

uint8_t bsp_sw6224_percent(void)
{
    return s_inited ? sw6224_read_reg8(SW6224_REG_PROCESSED_SOC) : 0;
}

bool bsp_sw6224_is_charging(void)
{
    return s_inited && (sw6224_read_reg8(SW6224_REG_SYS_STATUS) >> 7);
}

bool bsp_sw6224_vbus_present(void)
{
    if (!s_inited) {
        return false;
    }
    if (sw6224_read_reg8(SW6224_REG_SYS_STATUS) >> 7) {
        return true;
    }
    /* 满电停充时：有外部 5V 输入时 I_IN 有输入或电池放电电流接近 0；纯电池供电时主控放电 >= 15 mA。 */
    uint16_t iin_ma = (uint16_t)(sw6224_read_adc(SW6224_ADC_I_IN) * 25 / 11);
    if (iin_ma >= 10) {
        return true;
    }
    uint16_t iout_ma = (uint16_t)(sw6224_read_adc(SW6224_ADC_I_OUT) * 25 / 11);
    uint8_t soc = sw6224_read_reg8(SW6224_REG_PROCESSED_SOC);
    return soc >= 98 && iout_ma < 10;
}

void bsp_sw6224_power_off(void)
{
    if (!s_inited) {
        return;
    }
    /* 关闭 SW6224 输出（关机），约 0x10 使能 IO 控制。 */
    uint8_t data = 0x10;
    sw6224_write_regs(SW6224_REG_IO_CTRL_EN, &data, 1);
    ESP_LOGI(TAG, "output disabled");
}
