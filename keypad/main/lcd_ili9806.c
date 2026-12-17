/*
 * ILI9806 + RGB 面板驱动（480x854）
 *
 * 要点（来自屏厂 KD050FWFPA011-C009A 资料）：
 *  1. 进 RGB 模式前必须用 3-wire 9bit SPI 把 ILI9806 初始化好；
 *  2. 之后由 ESP32-P4 的 LCD_CAM 以 16bit RGB565 持续刷屏；
 *  3. PCLK 29MHz，porch 4/30/18 + 4/30/20 => 532*908*60 ≈ 29MHz。
 */
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"

#include "board_pins.h"
#include "c6_ctrl.h"
#include "lcd_ili9806.h"

static const char *TAG = "lcd";

#define LCD_PCLK_HZ (29 * 1000 * 1000)

/* ------------------------------------------------------------------ */
/*                     3-wire 9bit SPI（软件模拟）                      */
/* ------------------------------------------------------------------ */
/* 9bit 传输：第 1 个 bit 为 0 表示命令，为 1 表示数据，随后 8bit 为有效数据 */

static void lcd_spi_write9(bool is_data, uint8_t value)
{
    gpio_set_level(LCD_SPI_CS_GPIO, 0);
    gpio_set_level(LCD_SPI_SCK_GPIO, 0);
    gpio_set_level(LCD_SPI_SDO_GPIO, is_data ? 1 : 0);
    gpio_set_level(LCD_SPI_SCK_GPIO, 1);

    for (int i = 0; i < 8; i++) {
        gpio_set_level(LCD_SPI_SCK_GPIO, 0);
        gpio_set_level(LCD_SPI_SDO_GPIO, (value & 0x80) ? 1 : 0);
        gpio_set_level(LCD_SPI_SCK_GPIO, 1);
        value <<= 1;
        esp_rom_delay_us(1);
    }
    gpio_set_level(LCD_SPI_CS_GPIO, 1);
    esp_rom_delay_us(1);
}

static inline void lcd_write_cmd(uint8_t cmd) { lcd_spi_write9(false, cmd); }
static inline void lcd_write_data(uint8_t data) { lcd_spi_write9(true, data); }

/* ------------------------------------------------------------------ */
/*                          屏厂初始化序列                             */
/* ------------------------------------------------------------------ */
typedef struct {
    uint8_t cmd;
    uint8_t len;
    uint8_t data[5];
    uint16_t delay_ms;
} lcd_init_cmd_t;

static const lcd_init_cmd_t s_init_cmds[] = {
    /* ---- Page 1 ---- */
    {0xFF, 5, {0xFF, 0x98, 0x06, 0x04, 0x01}, 0},
    {0x08, 1, {0x10}, 0},
    {0x20, 1, {0x00}, 0},   /* DE/VSYNC 模式 */
    {0x21, 1, {0x01}, 0},   /* DE = 1 Active */
    {0x30, 1, {0x01}, 0},   /* 分辨率 480x854 */
    {0x31, 1, {0x00}, 0},   /* 2-dot 反转 */
    {0x40, 1, {0x16}, 0},
    {0x41, 1, {0x33}, 0},
    {0x42, 1, {0x03}, 0},
    {0x43, 1, {0x09}, 0},
    {0x44, 1, {0x06}, 0},
    {0x50, 1, {0x88}, 0},
    {0x51, 1, {0x88}, 0},
    {0x52, 1, {0x00}, 0},
    {0x53, 1, {0x49}, 0},
    {0x55, 1, {0x49}, 0},
    {0x60, 1, {0x07}, 0},
    {0x61, 1, {0x00}, 0},
    {0x62, 1, {0x07}, 0},
    {0x63, 1, {0x00}, 0},
    /* ---- Gamma 正 ---- */
    {0xA0, 1, {0x00}, 0},
    {0xA1, 1, {0x09}, 0},
    {0xA2, 1, {0x11}, 0},
    {0xA3, 1, {0x0B}, 0},
    {0xA4, 1, {0x05}, 0},
    {0xA5, 1, {0x08}, 0},
    {0xA6, 1, {0x06}, 0},
    {0xA7, 1, {0x04}, 0},
    {0xA8, 1, {0x09}, 0},
    {0xA9, 1, {0x0C}, 0},
    {0xAA, 1, {0x15}, 0},
    {0xAB, 1, {0x08}, 0},
    {0xAC, 1, {0x0F}, 0},
    {0xAD, 1, {0x12}, 0},
    {0xAE, 1, {0x09}, 0},
    {0xAF, 1, {0x00}, 0},
    /* ---- Gamma 负 ---- */
    {0xC0, 1, {0x00}, 0},
    {0xC1, 1, {0x09}, 0},
    {0xC2, 1, {0x10}, 0},
    {0xC3, 1, {0x0C}, 0},
    {0xC4, 1, {0x05}, 0},
    {0xC5, 1, {0x08}, 0},
    {0xC6, 1, {0x06}, 0},
    {0xC7, 1, {0x04}, 0},
    {0xC8, 1, {0x08}, 0},
    {0xC9, 1, {0x0C}, 0},
    {0xCA, 1, {0x14}, 0},
    {0xCB, 1, {0x08}, 0},
    {0xCC, 1, {0x0F}, 0},
    {0xCD, 1, {0x11}, 0},
    {0xCE, 1, {0x09}, 0},
    {0xCF, 1, {0x00}, 0},

    /* ---- Page 6：GIP timing ---- */
    {0xFF, 5, {0xFF, 0x98, 0x06, 0x04, 0x06}, 0},
    {0x00, 1, {0x20}, 0},
    {0x01, 1, {0x0A}, 0},
    {0x02, 1, {0x00}, 0},
    {0x03, 1, {0x00}, 0},
    {0x04, 1, {0x01}, 0},
    {0x05, 1, {0x01}, 0},
    {0x06, 1, {0x98}, 0},
    {0x07, 1, {0x06}, 0},
    {0x08, 1, {0x01}, 0},
    {0x09, 1, {0x80}, 0},
    {0x0A, 1, {0x00}, 0},
    {0x0B, 1, {0x00}, 0},
    {0x0C, 1, {0x01}, 0},
    {0x0D, 1, {0x01}, 0},
    {0x0E, 1, {0x05}, 0},
    {0x0F, 1, {0x00}, 0},
    {0x10, 1, {0xF0}, 0},
    {0x11, 1, {0xF4}, 0},
    {0x12, 1, {0x01}, 0},
    {0x13, 1, {0x00}, 0},
    {0x14, 1, {0x00}, 0},
    {0x15, 1, {0xC0}, 0},
    {0x16, 1, {0x08}, 0},
    {0x17, 1, {0x00}, 0},
    {0x18, 1, {0x00}, 0},
    {0x19, 1, {0x00}, 0},
    {0x1A, 1, {0x00}, 0},
    {0x1B, 1, {0x00}, 0},
    {0x1C, 1, {0x00}, 0},
    {0x1D, 1, {0x00}, 0},
    {0x20, 1, {0x01}, 0},
    {0x21, 1, {0x23}, 0},
    {0x22, 1, {0x45}, 0},
    {0x23, 1, {0x67}, 0},
    {0x24, 1, {0x01}, 0},
    {0x25, 1, {0x23}, 0},
    {0x26, 1, {0x45}, 0},
    {0x27, 1, {0x67}, 0},
    {0x30, 1, {0x11}, 0},
    {0x31, 1, {0x11}, 0},
    {0x32, 1, {0x00}, 0},
    {0x33, 1, {0xEE}, 0},
    {0x34, 1, {0xFF}, 0},
    {0x35, 1, {0xBB}, 0},
    {0x36, 1, {0xAA}, 0},
    {0x37, 1, {0xDD}, 0},
    {0x38, 1, {0xCC}, 0},
    {0x39, 1, {0x66}, 0},
    {0x3A, 1, {0x77}, 0},
    {0x3B, 1, {0x22}, 0},
    {0x3C, 1, {0x22}, 0},
    {0x3D, 1, {0x22}, 0},
    {0x3E, 1, {0x22}, 0},
    {0x3F, 1, {0x22}, 0},
    {0x40, 1, {0x22}, 0},

    /* ---- Page 7：GIP timing ---- */
    {0xFF, 5, {0xFF, 0x98, 0x06, 0x04, 0x07}, 0},
    {0x17, 1, {0x22}, 0},
    {0x02, 1, {0x77}, 0},
    {0x26, 1, {0xB2}, 0},

    /* ---- Page 0：正常命令 ---- */
    {0xFF, 5, {0xFF, 0x98, 0x06, 0x04, 0x00}, 0},
    {0x3A, 1, {0x50}, 0},   /* 16bit/pixel */
    /* 与供应商 initi() 保持一致：初始化末尾直接 Sleep Out + Display On */
    {0x11, 0, {0}, 120},    /* Sleep out */
    {0x29, 0, {0}, 25},     /* Display on */
};

/* ------------------------------------------------------------------ */
/*                              背光                                  */
/* ------------------------------------------------------------------ */
#if LCD_BL_GPIO >= 0
#define BL_LEDC_TIMER    LEDC_TIMER_0
#define BL_LEDC_CHANNEL  LEDC_CHANNEL_0
#define BL_LEDC_MODE     LEDC_LOW_SPEED_MODE
#define BL_LEDC_DUTY_RES LEDC_TIMER_10_BIT
#define BL_LEDC_MAX_DUTY ((1 << 10) - 1)

static void backlight_init(void)
{
    ledc_timer_config_t timer = {
        .speed_mode = BL_LEDC_MODE,
        .duty_resolution = BL_LEDC_DUTY_RES,
        .timer_num = BL_LEDC_TIMER,
        .freq_hz = 20000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&timer));

    ledc_channel_config_t ch = {
        .gpio_num = LCD_BL_GPIO,
        .speed_mode = BL_LEDC_MODE,
        .channel = BL_LEDC_CHANNEL,
        .intr_type = LEDC_INTR_DISABLE,
        .timer_sel = BL_LEDC_TIMER,
        .duty = 0,
        .hpoint = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&ch));
}

void lcd_backlight_set(uint8_t percent)
{
    if (percent > 100) {
        percent = 100;
    }
    uint32_t duty = BL_LEDC_MAX_DUTY * percent / 100;
    ledc_set_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL, duty);
    ledc_update_duty(BL_LEDC_MODE, BL_LEDC_CHANNEL);
}
#else
/* 背光 W_LED 接在 C6 的 IO13 上，P4 只能通过 ESP-Hosted 自定义通道请求 C6 调光 */
static void backlight_init(void) {}

void lcd_backlight_set(uint8_t percent)
{
    c6_ctrl_set_backlight(percent);
}
#endif


/* ------------------------------------------------------------------ */
/*                            面板初始化                               */
/* ------------------------------------------------------------------ */
static void lcd_hw_reset(void)
{
    gpio_config_t io = {
        .pin_bit_mask = (1ULL << LCD_RST_GPIO) | (1ULL << LCD_SPI_CS_GPIO) |
                        (1ULL << LCD_SPI_SCK_GPIO) | (1ULL << LCD_SPI_SDO_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    ESP_ERROR_CHECK(gpio_config(&io));

    gpio_set_level(LCD_SPI_CS_GPIO, 1);
    gpio_set_level(LCD_SPI_SCK_GPIO, 0);

    gpio_set_level(LCD_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(1));
    gpio_set_level(LCD_RST_GPIO, 0);
    vTaskDelay(pdMS_TO_TICKS(10));
    gpio_set_level(LCD_RST_GPIO, 1);
    vTaskDelay(pdMS_TO_TICKS(200));
}

static void lcd_send_init_sequence(void)
{
    for (size_t i = 0; i < sizeof(s_init_cmds) / sizeof(s_init_cmds[0]); i++) {
        const lcd_init_cmd_t *c = &s_init_cmds[i];
        lcd_write_cmd(c->cmd);
        for (int j = 0; j < c->len; j++) {
            lcd_write_data(c->data[j]);
        }
        if (c->delay_ms) {
            vTaskDelay(pdMS_TO_TICKS(c->delay_ms));
        }
    }
    ESP_LOGI(TAG, "ILI9806 init sequence done (%d cmds)",
             (int)(sizeof(s_init_cmds) / sizeof(s_init_cmds[0])));
}

esp_err_t lcd_ili9806_init(esp_lcd_panel_handle_t *out_panel)
{
    ESP_RETURN_ON_FALSE(out_panel != NULL, ESP_ERR_INVALID_ARG, TAG, "null out_panel");

    /* 165D 数码管驱动和 LCD 共用 SCK(GPIO3)，先把它片选拉高，免得被初始化数据误写 */
    gpio_config_t digit_ce = {
        .pin_bit_mask = 1ULL << DIGIT_165D_CE_GPIO,
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&digit_ce);
    gpio_set_level(DIGIT_165D_CE_GPIO, 1);

    backlight_init();
    lcd_backlight_set(0);

    lcd_hw_reset();
    lcd_send_init_sequence();

    esp_lcd_rgb_panel_config_t cfg = {
        .clk_src = LCD_CLK_SRC_PLL160M,
        .timings = {
            .pclk_hz = LCD_PCLK_HZ,
            .h_res = LCD_H_RES,
            .v_res = LCD_V_RES,
            .hsync_pulse_width = 4,
            .hsync_back_porch = 30,
            .hsync_front_porch = 18,
            .vsync_pulse_width = 4,
            .vsync_back_porch = 30,
            .vsync_front_porch = 20,
            .flags = {
                .pclk_active_neg = 1,   /* 数据在 PCLK 下降沿输出，屏在上升沿采样 */
            },
        },
        .data_width = 16,
        .bits_per_pixel = 16,
        /* 双帧缓冲：UI 在后台缓冲绘制，画完再切换，消除扫描期撕裂 */
        .num_fbs = 2,
        .bounce_buffer_size_px = 0,
        .psram_trans_align = 64,
        .hsync_gpio_num = LCD_HSYNC_GPIO,
        .vsync_gpio_num = LCD_VSYNC_GPIO,
        .de_gpio_num = LCD_DE_GPIO,
        .pclk_gpio_num = LCD_PCLK_GPIO,
        .disp_gpio_num = -1,
        .data_gpio_nums = {
            LCD_B0_GPIO, LCD_B1_GPIO, LCD_B2_GPIO, LCD_B3_GPIO, LCD_B4_GPIO,
            LCD_G0_GPIO, LCD_G1_GPIO, LCD_G2_GPIO, LCD_G3_GPIO, LCD_G4_GPIO, LCD_G5_GPIO,
            LCD_R0_GPIO, LCD_R1_GPIO, LCD_R2_GPIO, LCD_R3_GPIO, LCD_R4_GPIO,
        },
        .flags = {
            .fb_in_psram = 1,
        },
    };

    esp_lcd_panel_handle_t panel = NULL;
    ESP_RETURN_ON_ERROR(esp_lcd_new_rgb_panel(&cfg, &panel), TAG, "new rgb panel failed");
    ESP_RETURN_ON_ERROR(esp_lcd_panel_init(panel), TAG, "panel init failed");

    *out_panel = panel;
    ESP_LOGI(TAG, "RGB panel ready: %dx%d @ %dHz", LCD_H_RES, LCD_V_RES, LCD_PCLK_HZ);
    return ESP_OK;
}
