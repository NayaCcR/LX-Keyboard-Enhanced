/**
 * @file host_link.c
 * @brief 与键盘/上位机 UART 二进制协议（LX Host Link v1）+ RX44 断路时自动 2.4GHz ESP-NOW 回传桥接
 *
 * - 默认优先走 UART0 GPIO43(TX)/GPIO44(RX) @ 115200 全双工；
 * - 若检测到板端 RX44 单向开路，自动通过工作正常的 TX43 物理串口向主键盘上报本机 STA MAC
 *   与一次性随机校验令牌，由主键盘通过片上 2.4GHz ESP-NOW (< 2ms 延迟) 无线回传 0x80~0x87 帧。
 */

#include "host_link.h"

#include "board.h"
#include "board_pins.h"
#include "driver/gpio.h"
#include "driver/uart.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_now.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "event_bus.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "knob_events.h"
#include "nvs.h"

#include <string.h>

#define DIRECT_RX_ALIVE_US 4500000LL
#define RF_RX_ALIVE_US     3800000LL
#define REMOTE_ACTIVE_US   3000000LL
#define RF_HOP_INTERVAL_US 220000LL
#define RF_BEACON_LOCKED_US 2000000LL

static const char *TAG = "host_link";
static SemaphoreHandle_t s_uart_mtx;
static volatile int64_t s_last_direct_rx_us = 0;
static volatile int64_t s_last_rf_rx_us = 0;
static volatile int64_t s_last_remote_motor_us = 0;

typedef struct {
    uint8_t frame[56];
    uint8_t len;
} rx_parser_t;

typedef struct {
    uint8_t len;
    uint8_t bytes[64];
} rf_rx_chunk_t;

static QueueHandle_t s_rf_rx_q;
static bool s_rf_inited = false;
static bool s_rf_wifi_running = false;
static volatile bool s_ble_coex_active = false;
static volatile bool s_rf_force_reannounce = false;
static volatile bool s_rf_force_start = false;
static uint8_t s_knob_mac[6] = {0};
static uint8_t s_rf_token[4] = {0};
static bool s_rf_token_ready = false;
static bool s_kb_peer_ready = false;
static uint8_t s_kb_mac[6] = {0};
static uint8_t s_kb_ch = 0;
static uint8_t s_pending_kb_mac[6] = {0};
static volatile bool s_pending_kb_mac_flag = false;
static int64_t s_last_rf_telem_tx_us = 0;
static uint8_t s_rf_chan_idx = 0;
static const uint8_t kScanChannels[13] = {6, 1, 11, 2, 3, 4, 5, 7, 8, 9, 10, 12, 13};

static void host_link_espnow_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int data_len);

static uint8_t host_link_find_chan_idx(uint8_t ch)
{
    for (uint8_t i = 0; i < 13; i++) {
        if (kScanChannels[i] == ch) {
            return i;
        }
    }
    return 0;
}

static void host_link_rf_load_nvs(void)
{
    if (s_rf_token_ready) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("lx_knob_rf", NVS_READONLY, &h) == ESP_OK) {
        uint8_t blob[11];
        size_t sz = sizeof(blob);
        if (nvs_get_blob(h, "peer", blob, &sz) == ESP_OK && sz == sizeof(blob) &&
            blob[6] >= 1 && blob[6] <= 13) {
            memcpy(s_kb_mac, blob, 6);
            s_kb_ch = blob[6];
            memcpy(s_rf_token, blob + 7, 4);
            s_rf_chan_idx = host_link_find_chan_idx(s_kb_ch);
            s_kb_peer_ready = true;
            s_rf_token_ready = true;
        }
        nvs_close(h);
    }
    if (!s_rf_token_ready) {
        uint32_t tok = esp_random();
        memcpy(s_rf_token, &tok, 4);
        s_rf_token_ready = true;
    }
}

static void host_link_rf_save_nvs(void)
{
    if (!s_kb_peer_ready || s_kb_ch < 1 || s_kb_ch > 13) {
        return;
    }
    nvs_handle_t h;
    if (nvs_open("lx_knob_rf", NVS_READWRITE, &h) == ESP_OK) {
        uint8_t blob[11];
        memcpy(blob, s_kb_mac, 6);
        blob[6] = s_kb_ch;
        memcpy(blob + 7, s_rf_token, 4);
        if (nvs_set_blob(h, "peer", blob, sizeof(blob)) == ESP_OK) {
            (void)nvs_commit(h);
        }
        nvs_close(h);
    }
}

static void host_link_register_kb_peer(const uint8_t mac[6])
{
    esp_now_peer_info_t peer = {
        .channel = 0,
        .ifidx = WIFI_IF_STA,
        .encrypt = false,
    };
    memcpy(peer.peer_addr, mac, 6);
    esp_err_t rc = esp_now_is_peer_exist(mac) ? esp_now_mod_peer(&peer) : esp_now_add_peer(&peer);
    if (rc == ESP_OK) {
        s_kb_peer_ready = true;
    }
}

void host_link_ensure_rf_bridge(void)
{
    s_rf_force_start = true;
    s_rf_force_reannounce = true;
}

bool host_link_is_direct_rx_alive(void)
{
    int64_t last = s_last_direct_rx_us;
    return (last > 0) && ((esp_timer_get_time() - last) < DIRECT_RX_ALIVE_US);
}

bool host_link_is_remote_motor_active(void)
{
    int64_t last = s_last_remote_motor_us;
    return (last > 0) && ((esp_timer_get_time() - last) < REMOTE_ACTIVE_US);
}

void host_link_set_ble_coex_mode(bool ble_active)
{
    s_ble_coex_active = ble_active;
    if (!s_rf_inited) {
        return;
    }
    if (ble_active) {
        /* Surface Dial 激活期间暂停 ESP-NOW/Wi-Fi，释放内部射频内存并把 2.4GHz 天线独占让给蓝牙拨盘，同时大幅降低离座功耗 */
        if (s_rf_wifi_running) {
            (void)esp_now_deinit();
            (void)esp_wifi_stop();
            s_rf_wifi_running = false;
            ESP_LOGI(TAG, "ESP-NOW paused for BLE Surface Dial");
        }
    } else {
        if (!s_rf_wifi_running) {
            if (esp_wifi_start() == ESP_OK) {
                (void)esp_wifi_set_ps(WIFI_PS_NONE);
                (void)esp_wifi_set_max_tx_power(40);
                (void)esp_wifi_set_channel(kScanChannels[s_rf_chan_idx], WIFI_SECOND_CHAN_NONE);
                if (esp_now_init() == ESP_OK) {
                    (void)esp_now_register_recv_cb(host_link_espnow_recv_cb);
                    if (s_kb_peer_ready) {
                        host_link_register_kb_peer(s_kb_mac);
                    }
                }
                s_rf_wifi_running = true;
                s_rf_force_reannounce = true;
                ESP_LOGI(TAG, "ESP-NOW resumed after BLE Surface Dial exit");
            }
        }
    }
}

static uint8_t host_link_crc8(const uint8_t *data, uint8_t len)
{
    uint8_t crc = 0;
    for (uint8_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (uint8_t bit = 0; bit < 8; bit++) {
            crc = (crc & 0x80) ? (uint8_t)((crc << 1) ^ 0x07) : (uint8_t)(crc << 1);
        }
    }
    return crc;
}

static void host_link_publish_stats(uint8_t cpu, uint8_t gpu, uint8_t ram)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_HOST_STATS;
    evt.data.host_stats.cpu_pct = cpu;
    evt.data.host_stats.gpu_pct = gpu;
    evt.data.host_stats.ram_pct = ram;
    event_bus_publish(&evt, 0);
}

static void host_link_publish_power(uint16_t bus_mv, int16_t current_ma)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_KEYBOARD_POWER;
    evt.data.keyboard_power.bus_mv = bus_mv;
    evt.data.keyboard_power.current_ma = current_ma;
    event_bus_publish(&evt, 0);
}

static void host_link_publish_power_preview(bool pressed)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_POWER_PREVIEW;
    evt.data.power_preview.pressed = pressed;
    event_bus_publish(&evt, 0);
}

static void host_link_publish_audio_status(bool sound_on)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_KEYBOARD_AUDIO;
    evt.data.keyboard_audio.sound_on = sound_on;
    event_bus_publish(&evt, 0);
}

static void host_link_publish_custom_cfg(const uint8_t *payload, uint8_t plen)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_CUSTOM_CFG;
    evt.data.custom_cfg.active = payload[0] != 0;
    evt.data.custom_cfg.haptic_profile = plen >= 2 ? payload[1] : 0xFF;
    evt.data.custom_cfg.preset_idx = plen >= 3 ? payload[2] : 0;
    if (plen > 3) {
        uint8_t copy_len = (uint8_t)(plen - 3);
        if (copy_len >= sizeof(evt.data.custom_cfg.label)) {
            copy_len = (uint8_t)(sizeof(evt.data.custom_cfg.label) - 1);
        }
        memcpy(evt.data.custom_cfg.label, payload + 3, copy_len);
        evt.data.custom_cfg.label[copy_len] = '\0';
    }
    event_bus_publish(&evt, 0);
}

static void host_link_publish_remote_motor(const uint8_t *payload, uint8_t plen)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_REMOTE_MOTOR;
    evt.data.remote_motor.op = payload[0];
    evt.data.remote_motor.a0 = plen >= 2 ? payload[1] : 0;
    evt.data.remote_motor.a1 = plen >= 3 ? payload[2] : 0;
    evt.data.remote_motor.a2 = plen >= 4 ? payload[3] : 0;
    event_bus_publish(&evt, 0);
}

static void host_link_publish_keyboard_fw(const uint8_t *payload, uint8_t plen, bool from_rf)
{
    knob_event_t evt = {};
    evt.type = KNOB_EVT_KEYBOARD_FW;
    evt.data.keyboard_fw.hw_version = (uint8_t)((payload[0] & 0x7Fu) | (from_rf ? 0x80u : 0x00u));
    size_t j = 0;
    for (uint8_t i = 1; i < plen && j + 1 < sizeof(evt.data.keyboard_fw.version); i++) {
        uint8_t ch = payload[i];
        if (ch == 0) {
            break;
        }
        if (ch >= 0x20 && ch <= 0x7E) {
            evt.data.keyboard_fw.version[j++] = (char)ch;
        }
    }
    evt.data.keyboard_fw.version[j] = '\0';
    event_bus_publish(&evt, 0);
}

static void host_link_publish_typing_hud(const uint8_t *payload, uint8_t plen)
{
    if (plen < 11) {
        return;
    }
    knob_event_t evt = {};
    evt.type = KNOB_EVT_TYPING_HUD;
    evt.data.typing_hud.wpm = (uint16_t)(payload[0] | ((uint16_t)payload[1] << 8));
    evt.data.typing_hud.peak_wpm = (uint16_t)(payload[2] | ((uint16_t)payload[3] << 8));
    evt.data.typing_hud.strokes = (uint32_t)payload[4] |
                                  ((uint32_t)payload[5] << 8) |
                                  ((uint32_t)payload[6] << 16) |
                                  ((uint32_t)payload[7] << 24);
    evt.data.typing_hud.active_mode = payload[8];
    evt.data.typing_hud.ble_slot = payload[9];
    evt.data.typing_hud.flags = payload[10];
    size_t j = 0;
    for (uint8_t i = 11; i < plen && j + 1 < sizeof(evt.data.typing_hud.kvm_label); i++) {
        uint8_t ch = payload[i];
        if (ch == 0) {
            break;
        }
        if (ch >= 0x20 && ch <= 0x7E) {
            evt.data.typing_hud.kvm_label[j++] = (char)ch;
        }
    }
    evt.data.typing_hud.kvm_label[j] = '\0';
    event_bus_publish(&evt, 0);
}

static void host_link_publish_notify_card(const uint8_t *payload, uint8_t plen)
{
    if (plen < 8) {
        return;
    }
    knob_event_t evt = {};
    evt.type = KNOB_EVT_NOTIFY_CARD;
    evt.data.notify_card.icon_id = payload[0];
    evt.data.notify_card.r = payload[1];
    evt.data.notify_card.g = payload[2];
    evt.data.notify_card.b = payload[3];
    evt.data.notify_card.pulse_lvl = payload[4];
    evt.data.notify_card.flags = payload[5];
    evt.data.notify_card.dur_s = payload[6] < 2 ? 2 : (payload[6] > 30 ? 30 : payload[6]);
    uint8_t tlen = payload[7];
    if (8u + tlen > plen) {
        tlen = (uint8_t)(plen - 8u);
    }
    size_t tcpy = tlen < sizeof(evt.data.notify_card.title) - 1 ? tlen : sizeof(evt.data.notify_card.title) - 1;
    if (tcpy > 0) {
        memcpy(evt.data.notify_card.title, payload + 8, tcpy);
    }
    evt.data.notify_card.title[tcpy] = '\0';
    size_t brem = (size_t)plen - (8u + tlen);
    size_t bcpy = brem < sizeof(evt.data.notify_card.body) - 1 ? brem : sizeof(evt.data.notify_card.body) - 1;
    if (bcpy > 0) {
        memcpy(evt.data.notify_card.body, payload + 8 + tlen, bcpy);
    }
    evt.data.notify_card.body[bcpy] = '\0';
    event_bus_publish(&evt, 0);
}

static void host_link_publish_clock_sync(const uint8_t *payload, uint8_t plen)
{
    if (plen < 12) {
        return;
    }
    knob_event_t evt = {};
    evt.type = KNOB_EVT_CLOCK_SYNC;
    evt.data.clock_sync.epoch = (uint32_t)payload[0] |
                                ((uint32_t)payload[1] << 8) |
                                ((uint32_t)payload[2] << 16) |
                                ((uint32_t)payload[3] << 24);
    evt.data.clock_sync.tz_min = (int16_t)((uint16_t)payload[4] | ((uint16_t)payload[5] << 8));
    evt.data.clock_sync.kb_batt_pct = payload[6];
    evt.data.clock_sync.kb_charging = payload[7];
    evt.data.clock_sync.strokes = (uint32_t)payload[8] |
                                  ((uint32_t)payload[9] << 8) |
                                  ((uint32_t)payload[10] << 16) |
                                  ((uint32_t)payload[11] << 24);
    event_bus_publish(&evt, 0);
}

static void host_link_parse_rx(const uint8_t *frame, uint8_t len, bool from_rf)
{
    if (len < 5) {
        return;
    }
    if (frame[0] != HOST_LINK_SOF0 || frame[1] != HOST_LINK_SOF1) {
        return;
    }
    if (frame[2] != HOST_LINK_VERSION) {
        return;
    }
    uint8_t type = frame[3];
    uint8_t plen = frame[4];
    if ((uint8_t)(5 + plen + 1) > len) {
        return;
    }
    uint8_t crc = host_link_crc8(&frame[2], (uint8_t)(3 + plen));
    if (crc != frame[5 + plen]) {
        return;
    }
    int64_t now_us = esp_timer_get_time();
    board_power_note_kb_alive();
    if (from_rf) {
        s_last_rf_rx_us = now_us;
        if (host_link_is_direct_rx_alive()) {
            /* 原生有线 RX44 已通时忽略无线重复帧 */
            return;
        }
    } else {
        s_last_direct_rx_us = now_us;
    }

    const uint8_t *payload = &frame[5];
    if (type == HOST_MSG_HOST_STATS && plen >= 3) {
        host_link_publish_stats(payload[0], payload[1], payload[2]);
    } else if (type == HOST_MSG_POWER_STATS && plen >= 4) {
        uint16_t bus_mv = (uint16_t)(payload[0] | ((uint16_t)payload[1] << 8));
        int16_t current_ma = (int16_t)(payload[2] | ((uint16_t)payload[3] << 8));
        host_link_publish_power(bus_mv, current_ma);
    } else if (type == HOST_MSG_POWER_PREVIEW && plen >= 1) {
        host_link_publish_power_preview(payload[0] != 0);
    } else if (type == HOST_MSG_AUDIO_STATUS && plen >= 1) {
        host_link_publish_audio_status(payload[0] != 0);
    } else if (type == HOST_MSG_KNOB_CFG && plen >= 2) {
        host_link_publish_custom_cfg(payload, plen);
    } else if (type == HOST_MSG_KNOB_MOTOR && plen >= 2) {
        s_last_remote_motor_us = now_us;
        host_link_publish_remote_motor(payload, plen);
    } else if (type == HOST_MSG_KEYBOARD_FW && plen >= 2) {
        host_link_publish_keyboard_fw(payload, plen, from_rf);
    } else if (type == HOST_MSG_TYPING_HUD && plen >= 11) {
        host_link_publish_typing_hud(payload, plen);
    } else if (type == HOST_MSG_NOTIFY_CARD && plen >= 8) {
        host_link_publish_notify_card(payload, plen);
    } else if (type == HOST_MSG_CLOCK_SYNC && plen >= 12) {
        host_link_publish_clock_sync(payload, plen);
    }
}

static void host_link_feed_bytes(rx_parser_t *p, const uint8_t *buf, int n, bool from_rf)
{
    for (int i = 0; i < n; i++) {
        if (p->len == 0 && buf[i] != HOST_LINK_SOF0) {
            continue;
        }
        if (p->len == 1 && buf[i] != HOST_LINK_SOF1) {
            p->len = 0;
            if (buf[i] == HOST_LINK_SOF0) {
                p->frame[p->len++] = buf[i];
            }
            continue;
        }
        p->frame[p->len++] = buf[i];
        if (p->len >= 5) {
            uint8_t plen = p->frame[4];
            if (plen > 48) {
                p->len = 0;
                continue;
            }
            if (p->len >= 5 + plen + 1) {
                host_link_parse_rx(p->frame, p->len, from_rf);
                p->len = 0;
            }
        }
        if (p->len >= sizeof(p->frame)) {
            p->len = 0;
        }
    }
}

static void host_link_espnow_recv_cb(const esp_now_recv_info_t *info, const uint8_t *data, int data_len)
{
    if (!data || data_len < 14 || !s_rf_rx_q) {
        return;
    }
    if (data[0] != 'L' || data[1] != 'X' || data[2] != 'E' || data[3] != 0x01) {
        return;
    }
    if (memcmp(data + 4, s_rf_token, 4) != 0) {
        return;
    }
    if (info && info->src_addr) {
        memcpy(s_pending_kb_mac, info->src_addr, 6);
        s_pending_kb_mac_flag = true;
    }
    const uint8_t *body = data + 8;
    int rem = data_len - 8;
    while (rem > 0) {
        rf_rx_chunk_t chunk = {0};
        chunk.len = (uint8_t)(rem > (int)sizeof(chunk.bytes) ? sizeof(chunk.bytes) : rem);
        memcpy(chunk.bytes, body, chunk.len);
        (void)xQueueSend(s_rf_rx_q, &chunk, 0);
        body += chunk.len;
        rem -= chunk.len;
    }
}

static void host_link_espnow_ensure_started(void)
{
    if (s_rf_inited) {
        return;
    }
    host_link_rf_load_nvs();
    s_rf_rx_q = xQueueCreate(16, sizeof(rf_rx_chunk_t));
    if (!s_rf_rx_q) {
        return;
    }

    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return;
    }
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    if (esp_wifi_init(&wcfg) != ESP_OK) {
        return;
    }
    (void)esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (esp_wifi_set_mode(WIFI_MODE_STA) != ESP_OK) {
        return;
    }
    if (esp_wifi_start() != ESP_OK) {
        return;
    }
    (void)esp_wifi_set_ps(s_ble_coex_active ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
    (void)esp_wifi_set_max_tx_power(40);
    (void)esp_wifi_set_channel(kScanChannels[s_rf_chan_idx], WIFI_SECOND_CHAN_NONE);
    (void)esp_wifi_get_mac(WIFI_IF_STA, s_knob_mac);

    if (esp_now_init() != ESP_OK) {
        return;
    }
    if (esp_now_register_recv_cb(host_link_espnow_recv_cb) != ESP_OK) {
        return;
    }
    if (s_kb_peer_ready) {
        host_link_register_kb_peer(s_kb_mac);
    }
    s_rf_inited = true;
    s_rf_wifi_running = true;
    ESP_LOGI(TAG, "ESP-NOW bridge ready mac=%02X:%02X:%02X:%02X:%02X:%02X ch=%u peer=%u",
             s_knob_mac[0], s_knob_mac[1], s_knob_mac[2],
             s_knob_mac[3], s_knob_mac[4], s_knob_mac[5],
             kScanChannels[s_rf_chan_idx], s_kb_peer_ready ? 1 : 0);
}

static void host_link_send_rf_beacon_uart(uint8_t cur_chan)
{
    if (!s_rf_inited) {
        return;
    }
    uint8_t payload[12];
    payload[0] = 0xE0;
    memcpy(payload + 1, s_knob_mac, 6);
    memcpy(payload + 7, s_rf_token, 4);
    payload[11] = cur_chan;
    (void)host_link_send_frame(HOST_MSG_DEVICE_STATUS, payload, sizeof(payload));
}

static void host_link_rx_task(void *arg)
{
    uint8_t buf[64];
    rx_parser_t uart_parser = {0};
    rx_parser_t rf_parser = {0};
    int64_t boot_us = esp_timer_get_time();
    int64_t last_hop_us = 0;
    int64_t last_beacon_us = 0;
    (void)arg;

    while (true) {
        rf_rx_chunk_t chunk;
        while (s_rf_rx_q && xQueueReceive(s_rf_rx_q, &chunk, 0) == pdTRUE) {
            host_link_feed_bytes(&rf_parser, chunk.bytes, chunk.len, true);
        }

        TickType_t uart_wait = (s_rf_inited && !host_link_is_direct_rx_alive())
                                   ? pdMS_TO_TICKS(3)
                                   : pdMS_TO_TICKS(15);
        int n = uart_read_bytes(BOARD_HOST_UART_NUM, buf, sizeof(buf), uart_wait);
        if (n > 0) {
            host_link_feed_bytes(&uart_parser, buf, n, false);
        }

        while (s_rf_rx_q && xQueueReceive(s_rf_rx_q, &chunk, 0) == pdTRUE) {
            host_link_feed_bytes(&rf_parser, chunk.bytes, chunk.len, true);
        }

        int64_t now_us = esp_timer_get_time();
        /* 上电 600ms 内若原生 RX44 未收到包，或进入自定义无线键模式请求预热 RF 桥，则自动启用 ESP-NOW 双向无线桥 */
        bool need_rf = !s_ble_coex_active &&
                       (s_rf_force_start || (!host_link_is_direct_rx_alive() && (now_us - boot_us) > 600000LL));
        if (need_rf) {
            if (!s_rf_inited) {
                host_link_espnow_ensure_started();
                last_hop_us = now_us;
                last_beacon_us = 0;
            }
            if (s_rf_inited && s_rf_wifi_running) {
                if (s_pending_kb_mac_flag) {
                    uint8_t new_mac[6];
                    memcpy(new_mac, s_pending_kb_mac, 6);
                    s_pending_kb_mac_flag = false;
                    uint8_t cur_ch = kScanChannels[s_rf_chan_idx];
                    wifi_second_chan_t sec = WIFI_SECOND_CHAN_NONE;
                    (void)esp_wifi_get_channel(&cur_ch, &sec);
                    bool changed = !s_kb_peer_ready || memcmp(s_kb_mac, new_mac, 6) != 0 || s_kb_ch != cur_ch;
                    memcpy(s_kb_mac, new_mac, 6);
                    s_kb_ch = cur_ch;
                    host_link_register_kb_peer(s_kb_mac);
                    if (changed) {
                        host_link_rf_save_nvs();
                        ESP_LOGI(TAG, "Learned keyboard RF peer %02X:%02X:%02X:%02X:%02X:%02X ch=%u",
                                 s_kb_mac[0], s_kb_mac[1], s_kb_mac[2],
                                 s_kb_mac[3], s_kb_mac[4], s_kb_mac[5], s_kb_ch);
                    }
                }
                if (s_rf_force_reannounce) {
                    s_rf_force_reannounce = false;
                    last_beacon_us = now_us;
                    host_link_send_rf_beacon_uart(kScanChannels[s_rf_chan_idx]);
                }
                bool rf_locked = (s_last_rf_rx_us > 0) && ((now_us - s_last_rf_rx_us) < RF_RX_ALIVE_US);
                if (!rf_locked) {
                    /* 已保存键盘配对信道时，优先长驻该信道（3s）保障离座首包必达，再做扫描跳频 */
                    int64_t hop_interval = (s_kb_peer_ready && kScanChannels[s_rf_chan_idx] == s_kb_ch)
                                               ? 3000000LL
                                               : RF_HOP_INTERVAL_US;
                    if ((now_us - last_hop_us) >= hop_interval) {
                        s_rf_chan_idx = (uint8_t)((s_rf_chan_idx + 1) % 13);
                        uint8_t ch = kScanChannels[s_rf_chan_idx];
                        (void)esp_wifi_set_channel(ch, WIFI_SECOND_CHAN_NONE);
                        last_hop_us = now_us;
                        last_beacon_us = now_us;
                        host_link_send_rf_beacon_uart(ch);
                    } else if (last_beacon_us == 0) {
                        last_beacon_us = now_us;
                        host_link_send_rf_beacon_uart(kScanChannels[s_rf_chan_idx]);
                    }
                } else if ((now_us - last_beacon_us) >= RF_BEACON_LOCKED_US) {
                    last_beacon_us = now_us;
                    host_link_send_rf_beacon_uart(kScanChannels[s_rf_chan_idx]);
                }
            }
        }
    }
}

esp_err_t host_link_init(void)
{
    if (s_uart_mtx == NULL) {
        s_uart_mtx = xSemaphoreCreateMutex();
        if (s_uart_mtx == NULL) {
            return ESP_ERR_NO_MEM;
        }
    }

    uart_config_t cfg = {
        .baud_rate = BOARD_HOST_UART_BAUD,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    if (!uart_is_driver_installed(BOARD_HOST_UART_NUM)) {
        ESP_ERROR_CHECK(uart_driver_install(BOARD_HOST_UART_NUM, 1024, 512, 0, NULL, 0));
    }
    ESP_ERROR_CHECK(uart_param_config(BOARD_HOST_UART_NUM, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(BOARD_HOST_UART_NUM,
                                 BOARD_HOST_UART_TX,
                                 BOARD_HOST_UART_RX,
                                 UART_PIN_NO_CHANGE,
                                 UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(gpio_set_pull_mode(BOARD_HOST_UART_RX, GPIO_PULLUP_ONLY));

    BaseType_t ok = xTaskCreatePinnedToCore(host_link_rx_task, "host_rx", 6144, NULL, 4, NULL, 1);
    if (ok != pdPASS) {
        return ESP_ERR_NO_MEM;
    }

    ESP_LOGI(TAG, "UART%d host link @ %d baud (TX=%d RX=%d, ESP-NOW fallback armed)",
             BOARD_HOST_UART_NUM, BOARD_HOST_UART_BAUD,
             BOARD_HOST_UART_TX, BOARD_HOST_UART_RX);
    return ESP_OK;
}

esp_err_t host_link_send_frame(host_msg_type_t type, const uint8_t *payload, uint8_t len)
{
    if (len > 48) {
        return ESP_ERR_INVALID_SIZE;
    }
    if (s_uart_mtx == NULL) {
        return ESP_ERR_INVALID_STATE;
    }
    if (xSemaphoreTake(s_uart_mtx, pdMS_TO_TICKS(15)) != pdTRUE) {
        return ESP_ERR_TIMEOUT;
    }

    uint8_t frame[2 + 1 + 1 + 1 + 48 + 1];
    uint8_t idx = 0;
    frame[idx++] = HOST_LINK_SOF0;
    frame[idx++] = HOST_LINK_SOF1;
    frame[idx++] = HOST_LINK_VERSION;
    frame[idx++] = (uint8_t)type;
    frame[idx++] = len;
    for (uint8_t i = 0; i < len; i++) {
        frame[idx++] = payload ? payload[i] : 0;
    }
    frame[idx] = host_link_crc8(&frame[2], (uint8_t)(idx - 2));
    idx++;

    int written = uart_write_bytes(BOARD_HOST_UART_NUM, frame, idx);
    xSemaphoreGive(s_uart_mtx);

    /* 离座无线反向 ESP-NOW 上行（LXE 0x02）：自定义键事件/远程命令零延迟直发，遥测限频 4Hz 省电 */
    if (type != HOST_MSG_DEVICE_STATUS && s_rf_inited && s_rf_wifi_running &&
        !s_ble_coex_active && s_kb_peer_ready) {
        bool send_rf = true;
        if (type == HOST_MSG_KNOB_TELEMETRY) {
            int64_t now_us = esp_timer_get_time();
            if ((now_us - s_last_rf_telem_tx_us) < 250000LL) {
                send_rf = false;
            } else {
                s_last_rf_telem_tx_us = now_us;
            }
        }
        if (send_rf) {
            /* 触发按键事件且尚未锁频时，优先回切到记忆的键盘信道确保首包命中 */
            if (type == HOST_MSG_KNOB_INPUT && s_kb_ch >= 1 && s_kb_ch <= 13) {
                int64_t now_us = esp_timer_get_time();
                bool rf_locked = (s_last_rf_rx_us > 0) && ((now_us - s_last_rf_rx_us) < RF_RX_ALIVE_US);
                if (!rf_locked && kScanChannels[s_rf_chan_idx] != s_kb_ch) {
                    s_rf_chan_idx = host_link_find_chan_idx(s_kb_ch);
                    (void)esp_wifi_set_channel(s_kb_ch, WIFI_SECOND_CHAN_NONE);
                }
            }
            uint8_t pkt[8 + sizeof(frame)];
            pkt[0] = 'L';
            pkt[1] = 'X';
            pkt[2] = 'E';
            pkt[3] = 0x02;
            memcpy(pkt + 4, s_rf_token, 4);
            memcpy(pkt + 8, frame, idx);
            (void)esp_now_send(s_kb_mac, pkt, (size_t)(8 + idx));
        }
    }
    return written == idx ? ESP_OK : ESP_FAIL;
}

static host_msg_type_t host_link_map_remote_type(remote_cmd_t cmd)
{
    switch (cmd) {
    case REMOTE_LINK_USB:
    case REMOTE_LINK_BLE:
    case REMOTE_LINK_WIFI:
    case REMOTE_LINK_ESPNOW:
    case REMOTE_LINK_SLE:
    case REMOTE_LINK_BLE_SLOT:
        return HOST_MSG_REMOTE_LINK;
    case REMOTE_LED_HSV:
    case REMOTE_LED_HSV_COMMIT:
        return HOST_MSG_REMOTE_LED_COLOR;
    case REMOTE_LED_BREATH:
    case REMOTE_LED_RHYTHM:
    case REMOTE_LED_MODE_EX:
        return HOST_MSG_REMOTE_LED_MODE;
    case REMOTE_AUDIO_MUTE:
    case REMOTE_AUDIO_UNMUTE:
        return HOST_MSG_REMOTE_AUDIO;
    default:
        return HOST_MSG_DEVICE_STATUS;
    }
}

esp_err_t host_link_send_remote_cmd(remote_cmd_t cmd, uint8_t arg0, uint8_t arg1, uint8_t arg2)
{
    host_msg_type_t type = host_link_map_remote_type(cmd);
    if (type == HOST_MSG_REMOTE_LED_COLOR) {
        uint8_t payload[4] = { (uint8_t)cmd, arg0, arg1, arg2 };
        return host_link_send_frame(type, payload, 4);
    }
    if (cmd == REMOTE_LINK_SLE) {
        uint8_t payload[3] = { 4, 0, 0 };
        return host_link_send_frame(HOST_MSG_REMOTE_LINK, payload, 3);
    }
    if (cmd == REMOTE_LINK_BLE_SLOT) {
        uint8_t payload[3] = { 1, (uint8_t)(0x80u | (arg0 & 0x03u)), 0 };
        return host_link_send_frame(HOST_MSG_REMOTE_LINK, payload, 3);
    }
    if (cmd == REMOTE_LED_MODE_EX) {
        uint8_t payload[3] = { 0x10u, arg0, 0 };
        return host_link_send_frame(HOST_MSG_REMOTE_LED_MODE, payload, 3);
    }
    uint8_t payload[3] = { (uint8_t)cmd, arg0, arg1 };
    return host_link_send_frame(type, payload, 3);
}

esp_err_t host_link_send_knob_input(uint8_t kind, int8_t delta, uint8_t held)
{
    uint8_t payload[3] = { kind, (uint8_t)delta, held };
    return host_link_send_frame(HOST_MSG_KNOB_INPUT, payload, sizeof(payload));
}

esp_err_t host_link_send_pomo_done(uint8_t minutes, uint8_t kind)
{
    uint8_t payload[2] = { minutes, kind };
    return host_link_send_frame(HOST_MSG_POMO_DONE, payload, sizeof(payload));
}

esp_err_t host_link_send_knob_telemetry(uint8_t mode,
                                        uint8_t pressed,
                                        int16_t angle_decideg,
                                        int16_t position,
                                        uint8_t strain_press_pct,
                                        uint8_t strain_debounce_ms,
                                        uint8_t strain_live_load_pct,
                                        uint16_t strain_span_div16,
                                        uint8_t screen_id,
                                        uint8_t focus_idx,
                                        uint8_t sub_value,
                                        uint8_t knob_batt_pct,
                                        uint8_t ui_flags,
                                        uint16_t pomo_rem_sec)
{
    int64_t now_us = esp_timer_get_time();
    bool direct_ok = host_link_is_direct_rx_alive();
    bool rf_ok = (s_last_rf_rx_us > 0) && ((now_us - s_last_rf_rx_us) < RF_RX_ALIVE_US);
    uint8_t pressed_wire = (uint8_t)(((pressed != 0) ? HOST_LINK_TELEM_PRESSED_MASK : 0u) |
                                     (direct_ok ? HOST_LINK_TELEM_DIRECT_RX_OK : 0u) |
                                     (rf_ok ? HOST_LINK_TELEM_HDX_RX_OK : 0u));
    uint8_t payload[18] = {
        mode,
        pressed_wire,
        (uint8_t)(angle_decideg & 0xFF),
        (uint8_t)((uint16_t)angle_decideg >> 8),
        (uint8_t)(position & 0xFF),
        (uint8_t)((uint16_t)position >> 8),
        strain_press_pct,
        strain_debounce_ms,
        strain_live_load_pct,
        (uint8_t)(strain_span_div16 & 0xFF),
        (uint8_t)(strain_span_div16 >> 8),
        screen_id,
        focus_idx,
        sub_value,
        knob_batt_pct,
        ui_flags,
        (uint8_t)(pomo_rem_sec & 0xFF),
        (uint8_t)(pomo_rem_sec >> 8),
    };
    return host_link_send_frame(HOST_MSG_KNOB_TELEMETRY, payload, sizeof(payload));
}
