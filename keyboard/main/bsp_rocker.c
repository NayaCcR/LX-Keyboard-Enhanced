#include <stdbool.h>
#include "bsp_rocker.h"
#include "esp_adc/adc_oneshot.h"
#include "esp_log.h"

static const char *TAG = "rocker";

#define ROCKER_X_CH ADC_CHANNEL_9   /* GPIO10 */
#define ROCKER_Y_CH ADC_CHANNEL_8   /* GPIO9 */

#define ROCKER_MID   2048
#define ROCKER_MIN   512
#define ROCKER_MAX   3700

#define ROCKER_MIN_THRESHOLD (ROCKER_MID - (ROCKER_MID - ROCKER_MIN) * 0.8)
#define ROCKER_MAX_THRESHOLD (ROCKER_MID + (ROCKER_MAX - ROCKER_MID) * 0.8)

static adc_oneshot_unit_handle_t s_adc;
static bool s_inited;

esp_err_t bsp_rocker_init(void)
{
    if (s_inited) {
        return ESP_OK;
    }
    adc_oneshot_unit_init_cfg_t unit_cfg = {
        .unit_id = ADC_UNIT_1,
        .clk_src = ADC_DIGI_CLK_SRC_DEFAULT,
        .ulp_mode = ADC_ULP_MODE_DISABLE,
    };
    adc_oneshot_chan_cfg_t chan_cfg = {
        .bitwidth = ADC_BITWIDTH_12,
        .atten = ADC_ATTEN_DB_12,
    };
    esp_err_t ret = adc_oneshot_new_unit(&unit_cfg, &s_adc);
    if (ret != ESP_OK) {
        return ret;
    }
    ret = adc_oneshot_config_channel(s_adc, ROCKER_X_CH, &chan_cfg);
    if (ret == ESP_OK) {
        ret = adc_oneshot_config_channel(s_adc, ROCKER_Y_CH, &chan_cfg);
    }
    if (ret != ESP_OK) {
        adc_oneshot_del_unit(s_adc);
        s_adc = NULL;
        return ret;
    }
    s_inited = true;
    ESP_LOGI(TAG, "initialized");
    return ESP_OK;
}

rocker_dir_t bsp_rocker_read(void)
{
    if (!s_inited) {
        return ROCKER_NONE;
    }
    int x = 0, y = 0;
    if (adc_oneshot_read(s_adc, ROCKER_X_CH, &x) != ESP_OK ||
        adc_oneshot_read(s_adc, ROCKER_Y_CH, &y) != ESP_OK) {
        return ROCKER_NONE;
    }
    /* 未插入摇杆时 X/Y 悬空（下拉到地），读数接近 0（< ROCKER_MIN）。
     * 据此关闭摇杆逻辑，避免误判为「向下」（= 波浪键 Grave 0x35），
     * 否则物理波浪键会被持续误报的 Grave 覆盖而失效。 */
    if (x < ROCKER_MIN && y < ROCKER_MIN) {
        return ROCKER_NONE;
    }
    if (x > ROCKER_MAX_THRESHOLD) {
        return ROCKER_UP;
    }
    if (x < ROCKER_MIN_THRESHOLD) {
        return ROCKER_DOWN;
    }
    if (y < ROCKER_MIN_THRESHOLD) {
        return ROCKER_LEFT;
    }
    if (y > ROCKER_MAX_THRESHOLD) {
        return ROCKER_RIGHT;
    }
    return ROCKER_NONE;
}
