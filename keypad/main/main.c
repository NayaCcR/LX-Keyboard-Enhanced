/*
 * Hub Keyboard 主固件
 *
 * 功能：
 *   - 5.0" 480x854 RGB 屏 + GT911 触摸，自绘 UI
 *   - ES8311/ES7210 音频：语音对话（STT -> LLM -> TTS）、麦克风频谱灯
 *   - WS2812 键盘灯（常亮/呼吸/彩虹/频谱/波浪）
 *   - USB Host：CH637X HUB 下游设备枚举、U 盘挂载
 *   - USB Device：有线模式 HID 键盘
 *   - ESP32-P4 + C6：WiFi（ESP-Hosted）、HTTP 配置页、WebSocket 上位机接口
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs_flash.h"

#include "audio_codec.h"
#include "board.h"
#include "board_pins.h"
#include "c6_ctrl.h"
#include "keypad_module.h"
#include "lcd_ili9806.h"
#include "macro.h"
#include "pc_stats.h"
#include "power.h"
#include "settings.h"
#include "spectrum.h"
#include "storage.h"
#include "touch_gt911.h"
#include "ui.h"
#include "usb_hid.h"
#include "usb_monitor.h"
#include "usb_msc.h"
#include "usb_role.h"
#include "voice_ai.h"
#include "weather.h"
#include "web_server.h"
#include "wifi_manager.h"
#include "ws63_link.h"

static const char *TAG = "app";

static void net_task(void *arg)
{
    (void)arg;
    esp_err_t err = wifi_manager_start();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "WiFi 初始化失败，继续离线运行");
    }

    /* wifi_manager_start() 里 C6 GPIO 扩展就绪后 TP_RST 才真正拉高，
     * 若启动时没探测到触摸，这里在 C6 就绪后重试几次。 */
    for (int i = 0; i < 5 && !gt911_ready(); i++) {
        if (gt911_init() == ESP_OK) {
            ESP_LOGI(TAG, "GT911 在 C6 就绪后初始化成功");
            keypad_module_notify_config_changed();
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(2000));
    }

    web_server_start();
    weather_init();
    vTaskDelete(NULL);
}

void app_main(void)
{
    /* 最关键的一步：锁住总电源 */
    power_latch_on();
    power_key_start();

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    settings_init();
    storage_init();
    board_init();

    ESP_LOGI(TAG, "=== Hub Keyboard boot ===");

    /* 屏幕 */
    esp_lcd_panel_handle_t panel = NULL;
    err = lcd_ili9806_init(&panel);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "LCD 初始化失败: %s", esp_err_to_name(err));
    }

    /* 触摸 */
    if (gt911_init() != ESP_OK) {
        ESP_LOGW(TAG, "GT911 触摸初始化失败，C6 就绪后重试");
    }

    /* 音频 / 语音 / 频谱 */
    if (audio_init() == ESP_OK) {
        audio_set_mic_gain(settings_get()->mic_gain_db);
    } else {
        ESP_LOGW(TAG, "音频初始化失败，语音功能不可用");
    }
    spectrum_init();
    voice_init();
    pc_stats_init();
    macro_init();
    keypad_module_init();

    /* USB：有线 HID 或 无线 Host */
    usb_role_t role = usb_role_get();
    ESP_LOGI(TAG, "USB 模式: %s", role == USB_ROLE_WIRED ? "有线 HID" : "无线 Host");
    ws63_link_init();
    ws63_link_set_wired(role == USB_ROLE_WIRED);

    if (role == USB_ROLE_WIRED) {
        if (usb_hid_install() != ESP_OK) {
            ESP_LOGE(TAG, "TinyUSB HID 启动失败");
        }
    } else {
        if (usb_monitor_start() == ESP_OK) {
            usb_msc_start();
        } else {
            ESP_LOGW(TAG, "USB Host 启动失败，HUB 功能不可用");
        }
    }

    /* UI 先起来，网络在后台初始化 */
    if (panel) {
        ui_init(panel);
    }

    xTaskCreate(net_task, "net", 8192, NULL, 4, NULL);

    ESP_LOGI(TAG, "boot complete");
}
