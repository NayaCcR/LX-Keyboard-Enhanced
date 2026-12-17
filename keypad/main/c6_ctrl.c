#include "c6_ctrl.h"

#include "board_pins.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "c6ctrl";

static bool s_ready;
static uint8_t s_backlight = 80;
static uint8_t s_fan;
static int s_battery = -1;

void c6_ctrl_init(void)
{
    esp_hosted_cp_gpio_config_t cfg = {
        .pin_bit_mask = (1ULL << C6_GPIO_FAN) | (1ULL << C6_GPIO_BACKLIGHT) |
                        (1ULL << C6_GPIO_TP_RST) | (1ULL << C6_GPIO_NFC_RST),
        .mode = H_CP_GPIO_MODE_OUTPUT,
        .pull_up_en = 0,
        .pull_down_en = 0,
    };
    esp_err_t err = ESP_FAIL;
    for (int i = 0; i < 3; i++) {
        err = esp_hosted_cp_gpio_config(&cfg);
        if (err == ESP_OK) {
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(500));
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "C6 GPIO 扩展不可用: %s（请确认 C6 从机固件开启 GPIO Expander）",
                 esp_err_to_name(err));
        return;
    }

    s_ready = true;
    esp_hosted_cp_gpio_set_level(C6_GPIO_TP_RST, 1);
    esp_hosted_cp_gpio_set_level(C6_GPIO_NFC_RST, 1);
    esp_hosted_cp_gpio_set_level(C6_GPIO_FAN, 0);
    esp_hosted_cp_gpio_set_level(C6_GPIO_BACKLIGHT, s_backlight > 0 ? 1 : 0);
    ESP_LOGI(TAG, "C6 GPIO 扩展就绪（背光/风扇/触摸复位）");
}

bool c6_ctrl_ready(void)
{
    return s_ready;
}

void c6_ctrl_set_backlight(uint8_t percent)
{
    s_backlight = percent > 100 ? 100 : percent;
    if (s_ready) {
        /* C6 GPIO 只能开关；亮度 >0 即点亮。 */
        esp_hosted_cp_gpio_set_level(C6_GPIO_BACKLIGHT, s_backlight > 0 ? 1 : 0);
    }
}

void c6_ctrl_set_fan(uint8_t percent)
{
    s_fan = percent > 100 ? 100 : percent;
    if (s_ready) {
        esp_hosted_cp_gpio_set_level(C6_GPIO_FAN, s_fan > 0 ? 1 : 0);
    }
}

void c6_ctrl_reset_touch(void)
{
    if (!s_ready) {
        return;
    }
    esp_hosted_cp_gpio_set_level(C6_GPIO_TP_RST, 0);
    vTaskDelay(pdMS_TO_TICKS(12));
    esp_hosted_cp_gpio_set_level(C6_GPIO_TP_RST, 1);
    vTaskDelay(pdMS_TO_TICKS(60));
}

int c6_ctrl_battery_percent(void)
{
    return s_battery;
}
