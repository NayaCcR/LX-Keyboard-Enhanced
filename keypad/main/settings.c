#include "settings.h"

#include <stddef.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "settings";
static const char *NVS_NS = "appcfg";
static const char *NVS_KEY = "cfg";

/*
 * 双槽发布：settings_apply() 写入另一个槽后切换指针，settings_get() 的读者
 * 永远拿到一份完整的配置，不会读到写了一半的字段。
 */
static app_config_t s_cfg_slots[2];
static app_config_t *volatile s_cfg = &s_cfg_slots[0];
static int s_cfg_slot;
static SemaphoreHandle_t s_lock;

static void set_defaults(app_config_t *c)
{
    memset(c, 0, sizeof(*c));
    strlcpy(c->hostname, "hubkeyboard", sizeof(c->hostname));

    strlcpy(c->stt_base, "https://api.openai.com/v1", sizeof(c->stt_base));
    strlcpy(c->stt_model, "whisper-1", sizeof(c->stt_model));
    strlcpy(c->llm_base, "https://api.deepseek.com/v1", sizeof(c->llm_base));
    strlcpy(c->llm_model, "deepseek-chat", sizeof(c->llm_model));
    strlcpy(c->tts_base, "https://api.openai.com/v1", sizeof(c->tts_base));
    strlcpy(c->tts_model, "tts-1", sizeof(c->tts_model));
    strlcpy(c->tts_voice, "alloy", sizeof(c->tts_voice));
    strlcpy(c->system_prompt,
            "你是一个运行在智能键盘上的中文语音助手。回答简洁、口语化，控制在三句话以内。",
            sizeof(c->system_prompt));

    strlcpy(c->weather_city, "深圳", sizeof(c->weather_city));
    c->latitude = 22.5431f;
    c->longitude = 114.0579f;
    c->utc_offset_min = 8 * 60;

    c->volume = 70;
    c->mic_gain_db = 30;
    c->brightness = 80;
    c->keyboard_link = KB_LINK_WIRELESS;

    c->led_on = 1;
    c->led_mode = LED_MODE_SPECTRUM;
    c->led_brightness = 60;
    c->led_hue = 160;
    c->led_speed = 50;
    c->led_count = 100;
    c->led_sensitivity = 50;

    c->module_mode = KEYPAD_MODULE_AUTO;
    c->dock_side = KEYPAD_SIDE_RIGHT;

    c->magic = SETTINGS_MAGIC;
}

void settings_init(void)
{
    s_lock = xSemaphoreCreateMutex();

    app_config_t cfg;
    set_defaults(&cfg);
    bool loaded = false;

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READONLY, &h);
    if (err == ESP_OK) {
        uint8_t raw[sizeof(app_config_t)] = {0};
        size_t len = sizeof(raw);
        err = nvs_get_blob(h, NVS_KEY, raw, &len);
        nvs_close(h);
        if (err == ESP_OK && len == sizeof(app_config_t)) {
            app_config_t tmp;
            memcpy(&tmp, raw, sizeof(tmp));
            if (tmp.magic == SETTINGS_MAGIC) {
                cfg = tmp;
                loaded = true;
                ESP_LOGI(TAG, "loaded config v2, wifi='%s', module_mode=%u, side=%u",
                         cfg.wifi_ssid, cfg.module_mode, cfg.dock_side);
            }
        } else if (err == ESP_OK && len >= offsetof(app_config_t, module_mode) + sizeof(uint32_t)) {
            uint32_t old_magic = 0;
            memcpy(&old_magic, raw + len - sizeof(uint32_t), sizeof(old_magic));
            if (old_magic == SETTINGS_MAGIC_V1) {
                memcpy(&cfg, raw, offsetof(app_config_t, module_mode));
                cfg.module_mode = KEYPAD_MODULE_AUTO;
                cfg.dock_side = KEYPAD_SIDE_RIGHT;
                cfg.magic = SETTINGS_MAGIC;
                loaded = true;
                ESP_LOGI(TAG, "migrated HKB1 config -> HKB2, wifi='%s'", cfg.wifi_ssid);
            }
        }
    }

    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    s_cfg_slot = 0;
    s_cfg_slots[0] = cfg;
    s_cfg_slots[0].magic = SETTINGS_MAGIC;
    s_cfg = &s_cfg_slots[0];
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    if (!loaded) {
        ESP_LOGI(TAG, "using default config");
        settings_apply(&s_cfg_slots[0], true);
    }
}

const app_config_t *settings_get(void)
{
    return s_cfg;
}

void settings_apply(const app_config_t *cfg, bool save)
{
    if (cfg == NULL) {
        return;
    }
    app_config_t snapshot;
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    int next = s_cfg_slot ^ 1;
    s_cfg_slots[next] = *cfg;
    s_cfg_slots[next].magic = SETTINGS_MAGIC;
    snapshot = s_cfg_slots[next];
    s_cfg_slot = next;
    s_cfg = &s_cfg_slots[next];      /* 一次性发布，读者看到的永远是新槽 */
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }

    if (!save) {
        return;
    }
    /* 用锁内拷贝的快照写 NVS，避免与其它任务的 settings_apply 交错写坏配置 */
    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open failed: %s", esp_err_to_name(err));
        return;
    }
    err = nvs_set_blob(h, NVS_KEY, &snapshot, sizeof(snapshot));
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "save failed: %s", esp_err_to_name(err));
    }
}

void settings_factory_reset(void)
{
    app_config_t def;
    set_defaults(&def);
    settings_apply(&def, true);
    ESP_LOGW(TAG, "factory reset done");
}

void settings_set_wifi(const char *ssid, const char *pass)
{
    app_config_t c = *s_cfg;
    strlcpy(c.wifi_ssid, ssid ? ssid : "", sizeof(c.wifi_ssid));
    strlcpy(c.wifi_pass, pass ? pass : "", sizeof(c.wifi_pass));
    settings_apply(&c, true);
}
