#include "audio_codec.h"

#include <string.h>

#include "board.h"
#include "board_pins.h"
#include "driver/i2s_std.h"
#include "esp_check.h"
#include "esp_codec_dev.h"
#include "esp_codec_dev_defaults.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "es7210_adc.h"
#include "es8311_codec.h"

static const char *TAG = "audio";

static i2s_chan_handle_t s_tx;
static i2s_chan_handle_t s_rx;
static esp_codec_dev_handle_t s_out;
static esp_codec_dev_handle_t s_in;
static const audio_codec_data_if_t *s_data_if;
static uint32_t s_rate;
static bool s_ready;
static uint8_t s_volume = 70;

static esp_err_t i2s_init(uint32_t rate)
{
    i2s_chan_config_t chan_cfg = I2S_CHANNEL_DEFAULT_CONFIG(I2S_PORT_NUM, I2S_ROLE_MASTER);
    chan_cfg.auto_clear = true;
    chan_cfg.dma_desc_num = 6;
    chan_cfg.dma_frame_num = 240;

    esp_err_t err = i2s_new_channel(&chan_cfg, &s_tx, &s_rx);
    if (err != ESP_OK) {
        return err;
    }

    i2s_std_config_t std_cfg = {
        .clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(rate),
        .slot_cfg = I2S_STD_PHILIPS_SLOT_DEFAULT_CONFIG(I2S_DATA_BIT_WIDTH_16BIT, I2S_SLOT_MODE_STEREO),
        .gpio_cfg = {
            .mclk = I2S_MCLK_GPIO,
            .bclk = I2S_SCLK_GPIO,
            .ws = I2S_LRCK_GPIO,
            .dout = I2S_DOUT_GPIO,
            .din = I2S_DIN_GPIO,
            .invert_flags = {
                .mclk_inv = false,
                .bclk_inv = false,
                .ws_inv = false,
            },
        },
    };
    std_cfg.clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;

    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_tx, &std_cfg), TAG, "tx init");
    ESP_RETURN_ON_ERROR(i2s_channel_init_std_mode(s_rx, &std_cfg), TAG, "rx init");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_tx), TAG, "tx enable");
    ESP_RETURN_ON_ERROR(i2s_channel_enable(s_rx), TAG, "rx enable");
    return ESP_OK;
}

static esp_err_t codec_devices_open(uint32_t rate)
{
    esp_codec_dev_sample_info_t fs = {
        .bits_per_sample = 16,
        .channel = 2,
        .channel_mask = 0,
        .sample_rate = rate,
    };

    int ret = esp_codec_dev_open(s_out, &fs);
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "ES8311 open failed: %d", ret);
        return ESP_FAIL;
    }
    ret = esp_codec_dev_open(s_in, &fs);
    if (ret != ESP_CODEC_DEV_OK) {
        ESP_LOGE(TAG, "ES7210 open failed: %d", ret);
        return ESP_FAIL;
    }

    esp_codec_dev_set_out_vol(s_out, s_volume);
    return ESP_OK;
}

esp_err_t audio_init(void)
{
    board_audio_power(true);
    vTaskDelay(pdMS_TO_TICKS(30));

    s_rate = 16000;
    s_volume = 70;

    esp_err_t err = i2s_init(s_rate);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2S 初始化失败: %s", esp_err_to_name(err));
        return err;
    }

    i2c_master_bus_handle_t i2c_bus = board_i2c1_bus();
    if (i2c_bus == NULL) {
        ESP_LOGE(TAG, "音频 I2C 未初始化");
        return ESP_ERR_INVALID_STATE;
    }

    /* ES8311 DAC */
    audio_codec_i2c_cfg_t es8311_i2c = {
        .port = AUDIO_I2C_PORT,
        .addr = AUDIO_ES8311_ADDR,
        .bus_handle = i2c_bus,
        .clock_speed_hz = 100000,
    };
    const audio_codec_ctrl_if_t *es8311_ctrl = audio_codec_new_i2c_ctrl(&es8311_i2c);
    const audio_codec_gpio_if_t *gpio_if = audio_codec_new_gpio();
    if (es8311_ctrl == NULL || gpio_if == NULL) {
        ESP_LOGE(TAG, "ES8311 控制接口创建失败");
        return ESP_FAIL;
    }

    audio_codec_i2s_cfg_t i2s_cfg = {
        .port = I2S_PORT_NUM,
        .rx_handle = s_rx,
        .tx_handle = s_tx,
    };
    s_data_if = audio_codec_new_i2s_data(&i2s_cfg);
    if (s_data_if == NULL) {
        ESP_LOGE(TAG, "I2S data 接口创建失败");
        return ESP_FAIL;
    }

    es8311_codec_cfg_t es8311_cfg = {
        .ctrl_if = es8311_ctrl,
        .gpio_if = gpio_if,
        .codec_mode = ESP_CODEC_DEV_WORK_MODE_DAC,
        .pa_pin = -1,
        .pa_reverted = false,
        .master_mode = false,
        .use_mclk = true,
        .digital_mic = false,
        .invert_mclk = false,
        .invert_sclk = false,
        .hw_gain = {
            .pa_voltage = 5.0,
            .codec_dac_voltage = 3.3,
        },
        .no_dac_ref = true,
        .mclk_div = 256,
    };
    const audio_codec_if_t *es8311_if = es8311_codec_new(&es8311_cfg);
    if (es8311_if == NULL) {
        ESP_LOGE(TAG, "ES8311 codec 创建失败");
        return ESP_FAIL;
    }
    esp_codec_dev_cfg_t out_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_OUT,
        .codec_if = es8311_if,
        .data_if = s_data_if,
    };
    s_out = esp_codec_dev_new(&out_cfg);

    /* ES7210 ADC（4 通道，这里只用前 2 路） */
    audio_codec_i2c_cfg_t es7210_i2c = {
        .port = AUDIO_I2C_PORT,
        .addr = AUDIO_ES7210_ADDR,
        .bus_handle = i2c_bus,
        .clock_speed_hz = 100000,
    };
    const audio_codec_ctrl_if_t *es7210_ctrl = audio_codec_new_i2c_ctrl(&es7210_i2c);
    if (es7210_ctrl == NULL) {
        ESP_LOGE(TAG, "ES7210 控制接口创建失败");
        return ESP_FAIL;
    }
    es7210_codec_cfg_t es7210_cfg = {
        .ctrl_if = es7210_ctrl,
        .master_mode = false,
        .mic_selected = ES7210_SEL_MIC1 | ES7210_SEL_MIC2,
        .mclk_src = ES7210_MCLK_FROM_PAD,
        .mclk_div = 256,
    };
    const audio_codec_if_t *es7210_if = es7210_codec_new(&es7210_cfg);
    if (es7210_if == NULL) {
        ESP_LOGE(TAG, "ES7210 codec 创建失败");
        return ESP_FAIL;
    }
    esp_codec_dev_cfg_t in_cfg = {
        .dev_type = ESP_CODEC_DEV_TYPE_IN,
        .codec_if = es7210_if,
        .data_if = s_data_if,
    };
    s_in = esp_codec_dev_new(&in_cfg);

    if (s_out == NULL || s_in == NULL) {
        ESP_LOGE(TAG, "codec 设备句柄为空");
        return ESP_FAIL;
    }

    if (codec_devices_open(s_rate) != ESP_OK) {
        return ESP_FAIL;
    }

    esp_codec_dev_set_in_gain(s_in, 30.0f);
    s_ready = true;
    ESP_LOGI(TAG, "audio ready: %u Hz, ES8311@0x%02X ES7210@0x%02X",
             (unsigned)s_rate, AUDIO_ES8311_ADDR, AUDIO_ES7210_ADDR);
    return ESP_OK;
}

bool audio_ready(void)
{
    return s_ready;
}

esp_err_t audio_set_rate(uint32_t sample_rate)
{
    if (!s_ready || sample_rate == s_rate) {
        return ESP_OK;
    }

    esp_codec_dev_close(s_out);
    esp_codec_dev_close(s_in);
    i2s_channel_disable(s_tx);
    i2s_channel_disable(s_rx);

    i2s_std_clk_config_t clk_cfg = I2S_STD_CLK_DEFAULT_CONFIG(sample_rate);
    clk_cfg.mclk_multiple = I2S_MCLK_MULTIPLE_256;
    esp_err_t err = i2s_channel_reconfig_std_clock(s_tx, &clk_cfg);
    if (err == ESP_OK) {
        err = i2s_channel_reconfig_std_clock(s_rx, &clk_cfg);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_tx);
    }
    if (err == ESP_OK) {
        err = i2s_channel_enable(s_rx);
    }
    if (err != ESP_OK) {
        /* 通道已关闭，不能再假装音频可用，否则后续读写会一直失败 */
        s_ready = false;
        ESP_LOGE(TAG, "采样率切换失败: %s", esp_err_to_name(err));
        return err;
    }

    s_rate = sample_rate;
    if (codec_devices_open(s_rate) != ESP_OK) {
        s_ready = false;
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "sample rate -> %u Hz", (unsigned)sample_rate);
    return ESP_OK;
}

uint32_t audio_get_rate(void)
{
    return s_rate;
}

int audio_read(int16_t *buf, int frames, uint32_t timeout_ms)
{
    if (!s_ready || buf == NULL || frames <= 0) {
        return -1;
    }
    int bytes = frames * 2 * (int)sizeof(int16_t);
    int ret = esp_codec_dev_read(s_in, buf, bytes);
    if (ret != ESP_CODEC_DEV_OK) {
        return -1;
    }
    return bytes;
}

int audio_write(const int16_t *buf, int frames, uint32_t timeout_ms)
{
    if (!s_ready || buf == NULL || frames <= 0) {
        return -1;
    }
    int bytes = frames * 2 * (int)sizeof(int16_t);
    int ret = esp_codec_dev_write(s_out, (void *)buf, bytes);
    if (ret != ESP_CODEC_DEV_OK) {
        return -1;
    }
    return bytes;
}

void audio_set_volume(uint8_t volume)
{
    s_volume = volume > 100 ? 100 : volume;
    if (s_out) {
        esp_codec_dev_set_out_vol(s_out, s_volume);
    }
}

void audio_set_mic_gain(uint8_t db)
{
    if (s_in) {
        esp_codec_dev_set_in_gain(s_in, (float)db);
    }
}

void audio_set_mute(bool mute)
{
    if (s_out) {
        esp_codec_dev_set_out_mute(s_out, mute);
    }
}
