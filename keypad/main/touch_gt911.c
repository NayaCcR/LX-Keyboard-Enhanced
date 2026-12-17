/*
 * GT911 最小驱动（I2C，轮询方式）
 *
 * 地址选择：复位释放时 INT 为低 => 0x5D；INT 为高 => 0x14
 * 关键寄存器：
 *   0x8047  配置表起始（[1..2]=X 量程，[3..4]=Y 量程）
 *   0x8140  产品 ID "911"
 *   0x814E  状态：bit7=坐标就绪，bit[3:0]=点数（写 0 清除）
 *   0x8150  坐标数据，每点 8 字节：xL xH yL yH sizeL sizeH id
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/i2c_master.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"

#include "board_pins.h"
#include "board.h"
#include "touch_gt911.h"
#include "lcd_ili9806.h"

static const char *TAG = "gt911";

#define GT911_ADDR_1 0x5D
#define GT911_ADDR_2 0x14

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static uint16_t s_x_max = LCD_H_RES;
static uint16_t s_y_max = LCD_V_RES;

static esp_err_t gt911_read(uint16_t reg, uint8_t *buf, size_t len)
{
    uint8_t addr[2] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF) };
    esp_err_t err = i2c_master_transmit(s_dev, addr, sizeof(addr), 100);
    if (err != ESP_OK) {
        return err;
    }
    /* GT911 要求寄存器地址写入与读取之间留一点时间 */
    esp_rom_delay_us(100);
    return i2c_master_receive(s_dev, buf, len, 100);
}

static esp_err_t gt911_write_byte(uint16_t reg, uint8_t value)
{
    uint8_t buf[3] = { (uint8_t)(reg >> 8), (uint8_t)(reg & 0xFF), value };
    return i2c_master_transmit(s_dev, buf, sizeof(buf), 100);
}

static void gt911_hw_reset(bool int_high)
{
    (void)int_high;
    /* 本板 TP_RST / TP_INT 接在 C6 上，P4 没有直连，只做上电延时，依靠 GT911
     * 上电复位后的默认地址探测。若以后改板把这两个脚接到 P4，把 board_pins.h
     * 里的 -1 改成实际 GPIO 即可启用下面的硬复位。 */
#if TP_RST_GPIO >= 0 && TP_INT_GPIO >= 0
    gpio_config_t out = {
        .pin_bit_mask = (1ULL << TP_RST_GPIO) | (1ULL << TP_INT_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&out));

    gpio_set_level(TP_INT_GPIO, int_high ? 1 : 0);
    gpio_set_level(TP_RST_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(TP_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(50));

    /* 释放 INT（GT911 的 INT 是开漏输出，需要上拉） */
    gpio_config_t in = {
        .pin_bit_mask = (1ULL << TP_INT_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&in));
    vTaskDelay(pdMS_TO_TICKS(50));
#else
    vTaskDelay(pdMS_TO_TICKS(120));
#endif
}

esp_err_t gt911_init(void)
{
    if (s_dev != NULL) {
        return ESP_OK;
    }
    s_bus = board_i2c0_bus();
    if (s_bus == NULL) {
        ESP_LOGE(TAG, "I2C0 未初始化");
        return ESP_ERR_INVALID_STATE;
    }

    const uint8_t addrs[2] = { GT911_ADDR_1, GT911_ADDR_2 };
    bool found = false;

    for (int i = 0; i < 2 && !found; i++) {
        gt911_hw_reset(i == 1);   /* i==0 时 INT 低 -> 0x5D；i==1 时 INT 高 -> 0x14 */

        i2c_device_config_t dev_cfg = {
            .dev_addr_length = I2C_ADDR_BIT_LEN_7,
            .device_address = addrs[i],
            .scl_speed_hz = 400000,
        };
        if (i2c_master_bus_add_device(s_bus, &dev_cfg, &s_dev) != ESP_OK) {
            s_dev = NULL;
            continue;
        }

        uint8_t id[4] = {0};
        if (gt911_read(0x8140, id, sizeof(id)) == ESP_OK &&
            id[0] == '9' && id[1] == '1' && id[2] == '1') {
            found = true;
            ESP_LOGI(TAG, "found GT911 at 0x%02X, product id '%c%c%c%c'",
                     addrs[i], id[0], id[1], id[2], id[3]);
            break;
        }
        i2c_master_bus_rm_device(s_dev);
        s_dev = NULL;
    }

    if (!found) {
        ESP_LOGE(TAG, "GT911 not found (tried 0x5D / 0x14)");
        return ESP_ERR_NOT_FOUND;
    }

    /* 读取配置表，拿到触摸 IC 内部使用的坐标量程 */
    uint8_t cfg[186] = {0};
    if (gt911_read(0x8047, cfg, sizeof(cfg)) == ESP_OK) {
        uint16_t x_max = (uint16_t)(cfg[1] | (cfg[2] << 8));
        uint16_t y_max = (uint16_t)(cfg[3] | (cfg[4] << 8));
        ESP_LOGI(TAG, "config ver=0x%02X, X_max=%u, Y_max=%u", cfg[0], x_max, y_max);
        if (x_max > 0 && y_max > 0) {
            s_x_max = x_max;
            s_y_max = y_max;
        }
    }
    if (s_x_max != LCD_H_RES || s_y_max != LCD_V_RES) {
        ESP_LOGW(TAG, "GT911 量程 %ux%u 与屏幕 %dx%d 不一致，坐标将自动缩放",
                 s_x_max, s_y_max, LCD_H_RES, LCD_V_RES);
    }

    /* 清掉可能残留的坐标状态 */
    gt911_write_byte(0x814E, 0);
    return ESP_OK;
}

bool gt911_ready(void)
{
    return s_dev != NULL;
}

bool gt911_probe_online(void)
{
    static uint8_t miss_streak = 0;

    if (s_bus == NULL) {
        s_bus = board_i2c0_bus();
        if (s_bus == NULL) {
            return false;
        }
    }

    if (s_dev != NULL) {
        uint8_t id[4] = {0};
        if (gt911_read(0x8140, id, sizeof(id)) == ESP_OK &&
            id[0] == '9' && id[1] == '1' && id[2] == '1') {
            miss_streak = 0;
            return true;
        }
        if (++miss_streak >= 2) {
            ESP_LOGW(TAG, "GT911 disconnected (screen cover removed)");
            i2c_master_bus_rm_device(s_dev);
            s_dev = NULL;
            miss_streak = 0;
            return false;
        }
        return true;
    }

    const uint8_t addrs[2] = { GT911_ADDR_1, GT911_ADDR_2 };
    for (int i = 0; i < 2; i++) {
        if (i2c_master_probe(s_bus, addrs[i], 15) == ESP_OK) {
            if (gt911_init() == ESP_OK) {
                miss_streak = 0;
                return true;
            }
        }
    }
    return false;
}

uint16_t gt911_x_max(void) { return s_x_max; }
uint16_t gt911_y_max(void) { return s_y_max; }

int gt911_read_points(touch_point_t *pts, int max_points)
{
    if (s_dev == NULL || pts == NULL || max_points <= 0) {
        return 0;
    }

    uint8_t status = 0;
    if (gt911_read(0x814E, &status, 1) != ESP_OK) {
        return 0;
    }
    if ((status & 0x80) == 0) {
        return 0;   /* 没有新数据 */
    }

    int count = status & 0x0F;
    if (count > 5) {
        count = 5;
    }

    uint8_t buf[5 * 8] = {0};
    if (count > 0 && gt911_read(0x8150, buf, count * 8) != ESP_OK) {
        count = 0;
    }

    /* 读完后必须写 0 清状态，否则不会再产生中断/更新 */
    gt911_write_byte(0x814E, 0);

    int valid = 0;
    for (int i = 0; i < count && valid < max_points; i++) {
        uint8_t id = buf[i * 8 + 6];
        if (id > 10) {
            continue;   /* 该点无效 */
        }
        uint16_t rx = (uint16_t)(buf[i * 8 + 0] | (buf[i * 8 + 1] << 8));
        uint16_t ry = (uint16_t)(buf[i * 8 + 2] | (buf[i * 8 + 3] << 8));
        uint16_t size = (uint16_t)(buf[i * 8 + 4] | (buf[i * 8 + 5] << 8));

        uint32_t x = (uint32_t)rx * LCD_H_RES / s_x_max;
        uint32_t y = (uint32_t)ry * LCD_V_RES / s_y_max;
        if (x >= LCD_H_RES) x = LCD_H_RES - 1;
        if (y >= LCD_V_RES) y = LCD_V_RES - 1;

        pts[valid].x = (uint16_t)x;
        pts[valid].y = (uint16_t)y;
        pts[valid].id = id;
        pts[valid].size = (uint8_t)(size > 255 ? 255 : size);
        valid++;
    }
    return valid;
}
