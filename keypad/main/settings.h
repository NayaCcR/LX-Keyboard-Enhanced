#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    LED_MODE_OFF = 0,
    LED_MODE_STATIC,
    LED_MODE_BREATH,
    LED_MODE_RAINBOW,
    LED_MODE_SPECTRUM,
    LED_MODE_WAVE,
} led_mode_t;

typedef enum {
    KB_LINK_WIRELESS = 0,   /* P4 作为 USB Host，接 CH637X HUB */
    KB_LINK_WIRED = 1,      /* P4 作为 USB HID 键盘 */
} kb_link_t;

typedef enum {
    KEYPAD_MODULE_AUTO = 0,   /* 自动识别：GT911 在线为 5寸触控屏，离线为 74HC165D 机械轴座 */
    KEYPAD_MODULE_SCREEN = 1, /* 强制 5寸触控副屏模块 */
    KEYPAD_MODULE_MATRIX = 2, /* 强制 74HC165D 机械轴座矩阵模块 */
} keypad_module_mode_t;

typedef enum {
    KEYPAD_SIDE_RIGHT = 0,    /* 吸附于主键盘右侧磁吸触点（默认） */
    KEYPAD_SIDE_LEFT = 1,     /* 吸附于主键盘左侧磁吸触点 */
} keypad_dock_side_t;

typedef struct {
    /* 网络 */
    char wifi_ssid[33];
    char wifi_pass[65];
    char hostname[32];

    /* OpenAI 兼容服务 */
    char stt_base[160];
    char stt_key[160];
    char stt_model[48];
    char llm_base[160];
    char llm_key[160];
    char llm_model[48];
    char tts_base[160];
    char tts_key[160];
    char tts_model[48];
    char tts_voice[32];
    char system_prompt[320];

    /* 时间/天气 */
    char weather_city[32];
    float latitude;
    float longitude;
    int utc_offset_min;

    /* 音频/显示 */
    uint8_t volume;          /* 0-100 */
    uint8_t mic_gain_db;     /* 0-40 */
    uint8_t brightness;      /* 0-100 */
    uint8_t keyboard_link;   /* kb_link_t */

    /* 键盘灯 */
    uint8_t led_on;
    uint8_t led_mode;        /* led_mode_t */
    uint8_t led_brightness;  /* 0-100 */
    uint8_t led_hue;         /* 0-255 */
    uint8_t led_speed;       /* 0-100 */
    uint16_t led_count;
    uint8_t led_sensitivity; /* 0-100，频谱模式拾音灵敏度 */

    /* 屏幕与磁吸模块形态 */
    char bg_path[96];        /* /storage/bg.raw 或空 */
    uint8_t module_mode;     /* keypad_module_mode_t: 0=auto, 1=screen, 2=matrix */
    uint8_t dock_side;       /* keypad_dock_side_t: 0=right, 1=left */
    uint32_t magic;
} app_config_t;

#define SETTINGS_MAGIC_V1 0x484B4231  /* "HKB1" */
#define SETTINGS_MAGIC    0x484B4232  /* "HKB2" */

/** 从 NVS 加载；首次启动写入默认值 */
void settings_init(void);

/** 读取当前配置（返回内部指针，调用方只读） */
const app_config_t *settings_get(void);

/** 写回配置副本；save=true 时同步写入 NVS */
void settings_apply(const app_config_t *cfg, bool save);

/** 恢复默认值 */
void settings_factory_reset(void);

/** 便捷设置 WiFi */
void settings_set_wifi(const char *ssid, const char *pass);

#ifdef __cplusplus
}
#endif
