#include "spectrum.h"

#include <math.h>
#include <string.h>

#include "audio_codec.h"
#include "board_pins.h"
#include "dsps_fft2r.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "led_strip.h"
#include "led_strip_rmt.h"
#include "settings.h"

static const char *TAG = "spectrum";

#define FFT_N            512
#define MIC_FRAMES       512          /* 16k 下约 32ms */
#define TASK_PERIOD_MS   25
#define REC_MAX_MS       15000
#define REC_MAX_SAMPLES  (16000 * REC_MAX_MS / 1000)

static led_strip_handle_t s_strip;
static uint16_t s_led_count = WS2812_LED_COUNT;
static uint8_t s_mode = LED_MODE_SPECTRUM;
static uint8_t s_brightness = 60;
static uint8_t s_hue = 160;
static uint8_t s_sensitivity = 50;
static uint8_t s_speed = 50;
static bool s_enabled = true;
static SemaphoreHandle_t s_led_lock;
static SemaphoreHandle_t s_band_lock;

static float s_bands[SPECTRUM_BANDS];
static volatile float s_level;
static volatile bool s_capture = true;
static bool s_fft_ready;

static int16_t *s_rec_buf;
static volatile int s_rec_len;
static volatile bool s_recording;
static uint32_t s_rec_max;
static SemaphoreHandle_t s_rec_lock;

static void led_create(uint16_t count)
{
    if (s_led_lock == NULL) {
        return;
    }
    xSemaphoreTake(s_led_lock, portMAX_DELAY);
    if (s_strip) {
        led_strip_del(s_strip);
        s_strip = NULL;
    }
    led_strip_config_t led_cfg = {
        .strip_gpio_num = WS2812_DATA_GPIO,
        .max_leds = count,
        .led_model = LED_MODEL_WS2812,
        .color_component_format = LED_STRIP_COLOR_COMPONENT_FMT_GRB,
        .flags = {
            .invert_out = false,
        },
    };
    led_strip_rmt_config_t rmt_cfg = {
        .clk_src = RMT_CLK_SRC_DEFAULT,
        .resolution_hz = 10 * 1000 * 1000,
        .mem_block_symbols = 64,
        .flags = {
            .with_dma = false,
        },
    };
    esp_err_t err = led_strip_new_rmt_device(&led_cfg, &rmt_cfg, &s_strip);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WS2812 初始化失败: %s", esp_err_to_name(err));
        s_strip = NULL;
    } else {
        s_led_count = count;
        led_strip_clear(s_strip);
        ESP_LOGI(TAG, "WS2812 ready: GPIO%d, %u LEDs", WS2812_DATA_GPIO, count);
    }
    xSemaphoreGive(s_led_lock);
}

static void led_update(float t)
{
    if (s_led_lock == NULL || s_strip == NULL) {
        return;
    }
    xSemaphoreTake(s_led_lock, portMAX_DELAY);
    if (s_strip == NULL) {
        xSemaphoreGive(s_led_lock);
        return;
    }

    uint8_t bright = s_enabled ? s_brightness : 0;
    uint16_t base_hue = (uint16_t)((uint32_t)s_hue * 360 / 255);
    float sp = 0.3f + s_speed / 100.0f * 1.7f;   /* 灯效速度倍率 */
    for (int i = 0; i < s_led_count; i++) {
        float v = 0;
        uint16_t hue = base_hue;

        switch (s_mode) {
        case LED_MODE_OFF:
            v = 0;
            break;
        case LED_MODE_STATIC:
            v = bright / 100.0f;
            break;
        case LED_MODE_BREATH:
            v = (0.3f + 0.7f * (0.5f + 0.5f * sinf(t * 2.0f * (float)M_PI * 0.4f * sp))) * bright / 100.0f;
            break;
        case LED_MODE_RAINBOW:
            hue = (uint16_t)((i * 360 / (s_led_count ? s_led_count : 1) + (int)(t * 60 * sp)) % 360);
            v = bright / 100.0f;
            break;
        case LED_MODE_SPECTRUM: {
            int band = i * SPECTRUM_BANDS / (s_led_count ? s_led_count : 1);
            if (band >= SPECTRUM_BANDS) {
                band = SPECTRUM_BANDS - 1;
            }
            v = s_bands[band] * bright / 100.0f;
            hue = (uint16_t)((base_hue + band * 9) % 360);
            break;
        }
        case LED_MODE_WAVE: {
            float p = (float)i / (s_led_count ? s_led_count : 1);
            v = (0.5f + 0.5f * sinf(2.0f * (float)M_PI * (p - t * 0.5f * sp))) * bright / 100.0f;
            hue = (uint16_t)((base_hue + i * 3) % 360);
            break;
        }
        default:
            break;
        }

        if (v < 0.01f) {
            led_strip_set_pixel(s_strip, i, 0, 0, 0);
        } else {
            if (v > 1.0f) {
                v = 1.0f;
            }
            led_strip_set_pixel_hsv(s_strip, i, hue, 255, (uint8_t)(v * 255));
        }
    }
    led_strip_refresh(s_strip);
    xSemaphoreGive(s_led_lock);
}

static void spectrum_process(const int16_t *mono)
{
    if (!s_fft_ready) {
        return;
    }

    static float fft[FFT_N * 2];
    float mean = 0;
    for (int i = 0; i < FFT_N; i++) {
        mean += mono[i];
    }
    mean /= FFT_N;

    for (int i = 0; i < FFT_N; i++) {
        float w = 0.5f - 0.5f * cosf(2.0f * (float)M_PI * i / (FFT_N - 1));
        fft[i * 2] = ((float)mono[i] - mean) / 32768.0f * w;
        fft[i * 2 + 1] = 0;
    }

    dsps_bit_rev_fc32(fft, FFT_N);
    dsps_fft2r_fc32(fft, FFT_N);

    uint32_t rate = audio_get_rate();
    if (rate == 0) {
        rate = 16000;
    }
    float bin_hz = (float)rate / FFT_N;
    float sens = 0.6f + s_sensitivity / 100.0f * 1.2f;
    const float f_min = 60.0f;
    const float f_max = 7000.0f;

    if (s_band_lock) {
        xSemaphoreTake(s_band_lock, portMAX_DELAY);
    }
    for (int b = 0; b < SPECTRUM_BANDS; b++) {
        float f0 = f_min * powf(f_max / f_min, (float)b / SPECTRUM_BANDS);
        float f1 = f_min * powf(f_max / f_min, (float)(b + 1) / SPECTRUM_BANDS);
        int k0 = (int)(f0 / bin_hz);
        int k1 = (int)(f1 / bin_hz);
        if (k0 < 1) k0 = 1;
        if (k1 <= k0) k1 = k0 + 1;
        if (k1 > FFT_N / 2) k1 = FFT_N / 2;

        float sum = 0;
        for (int k = k0; k < k1; k++) {
            float re = fft[k * 2];
            float im = fft[k * 2 + 1];
            sum += sqrtf(re * re + im * im);
        }
        float mag = sum / (k1 - k0) * 2.0f;
        float db = 20.0f * log10f(mag + 1e-6f);
        float level = (db + 28.0f) / 46.0f * sens;
        if (level < 0) level = 0;
        if (level > 1) level = 1;

        if (level > s_bands[b]) {
            s_bands[b] = level;
        } else {
            s_bands[b] = s_bands[b] * 0.72f + level * 0.28f;
        }
    }
    if (s_band_lock) {
        xSemaphoreGive(s_band_lock);
    }
}

static void spectrum_task(void *arg)
{
    (void)arg;
    int16_t *stereo = heap_caps_malloc(MIC_FRAMES * 2 * sizeof(int16_t),
                                       MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    int16_t *mono = heap_caps_malloc(MIC_FRAMES * sizeof(int16_t),
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (stereo == NULL || mono == NULL) {
        ESP_LOGE(TAG, "no PSRAM for mic buffers");
        heap_caps_free(stereo);
        heap_caps_free(mono);
        vTaskDelete(NULL);
        return;
    }

    TickType_t last = xTaskGetTickCount();
    while (1) {
        if (s_capture && audio_ready()) {
            int bytes = audio_read(stereo, MIC_FRAMES, 120);
            if (bytes > 0) {
                int frames = bytes / (2 * sizeof(int16_t));
                if (frames <= 0) {
                    frames = 0;
                }
                float acc = 0;
                for (int i = 0; i < frames; i++) {
                    int32_t v = ((int32_t)stereo[i * 2] + stereo[i * 2 + 1]) / 2;
                    mono[i] = (int16_t)v;
                    acc += (float)v * v;
                }
                if (frames > 0) {
                    s_level = sqrtf(acc / frames) / 32768.0f;
                }
                /* 只有凑满一帧才做 FFT，避免读到上一帧的残留数据 */
                if (frames >= FFT_N) {
                    spectrum_process(mono);
                }

                if (s_recording) {
                    if (xSemaphoreTake(s_rec_lock, 0) == pdTRUE) {
                        int remain = (int)s_rec_max - s_rec_len;
                        int n = frames * (int)sizeof(int16_t);
                        if (n > remain) {
                            n = remain;
                        }
                        if (n > 0) {
                            memcpy((uint8_t *)s_rec_buf + s_rec_len, mono, n);
                            s_rec_len += n;
                        }
                        if (s_rec_len >= (int)s_rec_max) {
                            s_recording = false;
                        }
                        xSemaphoreGive(s_rec_lock);
                    }
                }
            }
        }

        led_update(esp_timer_get_time() / 1000000.0f);

        TickType_t now = xTaskGetTickCount();
        TickType_t elapsed = now - last;
        TickType_t period = pdMS_TO_TICKS(TASK_PERIOD_MS);
        if (elapsed < period) {
            vTaskDelay(period - elapsed);
        }
        last = xTaskGetTickCount();
    }
}

esp_err_t spectrum_init(void)
{
    const app_config_t *cfg = settings_get();
    s_mode = cfg->led_mode;
    s_brightness = cfg->led_brightness;
    s_hue = cfg->led_hue;
    s_sensitivity = cfg->led_sensitivity;
    s_speed = cfg->led_speed;
    s_enabled = cfg->led_on != 0;

    s_rec_lock = xSemaphoreCreateMutex();
    s_led_lock = xSemaphoreCreateMutex();
    s_band_lock = xSemaphoreCreateMutex();
    if (s_rec_lock == NULL || s_led_lock == NULL || s_band_lock == NULL) {
        return ESP_ERR_NO_MEM;
    }

    led_create(cfg->led_count ? cfg->led_count : WS2812_LED_COUNT);

    esp_err_t err = dsps_fft2r_init_fc32(NULL, FFT_N);
    if (err == ESP_OK || err == ESP_ERR_DSP_REINITIALIZED) {
        s_fft_ready = true;
    } else {
        ESP_LOGW(TAG, "FFT init failed: %s", esp_err_to_name(err));
    }

    xTaskCreatePinnedToCore(spectrum_task, "spectrum", 6144, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "spectrum started (mode=%u, leds=%u)", s_mode, s_led_count);
    return ESP_OK;
}

void spectrum_get_bands(float out[SPECTRUM_BANDS])
{
    if (out == NULL) {
        return;
    }
    if (s_band_lock) {
        xSemaphoreTake(s_band_lock, portMAX_DELAY);
    }
    memcpy(out, s_bands, sizeof(s_bands));
    if (s_band_lock) {
        xSemaphoreGive(s_band_lock);
    }
}

float spectrum_get_level(void)
{
    return s_level;
}

void spectrum_set_mode(uint8_t mode)
{
    s_mode = mode;
}

void spectrum_set_brightness(uint8_t percent)
{
    s_brightness = percent > 100 ? 100 : percent;
}

void spectrum_set_hue(uint8_t hue)
{
    s_hue = hue;
}

void spectrum_set_sensitivity(uint8_t percent)
{
    s_sensitivity = percent > 100 ? 100 : percent;
}

void spectrum_set_enabled(bool enabled)
{
    s_enabled = enabled;
}

void spectrum_set_speed(uint8_t percent)
{
    s_speed = percent > 100 ? 100 : percent;
}

void spectrum_set_led_count(uint16_t count)
{
    if (count == 0 || count == s_led_count) {
        return;
    }
    led_create(count);
}

void spectrum_set_capture_enabled(bool enabled)
{
    s_capture = enabled;
}

esp_err_t spectrum_record_start(uint32_t max_ms)
{
    if (s_recording) {
        return ESP_ERR_INVALID_STATE;
    }
    if (max_ms > REC_MAX_MS) {
        max_ms = REC_MAX_MS;
    }
    if (max_ms < 500) {
        max_ms = 500;
    }

    uint32_t samples = 16000 * max_ms / 1000;

    xSemaphoreTake(s_rec_lock, portMAX_DELAY);
    s_recording = false;
    if (s_rec_buf) {
        heap_caps_free(s_rec_buf);
        s_rec_buf = NULL;
    }
    s_rec_buf = heap_caps_malloc(samples * sizeof(int16_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (s_rec_buf == NULL) {
        s_rec_len = 0;
        s_rec_max = 0;
        xSemaphoreGive(s_rec_lock);
        return ESP_ERR_NO_MEM;
    }

    s_rec_len = 0;
    s_rec_max = samples * sizeof(int16_t);
    s_recording = true;
    xSemaphoreGive(s_rec_lock);
    ESP_LOGI(TAG, "record start, max %u ms", (unsigned)max_ms);
    return ESP_OK;
}

int spectrum_record_stop(const int16_t **pcm)
{
    if (!s_recording && s_rec_len == 0) {
        return 0;
    }
    s_recording = false;
    /* 等采集任务把最后一个块写完 */
    vTaskDelay(pdMS_TO_TICKS(120));

    xSemaphoreTake(s_rec_lock, portMAX_DELAY);
    int len = s_rec_len;
    if (pcm) {
        *pcm = s_rec_buf;
    }
    xSemaphoreGive(s_rec_lock);
    ESP_LOGI(TAG, "record stop, %d bytes", len);
    return len;
}

bool spectrum_is_recording(void)
{
    return s_recording;
}
