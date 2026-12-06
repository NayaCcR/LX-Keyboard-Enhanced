#include "status_led.h"
#include "usb_keys.h"
#include "voice_capture.h"
#include "esp_timer.h"

/* 状态灯颜色（沿用旧版 app_led.c）。 */
#define CAPS_LED_INDEX   80
#define NUM_LED_INDEX    81
#define COMM_LED_INDEX   82

#define CAPS_LED         0x4D4D4D   /* 白 */
#define NUM_LED          0x4D4D4D   /* 白 */

#define COMM_LED_USB     0x4D164D   /* USB 紫 */
#define COMM_LED_BLE     0x00004D   /* BLE 蓝 */
#define COMM_LED_WIFI    0x434D00   /* WiFi 黄（沿用旧版 UDP 颜色） */
#define COMM_LED_ESPNOW  0x004D00   /* ESP-NOW 绿 */
#define COMM_LED_SLE     0x2D4D4D   /* SLE 青 */
#define COMM_LED_VOICE   0x4D4D4D   /* 白（语音活动闪烁提示） */

static uint8_t s_mode;

void status_led_set_mode(uint8_t mode) { s_mode = mode; }

static void set_pixel(uint8_t pixels[BOARD_LED_COUNT][3], unsigned index, uint32_t color)
{
    pixels[index][0] = (color >> 16) & 0xFF;
    pixels[index][1] = (color >> 8) & 0xFF;
    pixels[index][2] = color & 0xFF;
}

void status_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3])
{
    /* Caps / Num 状态源：USB HID 主机 LED 报告（bit0=NumLock, bit1=CapsLock）。 */
    uint8_t leds = usb_keys_leds();
    set_pixel(pixels, CAPS_LED_INDEX, (leds & 0x02) ? CAPS_LED : 0x000000);
    set_pixel(pixels, NUM_LED_INDEX,  (leds & 0x01) ? NUM_LED  : 0x000000);

    /* 通信模式指示灯。 */
    uint32_t comm;
    switch (s_mode) {
        case 0: comm = COMM_LED_USB;    break;
        case 1: comm = COMM_LED_BLE;    break;
        case 2: comm = COMM_LED_WIFI;   break;
        case 3: comm = COMM_LED_ESPNOW; break;
        case 4: comm = COMM_LED_SLE;    break;
        default: comm = 0x000000;        break;
    }
    /* 语音录音/识别/对话时，模式灯以约 4 Hz 白闪，用户无需看串口即可感知状态。 */
    if (voice_capture_active() && ((esp_timer_get_time() / 250000) & 1)) {
        comm = COMM_LED_VOICE;
    }
    set_pixel(pixels, COMM_LED_INDEX, comm);
}
