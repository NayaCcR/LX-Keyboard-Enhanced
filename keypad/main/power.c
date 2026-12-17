/*
 * 电源锁存 / 软件关机
 *
 * 原理图（Power 页）：
 *   SW1: 1/2 脚 -> P_KEY，3/4 脚为空；按下时 P_KEY 接地。
 *   P_KEY 低 -> Q5(PMOS) 导通 -> +5V_EN，这是硬件“单击开机”。
 *   P4 启动后必须立刻把 POWER_EN(GPIO9) 拉高，经 D11/Q4 把 P_KEY 持续拉低，
 *   松开 SW1 后电源保持。
 *
 * 关机：
 *   P_KEY 在运行期间被 Q4 持续拉低，SW1 与 Q4 并联，P4 无法从 P_KEY 读到按键。
 *   因此不通过 SW1 做双击关机，而是由软件调用 power_off() 把 POWER_EN 拉低：
 *   Q4 关断 -> P_KEY 被 R17/R16 拉高 -> Q5 关断 -> 断电。
 *
 *   软件关机入口：
 *     - 屏幕「设置 -> 关机」（两次点击确认）
 *     - 网页 POST /api/poweroff
 *     - 上位机「关机设备」
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_log.h"

#include "board_pins.h"
#include "lcd_ili9806.h"
#include "power.h"

static const char *TAG = "power";

void power_latch_on(void)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << POWER_EN_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));
    /* 配置成输出后立刻拉高，中间不要插入任何延时，避免 RC 把电源放掉 */
    gpio_set_level(POWER_EN_GPIO, 1);
    ESP_LOGI(TAG, "POWER_EN(GPIO%d) latched high", POWER_EN_GPIO);
}

void power_key_start(void)
{
    /*
     * SW1 的开机完全由硬件完成，固件只需要在 app_main 第一时间锁存 POWER_EN。
     * 运行期间不读取 SW1，关机走软件接口。
     */
    ESP_LOGI(TAG, "SW1: hardware power-on only; shutdown is software-controlled");
}

void power_off(void)
{
    ESP_LOGW(TAG, "power off requested, cutting POWER_EN");

    lcd_backlight_set(0);
    vTaskDelay(pdMS_TO_TICKS(30));

    gpio_set_level(POWER_EN_GPIO, 0);

    /* 正常情况下几十毫秒内就掉电了，这里只是兜底 */
    vTaskDelay(pdMS_TO_TICKS(500));
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(1000));
    }
}
