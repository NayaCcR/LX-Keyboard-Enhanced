/* Board wiring and SPI timing checked against the schematic and old BSP only. */
#include <stdio.h>
#include <string.h>
#include <stdatomic.h>
#include "board.h"
#include "battery_led.h"
#include "status_led.h"
#include "touch_bar.h"
#include "activation_ui.h"
#include "power_policy.h"
#include "bsp_sw6224.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/spi_master.h"
#include "driver/uart.h"
#include "esp_check.h"
#include "esp_log.h"
#include "esp_rom_sys.h"
#include "esp_timer.h"
#include "led_strip.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

/* 临时标定：1 = 每 8 颗灯一组依次点亮，用于建立灯珠序号与键位映射。 */
#define BOARD_LED_CALIBRATION 0

static spi_device_handle_t s_scan;
static i2c_master_bus_handle_t s_audio_bus, s_power_bus;
static i2c_master_dev_handle_t s_ina;
static board_hw_version_t s_hw = BOARD_HW_V0_INA219;
static led_strip_handle_t s_led;
static SemaphoreHandle_t s_led_lock;
static SemaphoreHandle_t s_knob_lock;
static SemaphoreHandle_t s_power_lock;
static atomic_bool s_knob_on=true;
static bool s_led_powered;
/* Match the reference: 10 s dark, 1.5 s up, 1.5 s down, 50% peak.
 * Controls' existing 20 ms tick updates hardware PWM; no fade ISR or task. */
#define SIDE_WAIT_US 10000000LL
#define SIDE_HALF_US 1500000LL
#define SIDE_PERIOD_US (SIDE_WAIT_US+2*SIDE_HALF_US)
#define SIDE_MAX_DUTY 512U
static bool s_side_ready,s_side_allowed;
static int64_t s_side_epoch;
static unsigned s_side_duty,s_side_phase_ms,s_side_errors;
static esp_err_t s_side_result;
static const char *TAG = "board";

static esp_err_t output(int pin, int level, bool open_drain)
{
    gpio_set_level(pin, level);
    const gpio_config_t config = {.pin_bit_mask=1ULL<<pin,
        .mode=open_drain?GPIO_MODE_OUTPUT_OD:GPIO_MODE_OUTPUT};
    return gpio_config(&config);
}
static esp_err_t i2c_bus(int port, int sda, int scl, i2c_master_bus_handle_t *handle)
{
    i2c_master_bus_config_t config = {.i2c_port=port, .sda_io_num=sda, .scl_io_num=scl,
        .clk_source=I2C_CLK_SRC_DEFAULT, .glitch_ignore_cnt=7, .flags.enable_internal_pullup=true};
    return i2c_new_master_bus(&config, handle);
}
/* 电源 I2C 与磁吸小键盘共用 GPIO40/41（来自清秋）：
 * 若外设接线 SDA/SCL 反接，先用默认方向探测电源芯片（V1=SW6224@0x3C / V0=INA219@0x40），
 * 未探测到时自动交换 SDA/SCL 重建总线校正方向。 */
static esp_err_t power_i2c_init(void)
{
    /* 磁吸小键盘从机 FIFO 为空时主读 2ms 超时属正常轮询，静默底层驱动错误刷屏以免阻塞 115200 串口。 */
    esp_log_level_set("i2c.master", ESP_LOG_NONE);
    const int sda = PIN_POWER_SDA, scl = PIN_POWER_SCL;
    esp_err_t err = i2c_bus(0, sda, scl, &s_power_bus);
    if (err != ESP_OK) {
        return err;
    }
    if (i2c_master_probe(s_power_bus, SW6224_ADDR, 50) == ESP_OK ||
        i2c_master_probe(s_power_bus, 0x40, 50) == ESP_OK) {
        return ESP_OK;
    }
    i2c_del_master_bus(s_power_bus);
    s_power_bus = NULL;
    err = i2c_bus(0, scl, sda, &s_power_bus);
    if (err != ESP_OK) {
        return err;
    }
    if (i2c_master_probe(s_power_bus, SW6224_ADDR, 50) == ESP_OK ||
        i2c_master_probe(s_power_bus, 0x40, 50) == ESP_OK) {
        printf("LX_I2C power SDA/SCL auto-swapped\n");
        return ESP_OK;
    }
    i2c_del_master_bus(s_power_bus);
    s_power_bus = NULL;
    return i2c_bus(0, sda, scl, &s_power_bus);
}
static void side_led_init(void)
{
    const ledc_timer_config_t timer={.speed_mode=LEDC_LOW_SPEED_MODE,
        .duty_resolution=LEDC_TIMER_10_BIT,.timer_num=LEDC_TIMER_1,
        .freq_hz=1000,.clk_cfg=LEDC_AUTO_CLK};
    const ledc_channel_config_t channel={.gpio_num=PIN_SIDE_LED,
        .speed_mode=LEDC_LOW_SPEED_MODE,.channel=LEDC_CHANNEL_0,
        .timer_sel=LEDC_TIMER_1,.duty=0,.hpoint=0};
    s_side_result=ledc_timer_config(&timer);
    if(s_side_result==ESP_OK)s_side_result=ledc_channel_config(&channel);
    s_side_ready=s_side_result==ESP_OK;
    if(!s_side_ready) {
        s_side_errors++;gpio_reset_pin(PIN_SIDE_LED);output(PIN_SIDE_LED,0,false);
        /* Optional lighting must not prevent normal typing from starting. */
        printf("LX_SIDE_LED init=%s gpio=42\n",esp_err_to_name(s_side_result));
    }
}
/* All runtime LEDC writes share the existing lighting mutex. */
static void side_led_duty(unsigned duty)
{
    if(!s_side_ready || (s_side_duty==duty && s_side_result==ESP_OK))return;
    s_side_result=ledc_set_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0,duty);
    if(s_side_result==ESP_OK)s_side_result=ledc_update_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0);
    if(s_side_result==ESP_OK)s_side_duty=duty;else s_side_errors++;
}
static void side_led_off(void)
{
    s_side_allowed=false;s_side_epoch=0;s_side_phase_ms=0;side_led_duty(0);
}
void board_side_led_tick(void)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(20))!=pdTRUE)return;
    if(!s_side_ready || power_policy_dark() || power_policy_shutting_down() || battery_led_blocked() || battery_led_low_cutoff()) {
        side_led_off();
    } else {
        int64_t now=esp_timer_get_time();
        if(!s_side_allowed) { s_side_epoch=now;s_side_allowed=true; }
        int64_t phase=(now-s_side_epoch)%SIDE_PERIOD_US;
        s_side_phase_ms=(unsigned)(phase/1000);
        unsigned duty=0;
        if(phase>=SIDE_WAIT_US) {
            int64_t ramp=phase-SIDE_WAIT_US;
            duty=(unsigned)(SIDE_MAX_DUTY*(ramp<=SIDE_HALF_US?ramp:2*SIDE_HALF_US-ramp)/SIDE_HALF_US);
        }
        side_led_duty(duty);
    }
    xSemaphoreGive(s_led_lock);
}
void board_side_led_stats(void)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(200))!=pdTRUE) {
        puts("LX_SIDE_LED busy=1");return;
    }
    bool ready=s_side_ready,allowed=s_side_allowed;
    unsigned duty=s_side_duty,phase=s_side_phase_ms,errors=s_side_errors;
    unsigned hardware=ready?ledc_get_duty(LEDC_LOW_SPEED_MODE,LEDC_CHANNEL_0):0;
    esp_err_t rc=s_side_result;xSemaphoreGive(s_led_lock);
    printf("LX_SIDE_LED gpio=42 ready=%u allowed=%u duty=%u hw_duty=%u max_duty=512 phase_ms=%u wait_ms=10000 half_ms=1500 period_ms=13000 pwm_hz=1000 errors=%u result=%s visual=not_measured\n",
        ready,allowed,duty,hardware,phase,errors,esp_err_to_name(rc));
}
esp_err_t board_init(bool usb_host)
{
    ESP_RETURN_ON_ERROR(output(PIN_POWER,1,false),TAG,"power");
    ESP_RETURN_ON_ERROR(output(PIN_KNOB_POWER,0,false),TAG,"knob power");
    ESP_RETURN_ON_ERROR(gpio_input_enable(PIN_KNOB_POWER),TAG,"knob readback");
    ESP_RETURN_ON_ERROR(output(PIN_AUDIO_POWER_OFF,1,false),TAG,"mute");
    ESP_RETURN_ON_ERROR(gpio_input_enable(PIN_AUDIO_POWER_OFF),TAG,"mute readback");
    /* Keep ESP32-S3 USB isolated from FE1.1s Hub (GPIO4=1, GPIO6=1) during boot
     * so ROM USB_SERIAL_JTAG D+ pull-up never triggers a premature hub descriptor
     * request (Windows Code 43). Main flips GPIO4=0 only after TinyUSB is ready. */
    (void)usb_host;
    ESP_RETURN_ON_ERROR(output(PIN_USB_SD_EN,1,false),TAG,"USB SD enable");
    ESP_RETURN_ON_ERROR(gpio_input_enable(PIN_USB_SD_EN),TAG,"USB SD readback");
    ESP_RETURN_ON_ERROR(output(PIN_USB_MODE,1,false),TAG,"USB role");
    ESP_RETURN_ON_ERROR(gpio_input_enable(PIN_USB_MODE),TAG,"USB role readback");
    ESP_RETURN_ON_ERROR(output(PIN_RGB_POWER,1,true),TAG,"RGB off");
    ESP_RETURN_ON_ERROR(output(PIN_SIDE_LED,0,false),TAG,"side LED off");
    ESP_RETURN_ON_ERROR(output(PIN_SCAN_PL,0,false),TAG,"PL");
    ESP_RETURN_ON_ERROR(output(PIN_SCAN_CE,0,false),TAG,"CE");
    spi_bus_config_t bus = {.mosi_io_num=-1, .miso_io_num=PIN_SCAN_MISO,
        .sclk_io_num=PIN_SCAN_CLK, .quadwp_io_num=-1, .quadhd_io_num=-1, .max_transfer_sz=16};
    /* Eleven bytes fit in the FIFO; avoid a DMA bounce allocation on every scan. */
    ESP_RETURN_ON_ERROR(spi_bus_initialize(SPI2_HOST,&bus,SPI_DMA_DISABLED),TAG,"scan bus");
    spi_device_interface_config_t device = {.clock_speed_hz=1000000, .mode=2,
        .spics_io_num=-1, .queue_size=1};
    ESP_RETURN_ON_ERROR(spi_bus_add_device(SPI2_HOST,&device,&s_scan),TAG,"scan device");
    uart_config_t uart = {.baud_rate=115200, .data_bits=UART_DATA_8_BITS,
        .parity=UART_PARITY_DISABLE, .stop_bits=UART_STOP_BITS_1,
        .flow_ctrl=UART_HW_FLOWCTRL_DISABLE, .source_clk=UART_SCLK_DEFAULT};
    ESP_RETURN_ON_ERROR(uart_driver_install(UART_NUM_1,1024,0,0,NULL,0),TAG,"UART");
    ESP_RETURN_ON_ERROR(uart_param_config(UART_NUM_1,&uart),TAG,"UART config");
    ESP_RETURN_ON_ERROR(uart_set_pin(UART_NUM_1,PIN_KNOB_TX,PIN_KNOB_RX,-1,-1),TAG,"UART pins");
    ESP_RETURN_ON_ERROR(gpio_set_pull_mode(PIN_KNOB_RX,GPIO_PULLUP_ONLY),TAG,"UART RX idle");
    ESP_RETURN_ON_ERROR(gpio_set_pull_mode(PIN_KNOB_TX,GPIO_PULLUP_ONLY),TAG,"UART TX idle");
    ESP_RETURN_ON_ERROR(power_i2c_init(),TAG,"power I2C");
#ifdef CONFIG_LX_VOICE_ENABLED
    ESP_RETURN_ON_ERROR(i2c_bus(1,PIN_AUDIO_SDA,PIN_AUDIO_SCL,&s_audio_bus),TAG,"audio I2C");
#endif
    /* 硬件版本自动识别：V1 魔改版用 SW6224(0x3C)，V0 原版用 INA219(0x40)。 */
    if (i2c_master_probe(s_power_bus, SW6224_ADDR, 50) == ESP_OK) {
        s_hw = BOARD_HW_V1_SW6224;
        ESP_RETURN_ON_ERROR(bsp_sw6224_init(s_power_bus), TAG, "SW6224");
    } else {
        i2c_device_config_t ina = {.dev_addr_length=I2C_ADDR_BIT_LEN_7, .device_address=0x40,
            .scl_speed_hz=100000};
        ESP_RETURN_ON_ERROR(i2c_master_bus_add_device(s_power_bus,&ina,&s_ina),TAG,"INA219");
        /* Continuous shunt + bus, 32 V range, 320 mV shunt, 12-bit samples. */
        const uint8_t ina_config[]={0,0x39,0x9f};
        ESP_RETURN_ON_ERROR(i2c_master_transmit(s_ina,ina_config,sizeof(ina_config),50),TAG,"INA config");
    }
    s_led_lock=xSemaphoreCreateMutex();
    s_knob_lock=xSemaphoreCreateMutex();
    s_power_lock=xSemaphoreCreateMutex();
    if(!s_led_lock || !s_knob_lock || !s_power_lock) return ESP_ERR_NO_MEM;
    side_led_init();
    return ESP_OK;
}
void board_set_usb_mux(bool host_to_h1, bool enable_sd)
{
    /* USB_SD_EN is active low; only wired USB device mode enables SD. */
    gpio_set_level(PIN_USB_SD_EN, (!host_to_h1 && enable_sd) ? 0 : 1);
    gpio_set_level(PIN_USB_MODE, host_to_h1 ? 1 : 0);
}
static esp_err_t power_read_locked(uint16_t *mv,int16_t *ma)
{
    if (s_hw == BOARD_HW_V1_SW6224) {
        return bsp_sw6224_read_power(mv, ma);
    }
    uint8_t reg=2,bytes[2];
    esp_err_t result=i2c_master_transmit_receive(s_ina,&reg,1,bytes,2,30);
    if(result!=ESP_OK) return result;
    uint16_t bus=((uint16_t)bytes[0]<<8)|bytes[1];
    if(!(bus&2) || (bus&1)) return ESP_ERR_INVALID_STATE;
    *mv=(bus>>3)*4;
    reg=1;result=i2c_master_transmit_receive(s_ina,&reg,1,bytes,2,30);
    /* The physical shunt is 10 mOhm; 10 uV/LSB therefore equals 1 mA/LSB.
     * Keep sensor polarity; the knob's public protocol inverts it for display. */
    if(result==ESP_OK) *ma=(int16_t)(((uint16_t)bytes[0]<<8)|bytes[1]);
    return result;
}
esp_err_t board_power_read(uint16_t *mv,int16_t *ma)
{
    if(s_power_lock && xSemaphoreTake(s_power_lock,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t rc=power_read_locked(mv,ma);
    if(s_power_lock) xSemaphoreGive(s_power_lock);
    return rc;
}
uint8_t board_battery_percent(void)
{
    if (s_hw == BOARD_HW_V1_SW6224) {
        if(s_power_lock && xSemaphoreTake(s_power_lock,pdMS_TO_TICKS(100))!=pdTRUE) return 0;
        uint8_t pct=bsp_sw6224_percent();
        if(s_power_lock) xSemaphoreGive(s_power_lock);
        return pct;
    }
    /* V0 (INA219)：电压粗略估算百分比（无充电状态）。 */
    uint16_t mv=0;int16_t ma=0;
    if (board_power_read(&mv,&ma)!=ESP_OK) return 0;
    if (mv<=3600) return 0;
    if (mv>=4200) return 100;
    return (uint8_t)((mv-3600)*100/600);
}
bool board_battery_charging(void)
{
    if (s_hw != BOARD_HW_V1_SW6224) return false;
    if(s_power_lock && xSemaphoreTake(s_power_lock,pdMS_TO_TICKS(100))!=pdTRUE) return false;
    bool chg=bsp_sw6224_is_charging();
    if(s_power_lock) xSemaphoreGive(s_power_lock);
    return chg;
}
bool board_vbus_present(void)
{
    if(s_power_lock && xSemaphoreTake(s_power_lock,pdMS_TO_TICKS(100))!=pdTRUE) return false;
    bool present=false;
    if(s_hw==BOARD_HW_V1_SW6224) {
        present=bsp_sw6224_vbus_present();
    } else {
        uint16_t mv=0;int16_t raw_ma=0;
        if(power_read_locked(&mv,&raw_ma)==ESP_OK) {
            /* V0 INA219: raw_ma < 0 is battery discharge; external 5V stops >=15 mA battery drain. */
            present=(raw_ma > -12);
        }
    }
    if(s_power_lock) xSemaphoreGive(s_power_lock);
    return present;
}
board_hw_version_t board_hw_version(void) { return s_hw; }
i2c_master_bus_handle_t board_power_bus(void) { return s_power_bus; }
bool board_power_bus_lock(uint32_t timeout_ms)
{
    if (!s_power_lock) return true;
    return xSemaphoreTake(s_power_lock, pdMS_TO_TICKS(timeout_ms)) == pdTRUE;
}
void board_power_bus_unlock(void)
{
    if (s_power_lock) xSemaphoreGive(s_power_lock);
}
esp_err_t board_scan(uint8_t data[BOARD_SCAN_BYTES])
{
    spi_transaction_t transfer = {.length=BOARD_SCAN_BYTES*8, .rx_buffer=data};
    gpio_set_level(PIN_SCAN_PL,1);
    esp_rom_delay_us(10);
    esp_err_t result = spi_device_polling_transmit(s_scan,&transfer);
    gpio_set_level(PIN_SCAN_PL,0);
    return result;
}
i2c_master_bus_handle_t board_audio_bus(void) { return s_audio_bus; }
void board_print_i2c(void)
{
    esp_err_t codec = s_audio_bus ? i2c_master_probe(s_audio_bus,0x18,50) : ESP_ERR_NOT_SUPPORTED;
    if (s_hw == BOARD_HW_V1_SW6224) {
        uint16_t mv=0; int16_t ma=0;
        esp_err_t read=board_power_read(&mv,&ma);
        printf("LX_M0 i2c codec_0x18=%s sw6224_0x3c=OK bus_mv=%u ma=%d percent=%u charging=%u vbus=%u read=%s hw=V1\n",
               esp_err_to_name(codec),mv,ma,board_battery_percent(),board_battery_charging(),board_vbus_present(),esp_err_to_name(read));
    } else {
        if(s_power_lock) xSemaphoreTake(s_power_lock,portMAX_DELAY);
        esp_err_t ina = i2c_master_probe(s_power_bus,0x40,50);
        uint8_t reg=2, bytes[2]={0};
        esp_err_t voltage = i2c_master_transmit_receive(s_ina,&reg,1,bytes,2,50);
        if(s_power_lock) xSemaphoreGive(s_power_lock);
        unsigned mv = (((unsigned)bytes[0]<<8 | bytes[1])>>3)*4;
        printf("LX_M0 i2c codec_0x18=%s ina219_0x40=%s bus_mv=%u vbus=%u read=%s hw=V0\n",
               esp_err_to_name(codec),esp_err_to_name(ina),mv,board_vbus_present(),esp_err_to_name(voltage));
    }
    if (s_audio_bus) {
        printf("LX_M0 audio_adc_0x40=%s bus=1\n",
               esp_err_to_name(i2c_master_probe(s_audio_bus,0x40,50)));
    } else {
        puts("LX_M0 audio_adc_0x40=disabled bus=1 variant=no-voice");
    }
}
void board_print_uart(void)
{
    size_t buffered=0;
    uart_get_buffered_data_len(UART_NUM_1,&buffered);
    uint8_t bytes[256];
    int received=uart_read_bytes(UART_NUM_1,bytes,sizeof(bytes),0);
    printf("LX_M0 uart tx=%d rx=%d baud=115200 buffered=%u received=%d\n",
           PIN_KNOB_TX,PIN_KNOB_RX,(unsigned)buffered,received);
    /* A valid HOST_STATS fixture verifies TX without changing knob settings. */
    uint8_t frame[]={0x4c,0x58,1,0x80,3,25,50,75,0};
    for (unsigned i=2;i<8;i++) {
        frame[8]^=frame[i];
        for (unsigned bit=0;bit<8;bit++) frame[8]=(frame[8]&0x80)?(frame[8]<<1)^7:frame[8]<<1;
    }
    int sent=board_knob_write(frame,sizeof(frame));
    printf("LX_M0 uart_stats_written=%d display_verification=not_measured\n",sent);
}
bool board_knob_powered(void) { return atomic_load(&s_knob_on); }
int board_knob_power_level(void) { return gpio_get_level(PIN_KNOB_POWER); }
/* 旋钮通讯控制（V1 硬件）：GPIO45 拉低=下载调试(可烧录)，拉高=键盘控制。
 * 与 PIN_POWER 同引脚；V1 硬件上该引脚是旋钮通讯模式切换，非主电源，
 * 主电源由 SW6224 控制。上电默认拉高即「键盘控制」模式。 */
void board_knob_comm_ctrl(uint8_t mode)
{
    gpio_set_level(PIN_POWER, mode ? 1 : 0);
}
int board_knob_write(const void *data,size_t size)
{
    if(xSemaphoreTake(s_knob_lock,pdMS_TO_TICKS(50))!=pdTRUE) return -1;
    int n=board_knob_powered() && !power_policy_dark() && !power_policy_shutting_down()
        ?uart_write_bytes(UART_NUM_1,data,size):-1;
    xSemaphoreGive(s_knob_lock);return n;
}
esp_err_t board_knob_power(bool on)
{
    if(xSemaphoreTake(s_knob_lock,pdMS_TO_TICKS(100))!=pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t rc=ESP_OK;
    if(on && power_policy_shutting_down()) { rc=ESP_ERR_INVALID_STATE;goto done; }
    if(on==board_knob_powered())goto done;
    if(!on) {
        rc=uart_wait_tx_done(UART_NUM_1,pdMS_TO_TICKS(50));
        if(rc!=ESP_OK)goto done;
        /* No idle-high TX or pullups feeding an unpowered knob. */
        uart_disable_rx_intr(UART_NUM_1);
        gpio_set_direction(PIN_KNOB_TX,GPIO_MODE_INPUT);
        gpio_set_pull_mode(PIN_KNOB_TX,GPIO_FLOATING);
        gpio_set_pull_mode(PIN_KNOB_RX,GPIO_FLOATING);
        gpio_set_level(PIN_KNOB_POWER,1);
        atomic_store(&s_knob_on,false);
    } else {
        gpio_set_level(PIN_KNOB_POWER,0);
        rc=uart_set_pin(UART_NUM_1,PIN_KNOB_TX,PIN_KNOB_RX,-1,-1);
        if(rc!=ESP_OK) { gpio_set_level(PIN_KNOB_POWER,1);goto done; }
        gpio_set_pull_mode(PIN_KNOB_TX,GPIO_PULLUP_ONLY);
        gpio_set_pull_mode(PIN_KNOB_RX,GPIO_PULLUP_ONLY);
        uart_flush_input(UART_NUM_1);uart_enable_rx_intr(UART_NUM_1);
        atomic_store(&s_knob_on,true);
    }
done:
    xSemaphoreGive(s_knob_lock);return rc;
}
static esp_err_t led_pixels(uint8_t (*pixels)[3],uint8_t battery_v)
{
    if(power_policy_shutting_down()) {
        gpio_set_level(PIN_RGB_POWER,1);side_led_off();
        s_led_powered=false;
        return ESP_OK;
    }
    bool idle=power_policy_dark();
    if(idle)memset(pixels,0,BOARD_LED_COUNT*3);
    if (!s_led) {
        led_strip_config_t config={.strip_gpio_num=PIN_RGB_DATA,.max_leds=BOARD_LED_COUNT,
            .led_pixel_format=LED_PIXEL_FORMAT_GRB,.led_model=LED_MODEL_WS2812};
        /* Encode all 96 pixels before transmission: SPI DMA needs no ISR
         * refill midway through the LED chain. SPI2 remains dedicated to
         * key scanning; SPI3 has only MOSI connected to the existing pin. */
        led_strip_spi_config_t spi={.clk_src=SPI_CLK_SRC_DEFAULT,
            .spi_bus=SPI3_HOST,.flags.with_dma=true};
        esp_err_t result=led_strip_new_spi_device(&config,&spi,&s_led);
        if(result!=ESP_OK) { battery_led_result(result,NULL);return result; }
        printf("LX_LED transport=spi_dma host=3 frame_bytes=%u pixels=%u\n",
               (unsigned)BOARD_LED_COUNT*9,(unsigned)BOARD_LED_COUNT);
    }
    battery_led_frame_t frame;
    if(!idle)activation_ui_overlay(pixels,BOARD_LED_COUNT);
    battery_led_overlay(pixels,battery_v,&frame);
    status_led_overlay(pixels);
    if(!idle) touch_bar_led_overlay(pixels);
    if(battery_led_low_cutoff()) memset(pixels,0,BOARD_LED_COUNT*3);
    frame.idle=idle;
    if(!s_led_powered) {
        gpio_set_level(PIN_RGB_POWER,0);
        /* Full power-up/reset interval before the first data frame. */
        vTaskDelay(pdMS_TO_TICKS(2)+1);s_led_powered=true;
    }
    if(frame.blocked || idle)side_led_off();
#if BOARD_LED_CALIBRATION
    {
        int64_t cal_now=esp_timer_get_time();
        unsigned group=(unsigned)((cal_now/2000000)%(BOARD_LED_COUNT/8));
        static unsigned cal_last=~0u;
        if(group!=cal_last) {
            cal_last=group;
            printf("LX_CAL group=%u leds=%u-%u\n",group,group*8,group*8+7);
        }
        for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
            uint8_t cal=(i/8==group)?0x20:0;
            pixels[i][0]=pixels[i][1]=pixels[i][2]=cal;
        }
    }
#endif
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
        esp_err_t result=led_strip_set_pixel(s_led,i,pixels[i][0],pixels[i][1],pixels[i][2]);
        if(result!=ESP_OK) { battery_led_result(result,&frame);return result; }
    }
    esp_err_t result=led_strip_refresh(s_led);
    /* SPI ends in a low bit. Keep a complete WS2812 latch/reset interval
     * under the output mutex, including back-to-back diagnostic frames. */
    if(result==ESP_OK)esp_rom_delay_us(300);
    /* The four status pixels stay on even when the key effect is black. */
    battery_led_result(result,&frame);
    return result;
}
static esp_err_t led_rgb(uint8_t r,uint8_t g,uint8_t b,uint8_t battery_v)
{
    uint8_t pixels[BOARD_LED_COUNT][3];
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) { pixels[i][0]=r;pixels[i][1]=g;pixels[i][2]=b; }
    return led_pixels(pixels,battery_v);
}
esp_err_t board_led_rgb(uint8_t r,uint8_t g,uint8_t b,uint8_t battery_v)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(200))!=pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result=led_rgb(r,g,b,battery_v);xSemaphoreGive(s_led_lock);return result;
}
esp_err_t board_led_pixels(uint8_t (*pixels)[3],uint8_t battery_v)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(200))!=pdTRUE) return ESP_ERR_TIMEOUT;
    esp_err_t result=led_pixels(pixels,battery_v);xSemaphoreGive(s_led_lock);return result;
}
void board_led_test(void)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(200))!=pdTRUE) return;
    esp_err_t result=led_rgb(2,2,2,64);
    vTaskDelay(pdMS_TO_TICKS(150));
    led_rgb(0,0,0,64);xSemaphoreGive(s_led_lock);
    printf("LX_M0 led_transfer=%s visual_verification=not_measured\n",esp_err_to_name(result));
}
esp_err_t board_lights_off(void)
{
    if(xSemaphoreTake(s_led_lock,pdMS_TO_TICKS(200))!=pdTRUE) return ESP_ERR_TIMEOUT;
    /* DMA has completed under the same mutex. Drive data low before removing
     * the shared LED supply so it cannot feed the unpowered first pixel. */
    esp_err_t rc=s_led?led_strip_clear(s_led):ESP_OK;
    if(rc==ESP_OK)esp_rom_delay_us(300);
    gpio_set_level(PIN_RGB_POWER,1);side_led_off();
    s_led_powered=false;
    xSemaphoreGive(s_led_lock);return rc;
}
void board_power_off(void)
{
    board_knob_power(false);
    if (s_hw == BOARD_HW_V1_SW6224) {
        /* V1：先让 SW6224 关断输出，再释放物理锁存。 */
        bool locked = board_power_bus_lock(200);
        bsp_sw6224_power_off();
        if (locked) board_power_bus_unlock();
    }
    /* Same physical latch release order as the original bsp_power_off(). */
    gpio_set_level(PIN_KNOB_POWER,1);
    gpio_set_level(PIN_POWER,0);
}
