#include <string.h>
#include <stdio.h>
#include "lx_v3.h"
#include "board.h"
#include "battery_led.h"
#include "ble_keys.h"
#include "bringup_usb.h"
#include "network_link.h"
#include "radio_keys.h"
#include "sle_keys.h"
#include "knob_custom.h"
#include "keypad_link.h"
#include "touch_bar.h"
#include "power_policy.h"
#include "voice_capture.h"
#include "esp_app_desc.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "sdkconfig.h"

#ifdef CONFIG_LX_VOICE_ENABLED
#define LX_V3_VOICE_COMPILED 1
#else
#define LX_V3_VOICE_COMPILED 0
#endif

typedef struct {
    lx_v3_route_t route;
    uint8_t type;
    uint16_t length;
    uint32_t sequence;
    uint32_t session;
    uint8_t payload[LX_PAYLOAD_MAX];
} v3_request_t;

static QueueHandle_t s_queue;
static lx_v3_status_fn_t s_get_status;
static lx_v3_mode_set_fn_t s_set_mode;

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

void lx_v3_set_handlers(lx_v3_status_fn_t get_status, lx_v3_mode_set_fn_t set_mode)
{
    s_get_status = get_status;
    s_set_mode = set_mode;
}

lx_v3_status_t lx_v3_resolve_mode_policy(uint8_t cur_input, uint8_t cur_policy,
                                         uint8_t req_input, uint8_t req_policy,
                                         bool sle_supported,
                                         uint8_t *out_input, uint8_t *out_policy)
{
    if (!out_input || !out_policy) return LX_V3_ERR_INVALID_ARG;
    if (req_input != LX_INPUT_KEEP && req_input > LX_INPUT_SLE) return LX_V3_ERR_INVALID_ARG;
    if (req_policy != LX_USB_POLICY_KEEP && req_policy > LX_USB_POLICY_AUTO) return LX_V3_ERR_INVALID_ARG;

    uint8_t target_input = (req_input == LX_INPUT_KEEP) ? cur_input : req_input;
    if (target_input > LX_INPUT_SLE) return LX_V3_ERR_INVALID_ARG;
    if (target_input == LX_INPUT_SLE && !sle_supported) return LX_V3_ERR_UNSUPPORTED;

    uint8_t target_policy;
    if (target_input == LX_INPUT_USB) {
        if (req_policy != LX_USB_POLICY_KEEP && req_policy != LX_USB_POLICY_HID_CDC)
            return LX_V3_ERR_INVALID_ARG;
        target_policy = LX_USB_POLICY_HID_CDC;
    } else {
        if (req_policy == LX_USB_POLICY_HID_CDC) return LX_V3_ERR_INVALID_ARG;
        if (req_policy == LX_USB_POLICY_KEEP) {
            target_policy = (cur_policy == LX_USB_POLICY_CDC_ONLY ||
                             cur_policy == LX_USB_POLICY_HOST ||
                             cur_policy == LX_USB_POLICY_AUTO)
                                ? cur_policy
                                : LX_USB_POLICY_AUTO;
        } else {
            target_policy = req_policy;
        }
    }

    *out_input = target_input;
    *out_policy = target_policy;
    return LX_V3_OK;
}

static size_t encode_battery_reply(const battery_snapshot_t *snap, uint8_t out[15])
{
    memset(out, 0, 15);
    out[0] = LX_V3_OK;
    out[1] = snap->valid ? 1 : 0;
    out[2] = snap->valid ? snap->percent : LX_V3_UNKNOWN_U8;
    out[3] = (snap->valid && snap->charging_known) ? (snap->charging ? 1 : 0) : LX_V3_UNKNOWN_U8;
    uint8_t flags = 0;
    if (snap->estimated) flags |= 1u << 0;
    if (snap->low_voltage_blocked) flags |= 1u << 1;
    if (snap->low_percent_blocked) flags |= 1u << 2;
    out[4] = flags;
    out[5] = snap->source;
    put16(out + 6, snap->valid ? snap->mv : 0);
    put16(out + 8, (uint16_t)(snap->valid ? snap->ma : 0));
    put32(out + 10, snap->age_ms);
    out[14] = 0;
    return 15;
}

static void send_reply(lx_v3_route_t route, uint8_t reply_type, uint32_t sequence, uint32_t session,
                       const uint8_t *payload, uint16_t length)
{
    if (route == LX_V3_ROUTE_USB) {
        bringup_usb_packet_v3(reply_type, sequence, session, payload, length);
    } else if (route == LX_V3_ROUTE_BLE) {
        ble_keys_v3_send(reply_type, sequence, session, payload, length);
    }
}

static void handle_info_get(const v3_request_t *req)
{
    uint8_t reply[64];
    memset(reply, 0, sizeof(reply));
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_INFO_REPLY, req->sequence, req->session, reply, 1);
        return;
    }

    board_hw_version_t hw = board_hw_version();
    uint32_t caps = LX_V3_CAP_BATTERY |
                    LX_V3_CAP_USB_CDC_ONLY |
                    LX_V3_CAP_BLE_MGMT |
                    LX_V3_CAP_BLE_BAS |
                    LX_V3_CAP_LIGHTING |
                    LX_V3_CAP_POWER_POLICY |
                    LX_V3_CAP_CUSTOM_KEYS |
                    LX_V3_CAP_KNOB_CTRL;
    if (hw == BOARD_HW_V1_SW6224) {
        caps |= LX_V3_CAP_BATTERY_EXACT | LX_V3_CAP_SLE;
    }
#if LX_V3_VOICE_COMPILED
    caps |= LX_V3_CAP_VOICE;
#endif

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);

    const char *ver = esp_app_get_description()->version;
    size_t ver_len = strlen(ver);
    if (ver_len > 32) ver_len = 32;

    reply[0] = LX_V3_OK;
    reply[1] = LX_V3_ROLE_KEYBOARD;
    reply[2] = (uint8_t)hw;
    reply[3] = LX_V3_FLAVOR_MODDED;
    reply[4] = LX_PROTOCOL_V3;
    reply[5] = LX_V3_MINOR;
    put32(reply + 6, caps);
    memcpy(reply + 10, mac, 6);
    put16(reply + 16, LX_PAYLOAD_MAX);
    reply[18] = (uint8_t)ver_len;
    memcpy(reply + 19, ver, ver_len);
    send_reply(req->route, LX_V3_MSG_INFO_REPLY, req->sequence, req->session,
               reply, (uint16_t)(19 + ver_len));
}

static void handle_status_get(const v3_request_t *req)
{
    uint8_t reply[16];
    memset(reply, 0, sizeof(reply));
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_STATUS_REPLY, req->sequence, req->session, reply, 1);
        return;
    }

    lx_v3_runtime_status_t st = {0};
    if (s_get_status) s_get_status(&st);

    ble_v3_status_t ble = {0};
    ble_keys_v3_status(&ble);

    uint8_t usb_flags = 0;
    if (st.usb_role == 0 && bringup_usb_mounted()) usb_flags |= 1u << 0;
    if (st.usb_role == 0 && bringup_usb_hid_enabled()) usb_flags |= 1u << 1;
    if (st.usb_role == 0 && bringup_usb_cdc_active()) usb_flags |= 1u << 2;
    if (st.usb_role == 1 && usb_host_mouse_connected()) usb_flags |= 1u << 3;

    uint8_t link_flags = 0;
    if (ble.connected) link_flags |= 1u << 0;
    if (ble.encrypted) link_flags |= 1u << 1;
    if (ble.advertising) link_flags |= 1u << 2;
    if (st.active_input == LX_INPUT_WIFI && wifi_keys_connected()) link_flags |= 1u << 3;
    if (st.active_input == LX_INPUT_ESPNOW && radio_keys_connected()) link_flags |= 1u << 4;
    if (st.active_input == LX_INPUT_SLE && sle_keys_active()) link_flags |= 1u << 5;
    if (st.switching) link_flags |= 1u << 6;
    if (keypad_link_attached()) link_flags |= 1u << 7;

    uint8_t voice_flags = 0;
#if LX_V3_VOICE_COMPILED
    voice_flags |= 1u << 0;
    if (voice_capture_active()) voice_flags |= 1u << 1;
#endif

    uint32_t uptime_ms = (uint32_t)(esp_timer_get_time() / 1000LL);

    uint8_t power_flags = 0;
    if (power_policy_dark()) power_flags |= 1u << 0;
    if (power_policy_standby()) power_flags |= 1u << 1;

    reply[0] = LX_V3_OK;
    reply[1] = st.active_input;
    reply[2] = st.saved_input;
    reply[3] = st.active_usb_policy;
    reply[4] = st.saved_usb_policy;
    reply[5] = st.usb_role;
    reply[6] = usb_flags;
    reply[7] = link_flags;
    reply[8] = ble.active_slot;
    reply[9] = ble.bond_count;
    put32(reply + 10, uptime_ms);
    reply[14] = voice_flags;
    reply[15] = power_flags;
    send_reply(req->route, LX_V3_MSG_STATUS_REPLY, req->sequence, req->session, reply, sizeof(reply));
}

static void handle_battery_get(const v3_request_t *req)
{
    uint8_t reply[15];
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_BATTERY_REPLY, req->sequence, req->session, reply, 1);
        return;
    }
    battery_snapshot_t snap;
    battery_led_snapshot(&snap);
    size_t len = encode_battery_reply(&snap, reply);
    send_reply(req->route, LX_V3_MSG_BATTERY_REPLY, req->sequence, req->session, reply, (uint16_t)len);
}

static void handle_mode_set(const v3_request_t *req)
{
    uint8_t reply[5] = {LX_V3_ERR_INVALID_ARG, 0, 0, 0, 0};
    if (req->length != 2) {
        send_reply(req->route, LX_V3_MSG_MODE_REPLY, req->sequence, req->session, reply, sizeof(reply));
        return;
    }
    if (!s_set_mode) {
        reply[0] = LX_V3_ERR_UNSUPPORTED;
        send_reply(req->route, LX_V3_MSG_MODE_REPLY, req->sequence, req->session, reply, sizeof(reply));
        return;
    }
    lx_v3_mode_result_t res = s_set_mode(req->payload[0], req->payload[1]);
    reply[0] = (uint8_t)res.status;
    reply[1] = res.target_input;
    reply[2] = res.target_usb_policy;
    reply[3] = res.active_input;
    reply[4] = res.active_usb_policy;
    send_reply(req->route, LX_V3_MSG_MODE_REPLY, req->sequence, req->session, reply, sizeof(reply));
}

static void handle_ble_status_get(const v3_request_t *req)
{
    uint8_t reply[9 + LX_V3_BLE_NAME_MAX + LX_V3_BLE_SLOT_COUNT * 9];
    memset(reply, 0, sizeof(reply));
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_BLE_STATUS_REPLY, req->sequence, req->session, reply, 1);
        return;
    }
    ble_v3_status_t st = {0};
    ble_keys_v3_status(&st);

    uint8_t flags = 0;
    if (st.ble_running) flags |= 1u << 0;
    if (st.connected) flags |= 1u << 1;
    if (st.encrypted) flags |= 1u << 2;
    if (st.advertising) flags |= 1u << 3;
    if (st.pairing_open) flags |= 1u << 4;
    if (st.bas_subscribed) flags |= 1u << 5;
    if (st.mgmt_subscribed) flags |= 1u << 6;

    size_t name_len = strnlen(st.name, LX_V3_BLE_NAME_MAX);
    reply[0] = LX_V3_OK;
    reply[1] = flags;
    reply[2] = st.active_slot;
    reply[3] = LX_V3_BLE_SLOT_COUNT;
    reply[4] = st.bond_count;
    reply[5] = (uint8_t)st.rssi;
    reply[6] = st.power_mode;
    reply[7] = st.current_tx_dbm;
    reply[8] = (uint8_t)name_len;
    memcpy(reply + 9, st.name, name_len);

    size_t off = 9 + name_len;
    for (unsigned i = 0; i < LX_V3_BLE_SLOT_COUNT; i++) {
        uint8_t sflags = 0;
        if (st.slots[i].bonded) sflags |= 1u << 0;
        if (i == st.active_slot) sflags |= 1u << 1;
        if (st.connected && i == st.active_slot) sflags |= 1u << 2;
        reply[off + 0] = (uint8_t)i;
        reply[off + 1] = sflags;
        reply[off + 2] = st.slots[i].bonded ? st.slots[i].peer_addr_type : LX_V3_UNKNOWN_U8;
        memcpy(reply + off + 3, st.slots[i].peer_addr, 6);
        off += 9;
    }
    send_reply(req->route, LX_V3_MSG_BLE_STATUS_REPLY, req->sequence, req->session, reply, (uint16_t)off);
}

static void handle_ble_action(const v3_request_t *req)
{
    uint8_t reply[4] = {LX_V3_ERR_INVALID_ARG, 0, 0, 0};
    if (req->length < 1) {
        send_reply(req->route, LX_V3_MSG_BLE_ACTION_REPLY, req->sequence, req->session, reply, sizeof(reply));
        return;
    }
    uint8_t op = req->payload[0];
    uint8_t active_slot = 0, bond_count = 0;
    lx_v3_status_t rc = ble_keys_v3_action(op, req->payload + 1, req->length - 1, &active_slot, &bond_count);
    reply[0] = (uint8_t)rc;
    reply[1] = op;
    reply[2] = active_slot;
    reply[3] = bond_count;
    send_reply(req->route, LX_V3_MSG_BLE_ACTION_REPLY, req->sequence, req->session, reply, sizeof(reply));
    if (rc == LX_V3_OK) {
        if (req->route == LX_V3_ROUTE_BLE) vTaskDelay(pdMS_TO_TICKS(60));
        ble_keys_v3_apply_pending();
    }
}

static void handle_knob_get(const v3_request_t *req)
{
    uint8_t reply[1 + LX_KNOB_WIRE_BYTES];
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_KNOB_REPLY, req->sequence, req->session, reply, 1);
        return;
    }
    reply[0] = LX_V3_OK;
    size_t n = knob_custom_encode_wire(reply + 1);
    send_reply(req->route, LX_V3_MSG_KNOB_REPLY, req->sequence, req->session, reply, (uint16_t)(1 + n));
}

static void handle_knob_set(const v3_request_t *req)
{
    uint8_t reply[1 + LX_KNOB_WIRE_BYTES];
    lx_v3_status_t rc = knob_custom_save_wire(req->payload, req->length);
    reply[0] = (uint8_t)rc;
    size_t n = knob_custom_encode_wire(reply + 1);
    send_reply(req->route, LX_V3_MSG_KNOB_REPLY, req->sequence, req->session, reply, (uint16_t)(1 + n));
}

static void handle_knob_action(const v3_request_t *req)
{
    uint8_t reply[6] = {LX_V3_ERR_INVALID_ARG, 0, 0, 0, 0, 0};
    (void)knob_custom_v3_action(req->payload, req->length, reply);
    send_reply(req->route, LX_V3_MSG_KNOB_ACTION_REPLY, req->sequence, req->session, reply, sizeof(reply));
}

static void handle_knob_telem_get(const v3_request_t *req)
{
    uint8_t reply[LX_KNOB_TELEM_BYTES];
    if (req->length != 0) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_KNOB_TELEM_REPLY, req->sequence, req->session, reply, 1);
        return;
    }
    size_t n = knob_custom_encode_telemetry(reply);
    send_reply(req->route, LX_V3_MSG_KNOB_TELEM_REPLY, req->sequence, req->session, reply, (uint16_t)n);
}

static void handle_scan_diag_get(const v3_request_t *req)
{
    uint8_t reply[64];
    if (req->length > 1 || (req->length == 1 && req->payload[0] > 1)) {
        reply[0] = LX_V3_ERR_INVALID_ARG;
        send_reply(req->route, LX_V3_MSG_SCAN_DIAG_REPLY, req->sequence, req->session, reply, 1);
        return;
    }
    bool reset = (req->length == 1 && req->payload[0] == 1);
    size_t n = touch_bar_encode_diag(reset, reply, sizeof(reply));
    send_reply(req->route, LX_V3_MSG_SCAN_DIAG_REPLY, req->sequence, req->session, reply, (uint16_t)n);
}

static void v3_task(void *arg)
{
    (void)arg;
    v3_request_t req;
    while (xQueueReceive(s_queue, &req, portMAX_DELAY) == pdTRUE) {
        switch (req.type) {
            case LX_V3_MSG_INFO_GET:       handle_info_get(&req); break;
            case LX_V3_MSG_STATUS_GET:     handle_status_get(&req); break;
            case LX_V3_MSG_BATTERY_GET:    handle_battery_get(&req); break;
            case LX_V3_MSG_MODE_SET:       handle_mode_set(&req); break;
            case LX_V3_MSG_BLE_STATUS_GET: handle_ble_status_get(&req); break;
            case LX_V3_MSG_BLE_ACTION:     handle_ble_action(&req); break;
            case LX_V3_MSG_KNOB_GET:       handle_knob_get(&req); break;
            case LX_V3_MSG_KNOB_SET:       handle_knob_set(&req); break;
            case LX_V3_MSG_KNOB_ACTION:    handle_knob_action(&req); break;
            case LX_V3_MSG_KNOB_TELEM_GET: handle_knob_telem_get(&req); break;
            case LX_V3_MSG_SCAN_DIAG_GET:  handle_scan_diag_get(&req); break;
            default: {
                uint8_t err_payload[2] = {LX_V3_ERR_UNSUPPORTED, req.type};
                send_reply(req.route, LX_V3_MSG_ERROR_REPLY, req.sequence, req.session,
                           err_payload, sizeof(err_payload));
                break;
            }
        }
    }
}

esp_err_t lx_v3_start(void)
{
    if (s_queue) return ESP_OK;
    s_queue = xQueueCreate(4, sizeof(v3_request_t));
    if (!s_queue) return ESP_ERR_NO_MEM;
    /* Internal RAM stack so NVS writes during MODE_SET / BLE_ACTION stay cache-safe. */
    if (xTaskCreatePinnedToCoreWithCaps(v3_task, "lx_v3", 4096, NULL, 3, NULL, 0,
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) != pdPASS) {
        vQueueDelete(s_queue);
        s_queue = NULL;
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void lx_v3_receive(lx_v3_route_t route, const lx_packet_t *packet)
{
    if (!s_queue || !packet || packet->version != LX_PROTOCOL_V3 || packet->length > LX_PAYLOAD_MAX)
        return;
    v3_request_t req = {
        .route = route,
        .type = packet->type,
        .length = packet->length,
        .sequence = packet->sequence,
        .session = packet->session,
    };
    if (req.length) memcpy(req.payload, packet->payload, req.length);
    if (xQueueSend(s_queue, &req, 0) != pdTRUE) {
        uint8_t busy[2] = {LX_V3_ERR_BUSY, packet->type};
        send_reply(route, LX_V3_MSG_ERROR_REPLY, packet->sequence, packet->session, busy, sizeof(busy));
    }
}

unsigned lx_v3_selftest(void)
{
    unsigned errors = 0;
    uint8_t in = 0, pol = 0;

    /* USB requires HID+CDC; explicit CDC_ONLY, HOST or AUTO with USB must fail. */
    if (lx_v3_resolve_mode_policy(0, 0, 0, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_OK ||
        in != 0 || pol != LX_USB_POLICY_HID_CDC) errors++;
    if (lx_v3_resolve_mode_policy(0, 0, 0, LX_USB_POLICY_CDC_ONLY, true, &in, &pol) != LX_V3_ERR_INVALID_ARG)
        errors++;
    if (lx_v3_resolve_mode_policy(0, 0, 0, LX_USB_POLICY_HOST, true, &in, &pol) != LX_V3_ERR_INVALID_ARG)
        errors++;
    if (lx_v3_resolve_mode_policy(0, 0, 0, LX_USB_POLICY_AUTO, true, &in, &pol) != LX_V3_ERR_INVALID_ARG)
        errors++;

    /* Wireless rejects HID+CDC; defaults to AUTO when switching from USB, and allows AUTO/CDC_ONLY/HOST. */
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_BLE, LX_USB_POLICY_HID_CDC, true, &in, &pol) != LX_V3_ERR_INVALID_ARG)
        errors++;
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_BLE, LX_USB_POLICY_CDC_ONLY, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_BLE || pol != LX_USB_POLICY_CDC_ONLY) errors++;
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_BLE, LX_USB_POLICY_AUTO, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_BLE || pol != LX_USB_POLICY_AUTO) errors++;
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_BLE, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_BLE || pol != LX_USB_POLICY_AUTO) errors++;
    /* Switching between wireless modes with KEEP preserves AUTO or developer overrides. */
    if (lx_v3_resolve_mode_policy(LX_INPUT_BLE, LX_USB_POLICY_AUTO, LX_INPUT_ESPNOW, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_ESPNOW || pol != LX_USB_POLICY_AUTO) errors++;
    if (lx_v3_resolve_mode_policy(LX_INPUT_BLE, LX_USB_POLICY_CDC_ONLY, LX_INPUT_ESPNOW, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_ESPNOW || pol != LX_USB_POLICY_CDC_ONLY) errors++;
    if (lx_v3_resolve_mode_policy(LX_INPUT_BLE, LX_USB_POLICY_HOST, LX_INPUT_WIFI, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_WIFI || pol != LX_USB_POLICY_HOST) errors++;

    /* SLE rejected on original hardware, accepted on modded hardware. */
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_SLE, LX_USB_POLICY_AUTO, false, &in, &pol) != LX_V3_ERR_UNSUPPORTED)
        errors++;
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_SLE, LX_USB_POLICY_AUTO, true, &in, &pol) != LX_V3_OK ||
        in != LX_INPUT_SLE || pol != LX_USB_POLICY_AUTO) errors++;

    /* Out-of-range checks. */
    if (lx_v3_resolve_mode_policy(0, 0, 5, LX_USB_POLICY_KEEP, true, &in, &pol) != LX_V3_ERR_INVALID_ARG) errors++;
    if (lx_v3_resolve_mode_policy(0, 0, LX_INPUT_BLE, 4, true, &in, &pol) != LX_V3_ERR_INVALID_ARG) errors++;

    /* Battery encoding: invalid must report percent=0xFF, charging=0xFF, mv=0. */
    battery_snapshot_t bad = {
        .valid = false, .estimated = true, .charging_known = false,
        .source = LX_V3_BATT_SRC_INA219, .percent = LX_V3_UNKNOWN_U8, .age_ms = LX_V3_UNKNOWN_U32
    };
    uint8_t bbuf[15];
    if (encode_battery_reply(&bad, bbuf) != 15 || bbuf[0] != LX_V3_OK || bbuf[1] != 0 ||
        bbuf[2] != 0xFF || bbuf[3] != 0xFF || bbuf[6] != 0 || bbuf[7] != 0) errors++;

    /* Battery encoding: SW6224 exact valid charging sample. */
    battery_snapshot_t good = {
        .valid = true, .estimated = false, .charging_known = true, .charging = true,
        .source = LX_V3_BATT_SRC_SW6224, .percent = 87, .mv = 4120, .ma = 150, .age_ms = 250
    };
    if (encode_battery_reply(&good, bbuf) != 15 || bbuf[1] != 1 || bbuf[2] != 87 ||
        bbuf[3] != 1 || (bbuf[4] & 1) != 0 || bbuf[5] != LX_V3_BATT_SRC_SW6224) errors++;

    return errors;
}
