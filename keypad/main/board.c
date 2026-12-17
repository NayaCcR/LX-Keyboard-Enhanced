#include "board.h"

#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "board_pins.h"

static const char *TAG = "board";

static i2c_master_bus_handle_t s_i2c0;
static i2c_master_bus_handle_t s_i2c1;

static esp_err_t i2c_bus_init(i2c_port_num_t port, gpio_num_t scl, gpio_num_t sda,
                              i2c_master_bus_handle_t *out)
{
    i2c_master_bus_config_t cfg = {
        .i2c_port = port,
        .sda_io_num = sda,
        .scl_io_num = scl,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    return i2c_new_master_bus(&cfg, out);
}

void board_audio_power(bool on)
{
    static bool configured = false;
    if (!configured) {
        gpio_config_t io = {
            .pin_bit_mask = 1ULL << AUDIO_EN_GPIO,
            .mode = GPIO_MODE_OUTPUT,
            .pull_up_en = GPIO_PULLUP_DISABLE,
            .pull_down_en = GPIO_PULLDOWN_DISABLE,
            .intr_type = GPIO_INTR_DISABLE,
        };
        gpio_config(&io);
        configured = true;
    }
    gpio_set_level(AUDIO_EN_GPIO, on ? 1 : 0);
}

esp_err_t board_init(void)
{
    esp_err_t err = i2c_bus_init(I2C_NUM_0, BOARD_I2C0_SCL_GPIO, BOARD_I2C0_SDA_GPIO, &s_i2c0);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "I2C0 初始化失败: %s", esp_err_to_name(err));
        s_i2c0 = NULL;
    }

    err = i2c_bus_init(I2C_NUM_1, AUDIO_I2C_SCL_GPIO, AUDIO_I2C_SDA_GPIO, &s_i2c1);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "I2C1 初始化失败: %s", esp_err_to_name(err));
        s_i2c1 = NULL;
    }

    board_audio_power(true);
    vTaskDelay(pdMS_TO_TICKS(20));

    ESP_LOGI(TAG, "board init done (I2C0=%d/%d, I2C1=%d/%d)",
             BOARD_I2C0_SCL_GPIO, BOARD_I2C0_SDA_GPIO,
             AUDIO_I2C_SCL_GPIO, AUDIO_I2C_SDA_GPIO);
    return ESP_OK;
}

i2c_master_bus_handle_t board_i2c0_bus(void)
{
    return s_i2c0;
}

i2c_master_bus_handle_t board_i2c1_bus(void)
{
    return s_i2c1;
}
