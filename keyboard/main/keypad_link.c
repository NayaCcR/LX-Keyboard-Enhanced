/* 磁吸小键盘 I2C HID 与灯效同步链路（来自清秋），
 * 增加共享电源 I2C0 总线互斥锁、热插拔状态机与拔出自动释放按键保护。 */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "driver/i2c_master.h"
#include "board.h"
#include "power_policy.h"
#include "keypad_link.h"

#define TAG "keypad_link"

/* 小键盘 I2C 从机地址。 */
#define KEYPAD_I2C_ADDR         0x50
/* 已吸附时轮询周期（ms），伪关机待机时降至 20ms (50Hz) 兼顾低功耗与任意键唤醒。 */
#define KEYPAD_POLL_MS          5
#define KEYPAD_STANDBY_POLL_MS  20
/* 未吸附时热插拔探测周期（ms）：待机时拉长至 1000ms 减少 I2C0 唤醒。 */
#define KEYPAD_DETECT_MS        250
#define KEYPAD_STANDBY_DETECT_MS 1000
/* 吸附态复核在线间隔（轮询次数，100 * 5ms = 500ms）。 */
#define KEYPAD_VERIFY_POLLS     100
/* 空读超时（ms）：小键盘只在按键变化时向从机 FIFO 投递报文，无变化时超时属正常现象。 */
#define KEYPAD_READ_TIMEOUT_MS  2

/* 灯效同步命令帧（固定 7 字节，与小键盘 i2c_hid_slave.c 保持一致）。 */
#define KEYPAD_CMD_SYNC         0x01
#define KEYPAD_CMD_LEN          7

static i2c_master_dev_handle_t s_dev;
static keypad_link_submit_t s_submit;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;

/* 主键盘 mode → 小键盘 QMK rgb_matrix 效果枚举（rgb_matrix_effects.inc 顺序）。
 * 主键盘 0..14：0 常亮 1 呼吸 2 律动 3 闪烁 4 彩虹 5 关闭 6 彩虹流动 7 彩虹漂移
 * 8 彩虹擦除 9 电脑律动 10 音乐涟漪 11 彩虹涟漪 12 区域涟漪 13 频谱 14 频谱翻转。
 * 小键盘无麦克风/上位机音频流，音乐类效果近似映射为按键响应或呼吸。 */
static const uint8_t s_effect_map[15] = {
    1,   /* 0  常亮       -> SOLID_COLOR */
    5,   /* 1  呼吸       -> BREATHING */
    35,  /* 2  律动       -> SOLID_REACTIVE */
    12,  /* 3  闪烁       -> CYCLE_ALL */
    15,  /* 4  彩虹       -> RAINBOW_MOVING_CHEVRON */
    1,   /* 5  关闭       -> SOLID_COLOR（由 enable=0 熄灭） */
    15,  /* 6  彩虹流动   -> RAINBOW_MOVING_CHEVRON */
    22,  /* 7  彩虹漂移   -> RAINBOW_PINWHEELS */
    15,  /* 8  彩虹擦除   -> RAINBOW_MOVING_CHEVRON */
    35,  /* 9  电脑律动   -> SOLID_REACTIVE */
    5,   /* 10 音乐涟漪   -> BREATHING */
    15,  /* 11 彩虹涟漪   -> RAINBOW_MOVING_CHEVRON */
    35,  /* 12 区域涟漪   -> SOLID_REACTIVE */
    35,  /* 13 频谱       -> SOLID_REACTIVE */
    35,  /* 14 频谱翻转   -> SOLID_REACTIVE */
};

static bool s_ready;
static bool s_attached;
static uint32_t s_attach_epoch;
static bool s_standby;
static bool s_have_lighting;
static bool s_lighting_pending;
static uint8_t s_light_mode, s_light_h, s_light_s, s_light_v, s_light_speed;

bool keypad_link_attached(void)
{
    portENTER_CRITICAL(&s_lock);
    bool attached = s_attached;
    portEXIT_CRITICAL(&s_lock);
    return attached;
}

uint32_t keypad_link_attach_epoch(void)
{
    portENTER_CRITICAL(&s_lock);
    uint32_t epoch = s_attach_epoch;
    portEXIT_CRITICAL(&s_lock);
    return epoch;
}

esp_err_t keypad_link_sync_lighting(uint8_t mode, uint8_t h, uint8_t s, uint8_t v, uint8_t speed)
{
    portENTER_CRITICAL(&s_lock);
    s_light_mode = mode;
    s_light_h = h;
    s_light_s = s;
    s_light_v = v;
    s_light_speed = speed;
    s_have_lighting = true;
    s_lighting_pending = true;
    bool ready = s_ready && s_attached;
    portEXIT_CRITICAL(&s_lock);
    return ready ? ESP_OK : ESP_ERR_INVALID_STATE;
}

void keypad_link_set_standby(bool standby)
{
    portENTER_CRITICAL(&s_lock);
    if (s_standby != standby) {
        s_standby = standby;
        if (s_attached && s_have_lighting) {
            s_lighting_pending = true;
        }
    }
    portEXIT_CRITICAL(&s_lock);
}

static bool probe_keypad(uint32_t timeout_ms)
{
    i2c_master_bus_handle_t bus = board_power_bus();
    if (!bus || !board_power_bus_lock(25)) {
        return false;
    }
    esp_err_t rc = i2c_master_probe(bus, KEYPAD_I2C_ADDR, (int)timeout_ms);
    board_power_bus_unlock();
    return rc == ESP_OK;
}

static void flush_pending_lighting(void)
{
    uint8_t mode, h, s, v, speed;
    bool standby;
    portENTER_CRITICAL(&s_lock);
    if (!s_attached || !s_have_lighting || !s_lighting_pending || !s_dev) {
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    mode = s_light_mode;
    h = s_light_h;
    s = s_light_s;
    v = s_light_v;
    speed = s_light_speed;
    standby = s_standby;
    s_lighting_pending = false;
    portEXIT_CRITICAL(&s_lock);

    uint8_t frame[KEYPAD_CMD_LEN] = {
        KEYPAD_CMD_SYNC,
        (standby || mode == 5) ? 0 : 1,
        s_effect_map[mode > 14 ? 0 : mode],
        h, s, v, speed,
    };
    if (!board_power_bus_lock(25)) {
        portENTER_CRITICAL(&s_lock);
        s_lighting_pending = true;
        portEXIT_CRITICAL(&s_lock);
        return;
    }
    esp_err_t rc = i2c_master_transmit(s_dev, frame, sizeof(frame), 20);
    board_power_bus_unlock();
    if (rc != ESP_OK) {
        portENTER_CRITICAL(&s_lock);
        if (s_attached) {
            s_lighting_pending = true;
        }
        portEXIT_CRITICAL(&s_lock);
    }
}

static bool report_nonempty(const lx_key_report_t *r)
{
    if (r->modifiers) {
        return true;
    }
    for (unsigned i = 0; i < 6; i++) {
        if (r->keys[i]) {
            return true;
        }
    }
    return false;
}

static void poll_task(void *arg)
{
    (void)arg;
    lx_key_report_t prev = {0};
    bool have_prev = false;
    unsigned idle_polls = 0;

    while (1) {
        portENTER_CRITICAL(&s_lock);
        bool standby = s_standby;
        portEXIT_CRITICAL(&s_lock);
        uint32_t detect_ms = standby ? KEYPAD_STANDBY_DETECT_MS : KEYPAD_DETECT_MS;
        uint32_t poll_ms = standby ? KEYPAD_STANDBY_POLL_MS : KEYPAD_POLL_MS;

        if (!keypad_link_attached()) {
            if (probe_keypad(10)) {
                portENTER_CRITICAL(&s_lock);
                s_attached = true;
                s_attach_epoch++;
                if (s_have_lighting) {
                    s_lighting_pending = true;
                }
                portEXIT_CRITICAL(&s_lock);
                idle_polls = 0;
                printf("LX_KEYPAD attached=1 addr=0x%02X\n", KEYPAD_I2C_ADDR);
                power_policy_activity();
                flush_pending_lighting();
            } else {
                vTaskDelay(pdMS_TO_TICKS(detect_ms));
                continue;
            }
        }

        flush_pending_lighting();

        uint8_t rx[8] = {0};
        esp_err_t err = ESP_ERR_TIMEOUT;
        if (board_power_bus_lock(10)) {
            err = i2c_master_receive(s_dev, rx, sizeof(rx), KEYPAD_READ_TIMEOUT_MS);
            board_power_bus_unlock();
        }
        if (err == ESP_OK) {
            idle_polls = 0;
            lx_key_report_t report;
            memcpy(&report, rx, sizeof(report));
            if (!have_prev || memcmp(&report, &prev, sizeof(report)) != 0) {
                have_prev = true;
                prev = report;
                if (s_submit) {
                    s_submit(&report);
                }
            }
        } else if (++idle_polls >= KEYPAD_VERIFY_POLLS) {
            idle_polls = 0;
            if (!probe_keypad(10)) {
                portENTER_CRITICAL(&s_lock);
                s_attached = false;
                portEXIT_CRITICAL(&s_lock);
                printf("LX_KEYPAD attached=0 addr=0x%02X\n", KEYPAD_I2C_ADDR);
                if (have_prev && report_nonempty(&prev)) {
                    memset(&prev, 0, sizeof(prev));
                    if (s_submit) {
                        s_submit(&prev);
                    }
                }
                have_prev = false;
                vTaskDelay(pdMS_TO_TICKS(detect_ms));
                continue;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(poll_ms));
    }
}

esp_err_t keypad_link_start(keypad_link_submit_t submit)
{
    s_submit = submit;
    i2c_master_bus_handle_t bus = board_power_bus();
    if (!bus) {
        return ESP_ERR_INVALID_STATE;
    }

    i2c_device_config_t dev_cfg = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = KEYPAD_I2C_ADDR,
        .scl_speed_hz = 100000,
    };
    if (!board_power_bus_lock(100)) {
        return ESP_ERR_TIMEOUT;
    }
    esp_err_t err = i2c_master_bus_add_device(bus, &dev_cfg, &s_dev);
    board_power_bus_unlock();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "add device failed: %s", esp_err_to_name(err));
        return err;
    }

    bool detected = probe_keypad(25);
    portENTER_CRITICAL(&s_lock);
    s_ready = true;
    s_attached = detected;
    if (detected && s_have_lighting) {
        s_lighting_pending = true;
    }
    portEXIT_CRITICAL(&s_lock);
    printf("LX_KEYPAD init addr=0x%02X detected=%u\n", KEYPAD_I2C_ADDR, detected ? 1u : 0u);

    if (xTaskCreatePinnedToCoreWithCaps(poll_task, "keypad_link", 3072, NULL, 5, NULL, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}
