/*
 * 板级引脚定义 —— hub_keyboard V1.0 功能版（原理图更新日期 2026-11-17）
 *
 * 主控：ESP32P4-C6 模组（鱼鹰光电）
 *   - P4 与 C6 之间：SDIO 4bit（CMD=18 CLK=19 D0=14 D1=15 D2=16 D3=17）
 *   - C6 同时管理背光 W_LED、风扇 FAN、触摸复位 TP_RST、触摸中断 TP_INT、NFC
 *   - P4 通过 ESP-Hosted 使用 C6 的 WiFi
 *
 * 屏幕：KD050FWFPA011-C009A  5.0" IPS 480x854  ILI9806
 *   16bit RGB565 + 3wire SPI 初始化（SCK 与 165D 数码管共用 GPIO3）
 *
 * 音频：ES8311(DAC) + ES7210(4ch ADC)，I2S 全双工
 * 键盘灯：WS2812 单线串行（RMT）
 * 触摸/充电/NFC：共用 I2C0
 */
#pragma once

/* ------------------------- LCD RGB565 16bit 数据线 ------------------------- */
#define LCD_PCLK_GPIO    32   /* LCD_DOTCLK */
#define LCD_HSYNC_GPIO   33   /* LCD_HSY   */
#define LCD_VSYNC_GPIO   34   /* LCD_VSY   */
#define LCD_DE_GPIO      31   /* LCD_DE    */

#define LCD_R0_GPIO      54
#define LCD_R1_GPIO      53
#define LCD_R2_GPIO      52
#define LCD_R3_GPIO      51
#define LCD_R4_GPIO      50

#define LCD_G0_GPIO      44
#define LCD_G1_GPIO      45
#define LCD_G2_GPIO      46
#define LCD_G3_GPIO      47
#define LCD_G4_GPIO      48
#define LCD_G5_GPIO      49

#define LCD_B0_GPIO      43
#define LCD_B1_GPIO      42
#define LCD_B2_GPIO      41
#define LCD_B3_GPIO      40
#define LCD_B4_GPIO      39

/* ------------------- 屏幕初始化 3-wire SPI（9bit，GPIO 模拟） ------------------- */
#define LCD_SPI_SCK_GPIO 3    /* 与 165D 数码管时钟共用 */
#define LCD_SPI_SDO_GPIO 4    /* LCD_MOSI */
#define LCD_SPI_CS_GPIO  5    /* LCD_CS   */
#define LCD_RST_GPIO     6    /* LCD_RST  */

/* 165D 数码管驱动（键盘 FPC 上的移位寄存器） */
#define DIGIT_165D_SCK_GPIO  3    /* 与 LCD_SCK 共用 */
#define DIGIT_165D_MISO_GPIO 2
#define DIGIT_165D_PL_GPIO   1
#define DIGIT_165D_CE_GPIO   13

/* ------------------------------ 背光 ------------------------------ */
/*
 * W_LED 由 C6 的 IO13 控制，P4 没有直连。
 * 设为 -1 表示由 c6_ctrl 通过 ESP-Hosted 自定义通道下发亮度；
 * 若 C6 固件未实现该命令，背光保持上电默认亮度。
 */
#define LCD_BL_GPIO      (-1)

/* ------------------------------ 电源 ------------------------------ */
#define POWER_EN_GPIO    9    /* 总电源使能：高=保持供电，低=断电 */
#define AUDIO_EN_GPIO    20   /* 音频 3V3 / PA 电源使能 */

/*
 * SW1 只做硬件开机：按下时 P_KEY 接地 -> Q5 导通 -> +5V_EN。
 * P4 启动后由 power_latch_on() 把 POWER_EN 拉高，经 Q4 保持 P_KEY 为低。
 * 关机由软件调用 power_off() 拉低 POWER_EN，不再从 SW1 读取按键。
 */

/* ------------------------------ 共享 I2C0 ------------------------------ */
/* 触摸 GT911 / BQ25895 充电管理 / FSV9522 NFC 共用 */
#define BOARD_I2C0_SCL_GPIO  8
#define BOARD_I2C0_SDA_GPIO  7

/* ------------------------------ 触摸 GT911 ------------------------------ */
#define TP_I2C_SCL_GPIO  BOARD_I2C0_SCL_GPIO
#define TP_I2C_SDA_GPIO  BOARD_I2C0_SDA_GPIO
#define TP_RST_GPIO      (-1)   /* 由 C6 IO15 控制，P4 不直连 */
#define TP_INT_GPIO      (-1)   /* 由 C6 IO14 控制，P4 轮询 I2C 状态 */

/* ------------------------------ 音频 I2C1 ------------------------------ */
/* 音频 codec 与 SMBus 共用 GPIO27/26 */
#define AUDIO_I2C_SCL_GPIO  27
#define AUDIO_I2C_SDA_GPIO  26
#define AUDIO_I2C_PORT      I2C_NUM_1

/* ------------------------------ I2S 音频 ------------------------------ */
#define I2S_MCLK_GPIO     25
#define I2S_SCLK_GPIO     21
#define I2S_LRCK_GPIO     22
#define I2S_DOUT_GPIO     23   /* P4 -> ES8311 DSDIN */
#define I2S_DIN_GPIO      24   /* ES7210 SDOUT -> P4 */
#define I2S_PORT_NUM      I2S_NUM_0

#define AUDIO_ES8311_ADDR 0x30   /* 8bit 写地址；7bit 为 0x18 */
#define AUDIO_ES7210_ADDR 0x80   /* 8bit 写地址；7bit 为 0x40 */

/* ------------------------------ 键盘灯 WS2812 ------------------------------ */
#define WS2812_DATA_GPIO  0
#define WS2812_LED_COUNT  100    /* 键盘灯珠数量，可在设置页调整 */

/* ------------------------------ 旋钮编码器 ------------------------------ */
#define KNOB_UART_TX_GPIO 10
#define KNOB_UART_RX_GPIO 11
#define KNOB_EN_GPIO      12

/* ------------------------------ C6 协处理器 ------------------------------ */
/* SDIO 引脚由 esp_hosted 配置；这里只保留复位脚（原理图上 P4 未直连 C6 EN，
 * 默认给一个空闲脚，避免误驱动 LCD_R0/GPIO54）。 */
#define C6_RESET_GPIO     36

/* C6 侧 GPIO（通过 ESP-Hosted GPIO Expander 控制） */
#define C6_GPIO_FAN       4
#define C6_GPIO_BACKLIGHT 13
#define C6_GPIO_TP_RST    15
#define C6_GPIO_TP_INT    14
#define C6_GPIO_NFC_RST   6   /* C6_IO6  -> 9522_NRSTPD */
#define C6_GPIO_NFC_INT   5   /* C6_IO5  -> 9522_INT */

/* ------------------------------ P4 调试串口 ------------------------------ */
#define P4_UART_TX_GPIO   37   /* RXD0/TXD0 经 CH342F 到 PC */
#define P4_UART_RX_GPIO   38

/* ------------------------------ 旧版 WS63(2821) 控制链路 ------------------------------ */
/* 2821 仍用于在有线/无线模式间切换 RS2227，P4 通过 SPI2 发单向命令。 */
#define WS63_SPI_SCK_GPIO   30   /* 2821_SCK  */
#define WS63_SPI_MOSI_GPIO  29   /* 2821_MOSI */
#define WS63_SPI_MISO_GPIO  28   /* 2821_MISO */
