/*
 * P4 <-> WS63(HI2821) 控制链路
 *
 * 原理图 SPI2：GPIO30 = 2821_SCK，GPIO29 = 2821_MOSI，GPIO28 = 2821_MISO。
 * RS2227_S2（U9/U12 的 S 脚）由 WS63 的 IO13(27 脚) 驱动，所以「有线 / 无线」
 * 必须由 WS63 切换，P4 只能发命令请求。
 *
 * 板上没有 CS 线，因此 WS63 侧不用硬件 SPI 从机，改成 GPIO 中断按位软解码：
 * SCK 上升沿采样 MOSI，32 位移位窗匹配下面的帧。P4 侧因此把时钟降到 10 kHz，
 * 并且每 500ms 重发一次当前模式（WS63 重启 / 干扰丢帧后能自愈）。
 *
 * 命令帧（4 字节，MSB first，SPI mode 0）：
 *   [0] 0xA5  帧头
 *   [1] 0x01  命令：USB 通路
 *   [2] 0x00 = 有线，0x01 = 无线
 *   [3] 校验 = 0xA5 ^ 0x01 ^ [2]
 *
 * 单向发送：MISO 不再使用，不回读应答。
 */
#include "esp_log.h"
#include "driver/spi_master.h"
#include "board_pins.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "ws63_link.h"

static const char *TAG = "ws63";

#define WS63_SPI_HOST          SPI2_HOST
#define WS63_SPI_CLOCK_HZ      10000   /* WS63 用 GPIO 软解码，必须慢 */
#define WS63_RESEND_PERIOD_MS  500

static spi_device_handle_t s_dev;
static SemaphoreHandle_t s_lock;
static bool s_ready;

static volatile bool s_desired_valid;
static volatile bool s_desired_wired;

static bool ws63_send_frame(bool wired)
{
    if (!s_ready) {
        return false;
    }

    uint8_t mode = wired ? 0x00 : 0x01;
    uint8_t frame[4] = { 0xA5, 0x01, mode, (uint8_t)(0xA5 ^ 0x01 ^ mode) };

    spi_transaction_t t = {
        .length = sizeof(frame) * 8,
        .tx_buffer = frame,
    };
    /* 重发任务和 UI/网页线程都会调用，polling 传输本身不加锁，这里串行化 */
    if (s_lock) {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
    esp_err_t err = spi_device_polling_transmit(s_dev, &t);
    if (s_lock) {
        xSemaphoreGive(s_lock);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "通知 WS63 失败");
        return false;
    }
    return true;
}

static void ws63_resend_task(void *arg)
{
    (void)arg;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(WS63_RESEND_PERIOD_MS));
        if (s_desired_valid) {
            ws63_send_frame(s_desired_wired);
        }
    }
}

void ws63_link_init(void)
{
    if (s_lock == NULL) {
        s_lock = xSemaphoreCreateMutex();
    }

    spi_bus_config_t bus = {
        .mosi_io_num = WS63_SPI_MOSI_GPIO,
        .miso_io_num = -1,
        .sclk_io_num = WS63_SPI_SCK_GPIO,
        .quadwp_io_num = -1,
        .quadhd_io_num = -1,
        .max_transfer_sz = 16,
    };

    esp_err_t err = spi_bus_initialize(WS63_SPI_HOST, &bus, SPI_DMA_CH_AUTO);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SPI2 初始化失败: %s", esp_err_to_name(err));
        return;
    }

    spi_device_interface_config_t dev = {
        .clock_speed_hz = WS63_SPI_CLOCK_HZ,
        .mode = 0,
        .spics_io_num = -1,
        .queue_size = 1,
    };
    err = spi_bus_add_device(WS63_SPI_HOST, &dev, &s_dev);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "SPI2 添加设备失败: %s", esp_err_to_name(err));
        return;
    }
    s_ready = true;
    ESP_LOGI(TAG, "SPI2 就绪 (SCK=GPIO%d MOSI=GPIO%d, %d Hz)",
             WS63_SPI_SCK_GPIO, WS63_SPI_MOSI_GPIO, WS63_SPI_CLOCK_HZ);

    xTaskCreate(ws63_resend_task, "ws63_resend", 3072, NULL, 3, NULL);
}

bool ws63_link_set_wired(bool wired)
{
    s_desired_wired = wired;
    s_desired_valid = true;

    bool ok = ws63_send_frame(wired);
    if (ok) {
        ESP_LOGI(TAG, "已通知 WS63：切换为%s模式", wired ? "有线" : "无线");
    }
    return ok;
}
