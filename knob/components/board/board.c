/**
 * @file board.c
 * @brief 板级 GPIO 初始化与外设使能
 *
 * 当前实现：RF 使能脚、LED 灯环电源脚。引脚定义见 board_pins.h。
 */

#include "board.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "nvs.h"

static const char *TAG = "board";

#define PWR_NVS_NAMESPACE       "lx_knob_pwr"
#define PWR_NVS_KEY_MODE        "hold_mode"
/** 离座（无主键盘心跳）且无手拧/按压操作满 10 分钟后自动释放 GPIO45 断电 */
#define STANDALONE_IDLE_OFF_US  (10LL * 60LL * 1000000LL)

static volatile board_power_hold_mode_t s_hold_mode = BOARD_PWR_HOLD_DIAL_AND_CUSTOM;
static volatile bool s_dial_active = false;
static volatile bool s_custom_active = false;
static volatile bool s_battery_low = false;
static volatile int64_t s_last_activity_us = 0;
static volatile int64_t s_last_kb_alive_us = 0;
static bool s_latch_level = false;

static void board_load_hold_mode_nvs(void)
{
    nvs_handle_t h;
    if (nvs_open(PWR_NVS_NAMESPACE, NVS_READONLY, &h) == ESP_OK) {
        uint8_t m = 0;
        if (nvs_get_u8(h, PWR_NVS_KEY_MODE, &m) == ESP_OK && m < (uint8_t)BOARD_PWR_HOLD_MODE_COUNT) {
            s_hold_mode = (board_power_hold_mode_t)m;
        }
        nvs_close(h);
    }
}

/** @brief 配置电源自锁 GPIO45 与 LED 电源 GPIO，默认不自锁（随键盘关机） */
esp_err_t board_init(void)
{
    gpio_config_t rf_cfg = {
        .pin_bit_mask = 1ULL << BOARD_RF_ENABLE_PIN,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&rf_cfg));
    board_set_rf_enable(false);

    gpio_config_t led_pwr_cfg = {
        .pin_bit_mask = 1ULL << BOARD_LED_RING_PIN_PWR,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&led_pwr_cfg));
    gpio_set_level(BOARD_LED_RING_PIN_PWR, 0);

    int64_t now_us = esp_timer_get_time();
    s_last_activity_us = now_us;
    s_last_kb_alive_us = now_us;
    board_load_hold_mode_nvs();
    board_power_refresh_latch();

    ESP_LOGI(TAG, "Board GPIO initialized (power hold mode=%d)", (int)s_hold_mode);
    return ESP_OK;
}

void board_set_rf_enable(bool enable)
{
    s_latch_level = enable;
    gpio_set_level(BOARD_RF_ENABLE_PIN, enable ? 1 : 0);
}

board_power_hold_mode_t board_power_get_hold_mode(void)
{
    return s_hold_mode;
}

void board_power_set_hold_mode(board_power_hold_mode_t mode, bool save_nvs)
{
    if ((unsigned)mode >= (unsigned)BOARD_PWR_HOLD_MODE_COUNT) {
        mode = BOARD_PWR_HOLD_DIAL_ONLY;
    }
    s_hold_mode = mode;
    s_last_activity_us = esp_timer_get_time();
    if (save_nvs) {
        nvs_handle_t h;
        if (nvs_open(PWR_NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
            (void)nvs_set_u8(h, PWR_NVS_KEY_MODE, (uint8_t)mode);
            (void)nvs_commit(h);
            nvs_close(h);
        }
    }
    board_power_refresh_latch();
    ESP_LOGI(TAG, "Power hold mode -> %d (saved=%d)", (int)mode, save_nvs ? 1 : 0);
}

void board_power_set_dial_active(bool dial_active)
{
    s_dial_active = dial_active;
    if (dial_active) {
        s_last_activity_us = esp_timer_get_time();
    }
    board_power_refresh_latch();
}

void board_power_set_custom_active(bool custom_active)
{
    s_custom_active = custom_active;
    if (custom_active) {
        s_last_activity_us = esp_timer_get_time();
    }
    board_power_refresh_latch();
}

void board_power_set_battery_low(bool battery_low)
{
    s_battery_low = battery_low;
    board_power_refresh_latch();
}

void board_power_note_activity(void)
{
    s_last_activity_us = esp_timer_get_time();
}

void board_power_note_kb_alive(void)
{
    s_last_kb_alive_us = esp_timer_get_time();
}

void board_power_refresh_latch(void)
{
    int64_t now_us = esp_timer_get_time();
    int64_t latest_us = (s_last_activity_us > s_last_kb_alive_us) ? s_last_activity_us : s_last_kb_alive_us;
    bool idle_expired = (now_us - latest_us) >= STANDALONE_IDLE_OFF_US;

    bool want_hold = false;
    if (!s_battery_low) {
        switch (s_hold_mode) {
        case BOARD_PWR_HOLD_DIAL_ONLY:
            want_hold = s_dial_active && !idle_expired;
            break;
        case BOARD_PWR_HOLD_DIAL_AND_CUSTOM:
            want_hold = (s_dial_active || s_custom_active) && !idle_expired;
            break;
        case BOARD_PWR_HOLD_IDLE_10M:
            want_hold = !idle_expired;
            break;
        case BOARD_PWR_HOLD_FOLLOW_KB:
        default:
            want_hold = false;
            break;
        }
    }

    if (want_hold != s_latch_level) {
        board_set_rf_enable(want_hold);
        ESP_LOGI(TAG, "Battery power latch GPIO45 -> %d (mode=%d dial=%d idle_exp=%d low=%d)",
                 want_hold ? 1 : 0, (int)s_hold_mode, s_dial_active ? 1 : 0,
                 idle_expired ? 1 : 0, s_battery_low ? 1 : 0);
    }
}

bool board_power_is_standalone(void)
{
    int64_t now_us = esp_timer_get_time();
    return (now_us - s_last_kb_alive_us) > 3500000LL;
}

uint32_t board_power_idle_ms(void)
{
    int64_t diff = esp_timer_get_time() - s_last_activity_us;
    if (diff < 0) return 0;
    return (uint32_t)(diff / 1000LL);
}
