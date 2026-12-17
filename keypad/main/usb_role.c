/*
 * USB 角色（有线 / 无线）
 *
 * P4 只有一个 USB OTG 控制器，Host 和 Device 不能同时跑，所以切换走重启：
 * 把模式写进 RTC 保留内存（软复位不清零），通知 WS63 拨 RS2227，然后 esp_restart()。
 * 重启后 app_main 读回模式，只初始化对应的那一套 USB 栈。
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_attr.h"
#include "esp_system.h"
#include "esp_log.h"

#include "lcd_ili9806.h"
#include "settings.h"
#include "usb_role.h"
#include "ws63_link.h"

static const char *TAG = "role";

#define ROLE_MAGIC 0x4B455942   /* "KEYB" */

RTC_NOINIT_ATTR static uint32_t s_role_magic;
RTC_NOINIT_ATTR static uint32_t s_role_value;

usb_role_t usb_role_get(void)
{
    if (s_role_magic != ROLE_MAGIC) {
        /* 冷启动时沿用配置里的连接方式（网页 /api/config 的 keyboard_link） */
        return settings_get()->keyboard_link == KB_LINK_WIRED ? USB_ROLE_WIRED
                                                              : USB_ROLE_WIRELESS;
    }
    return (s_role_value == USB_ROLE_WIRED) ? USB_ROLE_WIRED : USB_ROLE_WIRELESS;
}

void usb_role_switch(usb_role_t role)
{
    app_config_t cfg = *settings_get();
    cfg.keyboard_link = (role == USB_ROLE_WIRED) ? KB_LINK_WIRED : KB_LINK_WIRELESS;
    settings_apply(&cfg, true);

    s_role_value = (uint32_t)role;
    s_role_magic = ROLE_MAGIC;

    ESP_LOGW(TAG, "切换模式为%s，准备重启", role == USB_ROLE_WIRED ? "有线(HID)" : "无线(Host)");

    /* 先把屏关掉，重启时不闪 */
    lcd_backlight_set(0);

    ws63_link_set_wired(role == USB_ROLE_WIRED);
    vTaskDelay(pdMS_TO_TICKS(30));

    esp_restart();
}
