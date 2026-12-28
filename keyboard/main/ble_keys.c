#include <stdio.h>
#include <string.h>
#include "ble_keys.h"
#include "diag_log.h"
#include "battery_led.h"
#include "bringup_usb.h"
#include "lx_v3.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_bt.h"
#include "nvs.h"
#include "mouse_queue.h"
#include "consumer_queue.h"
#include "link_control.h"
#include "nimble/nimble_port.h"
#include "nimble/nimble_port_freertos.h"
#include "host/ble_hs.h"
#include "host/ble_gap.h"
#include "host/ble_att.h"
#include "services/gap/ble_svc_gap.h"
#include "services/gatt/ble_svc_gatt.h"
#include "store/config/ble_store_config.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/* IDF's store initializer is exported but absent from its public header. */
void ble_store_config_init(void);

#define BLE_DEFAULT_NAME "LX Keyboard Dev"
#define BLE_ADV_NAME_MAX 18u

typedef struct { lx_key_report_t report; uint32_t sequence; int64_t event_us; } item_t;
typedef struct { uint32_t sequence; int64_t event_us, sent_us, accepted_us; } trace_t;
typedef struct { uint8_t valid; uint8_t peer_type; uint8_t peer_addr[6]; } ble_slot_nvs_t;

static trace_t *s_trace;
static unsigned s_trace_count;
static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static item_t s_queue[32], s_latest;
static int64_t s_key_delivered_us;
static unsigned s_head, s_count;
static TaskHandle_t s_task;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static uint16_t s_key_handle, s_boot_handle, s_mouse_handle, s_consumer_handle;
static uint16_t s_bas_handle, s_v3_handle;
static bool s_mouse_sub, s_consumer_sub, s_bas_sub, s_v3_sub;
static uint16_t s_consumer_current;
static lx_mouse_queue_t s_mouse;
static lx_consumer_queue_t s_consumer;
static lx_mouse_report_t s_mouse_current;
static uint16_t s_interval;
static uint16_t s_latency;
static bool s_encrypted, s_key_sub, s_boot_sub, s_resync, s_suspended;
static bool s_cancel_pending;
static bool s_advertising, s_pairing_open;
static volatile bool s_started;
static volatile bool s_running;
static volatile bool s_stopping;
static volatile bool s_host_synced;
static bool s_standby;
static int s_sleep = -1;
static uint8_t s_protocol = 1, s_leds;
static uint32_t s_sent, s_full, s_errors;
static esp_power_level_t s_power = ESP_PWR_LVL_P20;
static unsigned s_strong_samples;
static esp_err_t s_power_result = ESP_OK;
static esp_err_t s_adv_power_result = ESP_OK;
static lx_key_report_t s_current;

/* Persistent BLE management config (also readable/writable when BLE is inactive). */
static uint8_t s_active_slot;
static uint8_t s_power_mode = LX_V3_BLE_PWR_AUTO;
static uint8_t s_wipe_mask;
static char s_ble_name[LX_V3_BLE_NAME_MAX + 1] = BLE_DEFAULT_NAME;
static ble_slot_nvs_t s_slots[LX_V3_BLE_SLOT_COUNT];
static bool s_config_loaded;

/* Battery notification deduplication and v3 stream reassembly. */
static uint8_t s_last_bas_percent = LX_V3_UNKNOWN_U8;
static int64_t s_last_bas_us;
static lx_stream_t s_v3_stream;

/* Deferred live radio transition so BLE v3 replies leave before disconnect. */
static bool s_pending_radio_op;
static bool s_pending_disconnect_only;
static bool s_pending_open_pairing;
static bool s_pending_clear_store;

static const uint8_t s_info[] = {0x11, 0x01, 0, 3};
static const uint8_t s_pnp[] = {2, 0x3a, 0x30, 0x01, 0x40, 0x00, 0x01};
static const uint8_t s_key_ref[] = {1, 1}, s_led_ref[] = {1, 2}, s_mouse_ref[] = {2, 1}, s_consumer_ref[] = {3, 1};
enum { INFO = 1, MAP, KEYS, LEDS, PROTOCOL, CONTROL, MOUSE, CONSUMER, PNP };

static void release_all_inputs(void)
{
    lx_mouse_sample_t mouse_release = {0};
    ble_keys_cancel_pending();
    ble_mouse_submit(&mouse_release);
    ble_consumer_submit(0);
}

static uint8_t count_bonded_slots_locked(void)
{
    uint8_t n = 0;
    for (unsigned i = 0; i < LX_V3_BLE_SLOT_COUNT; i++) {
        if (s_slots[i].valid) n++;
    }
    return n;
}

static esp_err_t save_ble_nvs(void)
{
    uint8_t slot, pwr, wipe;
    char name[LX_V3_BLE_NAME_MAX + 1];
    ble_slot_nvs_t slots[LX_V3_BLE_SLOT_COUNT];
    portENTER_CRITICAL(&s_lock);
    slot = s_active_slot;
    pwr = s_power_mode;
    wipe = s_wipe_mask;
    memcpy(name, s_ble_name, sizeof(name));
    memcpy(slots, s_slots, sizeof(slots));
    portEXIT_CRITICAL(&s_lock);

    nvs_handle_t h;
    esp_err_t rc = nvs_open("lx_ble", NVS_READWRITE, &h);
    if (rc != ESP_OK) return rc;
    rc = nvs_set_u8(h, "slot", slot);
    if (rc == ESP_OK) rc = nvs_set_u8(h, "power_mode", pwr);
    if (rc == ESP_OK) rc = nvs_set_u8(h, "wipe_mask", wipe);
    if (rc == ESP_OK) rc = nvs_set_str(h, "name", name);
    if (rc == ESP_OK) rc = nvs_set_blob(h, "slots_v1", slots, sizeof(slots));
    if (rc == ESP_OK) rc = nvs_commit(h);
    nvs_close(h);
    return rc;
}

void ble_keys_config_init(void)
{
    if (s_config_loaded) return;
    uint8_t slot = 0, pwr = LX_V3_BLE_PWR_AUTO, wipe = 0;
    char name[LX_V3_BLE_NAME_MAX + 1] = BLE_DEFAULT_NAME;
    ble_slot_nvs_t slots[LX_V3_BLE_SLOT_COUNT];
    memset(slots, 0, sizeof(slots));

    nvs_handle_t h;
    if (nvs_open("lx_ble", NVS_READONLY, &h) == ESP_OK) {
        uint8_t v = 0;
        if (nvs_get_u8(h, "slot", &v) == ESP_OK && v < LX_V3_BLE_SLOT_COUNT) slot = v;
        if (nvs_get_u8(h, "power_mode", &v) == ESP_OK && v <= LX_V3_BLE_PWR_LOW) pwr = v;
        if (nvs_get_u8(h, "wipe_mask", &v) == ESP_OK) wipe = v;
        size_t nlen = sizeof(name);
        if (nvs_get_str(h, "name", name, &nlen) != ESP_OK || nlen <= 1 || nlen > sizeof(name)) {
            strncpy(name, BLE_DEFAULT_NAME, sizeof(name) - 1);
            name[sizeof(name) - 1] = 0;
        }
        size_t slen = sizeof(slots);
        if (nvs_get_blob(h, "slots_v1", slots, &slen) != ESP_OK || slen != sizeof(slots)) {
            memset(slots, 0, sizeof(slots));
        }
        nvs_close(h);
    }

    portENTER_CRITICAL(&s_lock);
    s_active_slot = slot;
    s_power_mode = pwr;
    s_wipe_mask = wipe;
    memcpy(s_ble_name, name, sizeof(s_ble_name));
    memcpy(s_slots, slots, sizeof(s_slots));
    s_config_loaded = true;
    portEXIT_CRITICAL(&s_lock);
}

static void slot_random_address(uint8_t slot, uint8_t address[6])
{
    uint8_t mac[6];
    esp_read_mac(mac, ESP_MAC_BT);
    for (unsigned i = 0; i < 6; i++) address[i] = mac[5 - i];
    /* Slot 0 stays identical to legacy firmware identity; slots 1..2 use distinct static random addresses. */
    address[5] |= 0xc0;
    address[0] = (uint8_t)(address[0] + (slot % LX_V3_BLE_SLOT_COUNT));
}

static int apply_active_slot_identity(void)
{
    uint8_t slot;
    portENTER_CRITICAL(&s_lock);
    slot = s_active_slot;
    portEXIT_CRITICAL(&s_lock);
    uint8_t address[6];
    slot_random_address(slot, address);
    int rc = ble_hs_id_set_rnd(address);
    printf("LX_BLE slot=%u identity=%02x:%02x:%02x:%02x:%02x:%02x result=%d\n",
           slot, address[5], address[4], address[3], address[2], address[1], address[0], rc);
    return rc;
}

void ble_consumer_submit(uint16_t usage)
{
    if (!s_running) return;
    portENTER_CRITICAL(&s_lock);
    lx_consumer_push(&s_consumer, usage);
    portEXIT_CRITICAL(&s_lock);
    if (s_task) xTaskNotifyGive(s_task);
}

static int access_value(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr;
    uintptr_t kind = (uintptr_t)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_DSC)
        return os_mbuf_append(ctxt->om, arg, 2) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    if (ctxt->op == BLE_GATT_ACCESS_OP_WRITE_CHR) {
        uint8_t value;
        if (OS_MBUF_PKTLEN(ctxt->om) != 1 || ble_hs_mbuf_to_flat(ctxt->om, &value, 1, NULL))
            return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
        if ((kind == PROTOCOL || kind == CONTROL) && value > 1) return BLE_ATT_ERR_VALUE_NOT_ALLOWED;
        portENTER_CRITICAL(&s_lock);
        if (kind == LEDS) s_leds = value;
        else if (kind == PROTOCOL) { s_protocol = value; s_resync = true; }
        else if (kind == CONTROL) { s_suspended = value == 0; s_resync = true; }
        portEXIT_CRITICAL(&s_lock);
        return 0;
    }
    const void *data = NULL;
    uint16_t length = 0;
    lx_key_report_t current;
    uint16_t consumer;
    portENTER_CRITICAL(&s_lock);
    current = s_current;
    consumer = s_consumer_current;
    portEXIT_CRITICAL(&s_lock);
    switch (kind) {
        case INFO: data = s_info; length = sizeof(s_info); break;
        case MAP: data = bringup_hid_descriptor(&length); break;
        case KEYS: data = &current; length = 8; break;
        case LEDS: data = &s_leds; length = 1; break;
        case PROTOCOL: data = &s_protocol; length = 1; break;
        case PNP: data = s_pnp; length = sizeof(s_pnp); break;
        case MOUSE: data = &s_mouse_current; length = 5; break;
        case CONSUMER: data = &consumer; length = 2; break;
        default: return BLE_ATT_ERR_UNLIKELY;
    }
    return os_mbuf_append(ctxt->om, data, length) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

static int access_battery(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op != BLE_GATT_ACCESS_OP_READ_CHR) return BLE_ATT_ERR_UNLIKELY;
    battery_snapshot_t snap;
    battery_led_snapshot(&snap);
    if (!snap.valid || snap.percent > 100) return BLE_ATT_ERR_UNLIKELY;
    return os_mbuf_append(ctxt->om, &snap.percent, 1) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
}

#define REF(value) (struct ble_gatt_dsc_def[]){{.uuid=BLE_UUID16_DECLARE(0x2908),.att_flags=BLE_ATT_F_READ,.access_cb=access_value,.arg=(void *)(value)},{0}}
#define READ BLE_GATT_CHR_F_READ
#define IN (READ|BLE_GATT_CHR_F_NOTIFY|BLE_GATT_CHR_F_READ_ENC)
#define OUT (READ|BLE_GATT_CHR_F_WRITE|BLE_GATT_CHR_F_WRITE_NO_RSP|BLE_GATT_CHR_F_WRITE_ENC)

static const ble_uuid128_t control_service = BLE_UUID128_INIT(
    0x01,0x00,0xa1,0x2a,0x8b,0x7c,0x12,0xa6,0x45,0x4e,0x63,0x48,0x01,0xc0,0xb8,0x7d);
static const ble_uuid128_t control_characteristic = BLE_UUID128_INIT(
    0x01,0x00,0xa1,0x2a,0x8b,0x7c,0x12,0xa6,0x45,0x4e,0x63,0x48,0x02,0xc0,0xb8,0x7d);
static const ble_uuid128_t v3_characteristic = BLE_UUID128_INIT(
    0x01,0x00,0xa1,0x2a,0x8b,0x7c,0x12,0xa6,0x45,0x4e,0x63,0x48,0x03,0xc0,0xb8,0x7d);

static int access_control(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    uint8_t reply[10];
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        link_control_apply(NULL, 0, reply);
        return os_mbuf_append(ctxt->om, reply, sizeof(reply)) ? BLE_ATT_ERR_INSUFFICIENT_RES : 0;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint8_t data[16];
    uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
    if (!length || length > sizeof(data) || ble_hs_mbuf_to_flat(ctxt->om, data, sizeof(data), NULL))
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    return link_control_apply(data, length, reply) == ESP_OK ? 0 : BLE_ATT_ERR_UNLIKELY;
}

static void ble_v3_packet_cb(const lx_packet_t *packet, void *arg)
{
    (void)arg;
    if (packet->version == LX_PROTOCOL_V3) {
        lx_v3_receive(LX_V3_ROUTE_BLE, packet);
    }
}

static int access_v3(uint16_t conn, uint16_t attr, struct ble_gatt_access_ctxt *ctxt, void *arg)
{
    (void)conn; (void)attr; (void)arg;
    if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
        const uint8_t banner[4] = {LX_PROTOCOL_V3, LX_V3_MINOR, LX_PAYLOAD_MAX, 0};
        return os_mbuf_append(ctxt->om, banner, sizeof(banner)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
    }
    if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) return BLE_ATT_ERR_UNLIKELY;
    uint16_t length = OS_MBUF_PKTLEN(ctxt->om);
    uint8_t chunk[LX_PACKET_MAX];
    if (!length || length > sizeof(chunk) || ble_hs_mbuf_to_flat(ctxt->om, chunk, sizeof(chunk), NULL))
        return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
    lx_stream_feed_any(&s_v3_stream, chunk, length, ble_v3_packet_cb, NULL);
    return 0;
}

static const struct ble_gatt_svc_def services[] = {
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x1812), .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = BLE_UUID16_DECLARE(0x2a4a), .access_cb = access_value, .arg = (void *)INFO, .flags = READ},
        {.uuid = BLE_UUID16_DECLARE(0x2a4b), .access_cb = access_value, .arg = (void *)MAP, .flags = READ},
        {.uuid = BLE_UUID16_DECLARE(0x2a4c), .access_cb = access_value, .arg = (void *)CONTROL, .flags = BLE_GATT_CHR_F_WRITE_NO_RSP},
        {.uuid = BLE_UUID16_DECLARE(0x2a4e), .access_cb = access_value, .arg = (void *)PROTOCOL, .flags = READ | BLE_GATT_CHR_F_WRITE_NO_RSP},
        {.uuid = BLE_UUID16_DECLARE(0x2a4d), .access_cb = access_value, .arg = (void *)KEYS, .flags = IN, .val_handle = &s_key_handle, .descriptors = REF(s_key_ref)},
        {.uuid = BLE_UUID16_DECLARE(0x2a4d), .access_cb = access_value, .arg = (void *)LEDS, .flags = OUT, .descriptors = REF(s_led_ref)},
        {.uuid = BLE_UUID16_DECLARE(0x2a4d), .access_cb = access_value, .arg = (void *)MOUSE, .flags = IN, .val_handle = &s_mouse_handle, .descriptors = REF(s_mouse_ref)},
        {.uuid = BLE_UUID16_DECLARE(0x2a4d), .access_cb = access_value, .arg = (void *)CONSUMER, .flags = IN, .val_handle = &s_consumer_handle, .descriptors = REF(s_consumer_ref)},
        {.uuid = BLE_UUID16_DECLARE(0x2a22), .access_cb = access_value, .arg = (void *)KEYS, .flags = IN, .val_handle = &s_boot_handle},
        {.uuid = BLE_UUID16_DECLARE(0x2a32), .access_cb = access_value, .arg = (void *)LEDS, .flags = OUT},
        {0}}},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x180a), .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = BLE_UUID16_DECLARE(0x2a50), .access_cb = access_value, .arg = (void *)PNP, .flags = READ},
        {0}}},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = &control_service.u, .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = &control_characteristic.u, .access_cb = access_control,
         .flags = READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP},
        {.uuid = &v3_characteristic.u, .access_cb = access_v3,
         .flags = READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_NOTIFY,
         .val_handle = &s_v3_handle},
        {0}}},
    {.type = BLE_GATT_SVC_TYPE_PRIMARY, .uuid = BLE_UUID16_DECLARE(0x180f), .characteristics = (struct ble_gatt_chr_def[]){
        {.uuid = BLE_UUID16_DECLARE(0x2a19), .access_cb = access_battery, .flags = READ | BLE_GATT_CHR_F_NOTIFY, .val_handle = &s_bas_handle},
        {0}}},
    {0}
};

static void advertise(void);

static void request_conn_params(uint16_t conn, bool standby)
{
    if (conn == BLE_HS_CONN_HANDLE_NONE) return;
    struct ble_gap_upd_params params = standby
        ? (struct ble_gap_upd_params){.itvl_min = 12, .itvl_max = 24, .latency = 16, .supervision_timeout = 600}
        : (struct ble_gap_upd_params){.itvl_min = 6, .itvl_max = 6, .latency = 0, .supervision_timeout = 400};
    int rc = ble_gap_update_params(conn, &params);
    printf("LX_BLE interval_request_us=%u latency=%u standby=%u result=%d\n",
           (unsigned)params.itvl_min * 1250u, (unsigned)params.latency, standby ? 1u : 0u, rc);
}

static void apply_power_profile(void)
{
    uint8_t mode;
    bool standby;
    portENTER_CRITICAL(&s_lock);
    mode = s_power_mode;
    standby = s_standby;
    portEXIT_CRITICAL(&s_lock);
    if (standby || mode == LX_V3_BLE_PWR_LOW) ble_keys_power(false);
    else ble_keys_power(true);
}

static void record_slot_bond(const ble_addr_t *peer)
{
    bool changed = false;
    portENTER_CRITICAL(&s_lock);
    ble_slot_nvs_t *cur = &s_slots[s_active_slot];
    if (!cur->valid || cur->peer_type != peer->type || memcmp(cur->peer_addr, peer->val, 6) != 0) {
        cur->valid = 1;
        cur->peer_type = peer->type;
        memcpy(cur->peer_addr, peer->val, 6);
        changed = true;
    }
    for (unsigned i = 0; i < LX_V3_BLE_SLOT_COUNT; i++) {
        if (i != s_active_slot && s_slots[i].valid &&
            s_slots[i].peer_type == peer->type &&
            memcmp(s_slots[i].peer_addr, peer->val, 6) == 0) {
            memset(&s_slots[i], 0, sizeof(s_slots[i]));
            changed = true;
        }
    }
    s_pairing_open = false;
    portEXIT_CRITICAL(&s_lock);
    if (changed) (void)save_ble_nvs();
}

static int gap_event(struct ble_gap_event *event, void *arg)
{
    (void)arg;
    switch (event->type) {
    case BLE_GAP_EVENT_CONNECT:
        if (event->connect.status) {
            portENTER_CRITICAL(&s_lock);
            s_advertising = false;
            portEXIT_CRITICAL(&s_lock);
            advertise();
            break;
        }
        portENTER_CRITICAL(&s_lock);
        s_conn = event->connect.conn_handle;
        s_advertising = false;
        s_protocol = 1;
        s_encrypted = false;
        s_resync = true;
        s_key_sub = false;
        s_boot_sub = false;
        s_mouse_sub = false;
        s_consumer_sub = false;
        s_bas_sub = false;
        s_v3_sub = false;
        s_suspended = false;
        s_strong_samples = 0;
        s_last_bas_percent = LX_V3_UNKNOWN_U8;
        s_v3_stream.length = 0;
        portEXIT_CRITICAL(&s_lock);
        apply_power_profile();
        {
            bool standby;
            portENTER_CRITICAL(&s_lock);
            standby = s_standby;
            portEXIT_CRITICAL(&s_lock);
            request_conn_params(s_conn, standby);
        }
        ble_gap_security_initiate(s_conn);
        {
            int rc = ble_gap_set_prefered_le_phy(s_conn, BLE_GAP_LE_PHY_1M_MASK, BLE_GAP_LE_PHY_1M_MASK, 0);
            printf("LX_BLE phy_request=1M result=%d\n", rc);
        }
        printf("LX_BLE connected handle=%u slot=%u\n", s_conn, s_active_slot);
        break;
    case BLE_GAP_EVENT_DISCONNECT:
        portENTER_CRITICAL(&s_lock);
        s_conn = BLE_HS_CONN_HANDLE_NONE;
        s_encrypted = false;
        s_key_sub = false;
        s_boot_sub = false;
        s_mouse_sub = false;
        s_consumer_sub = false;
        s_bas_sub = false;
        s_v3_sub = false;
        s_advertising = false;
        s_strong_samples = 0;
        s_v3_stream.length = 0;
        portEXIT_CRITICAL(&s_lock);
        apply_power_profile();
        diag_log_add(DIAG_LVL_WARN, DIAG_CAT_BLE, "ble disconnect reason=%d slot=#%u",
                     event->disconnect.reason, (unsigned)(s_active_slot + 1u));
        printf("LX_BLE disconnected reason=%d\n", event->disconnect.reason);
        if (!s_stopping) {
            (void)apply_active_slot_identity();
            advertise();
        }
        break;
    case BLE_GAP_EVENT_PHY_UPDATE_COMPLETE:
        printf("LX_BLE phy_update=%d tx_phy=%u rx_phy=%u\n",
               event->phy_updated.status, event->phy_updated.tx_phy, event->phy_updated.rx_phy);
        break;
    case BLE_GAP_EVENT_ENC_CHANGE:
    case BLE_GAP_EVENT_CONN_UPDATE: {
        struct ble_gap_conn_desc desc;
        if (!ble_gap_conn_find(s_conn, &desc)) {
            portENTER_CRITICAL(&s_lock);
            s_encrypted = desc.sec_state.encrypted;
            s_interval = desc.conn_itvl;
            s_latency = desc.conn_latency;
            portEXIT_CRITICAL(&s_lock);
            if (event->type == BLE_GAP_EVENT_ENC_CHANGE && desc.sec_state.encrypted && desc.sec_state.bonded) {
                record_slot_bond(&desc.peer_id_addr);
                diag_log_add(DIAG_LVL_INFO, DIAG_CAT_BLE, "ble encrypted slot=#%u itvl=%uus",
                             (unsigned)(s_active_slot + 1u), s_interval * 1250u);
            }
            printf("LX_BLE encrypted=%u interval_us=%u latency=%u\n",
                   s_encrypted, s_interval * 1250, s_latency);
        }
        break;
    }
    case BLE_GAP_EVENT_SUBSCRIBE:
        portENTER_CRITICAL(&s_lock);
        if (event->subscribe.attr_handle == s_key_handle) s_key_sub = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == s_boot_handle) s_boot_sub = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == s_mouse_handle) s_mouse_sub = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == s_consumer_handle) s_consumer_sub = event->subscribe.cur_notify;
        if (event->subscribe.attr_handle == s_bas_handle) {
            s_bas_sub = event->subscribe.cur_notify;
            if (s_bas_sub) s_last_bas_percent = LX_V3_UNKNOWN_U8;
        }
        if (event->subscribe.attr_handle == s_v3_handle) s_v3_sub = event->subscribe.cur_notify;
        s_resync = true;
        portEXIT_CRITICAL(&s_lock);
        if (event->subscribe.attr_handle == s_bas_handle && event->subscribe.cur_notify) {
            battery_snapshot_t snap;
            battery_led_snapshot(&snap);
            if (snap.valid && snap.percent <= 100) ble_keys_notify_battery(snap.percent);
        }
        break;
    case BLE_GAP_EVENT_REPEAT_PAIRING: {
        struct ble_gap_conn_desc desc;
        if (!ble_gap_conn_find(s_conn, &desc)) ble_store_util_delete_peer(&desc.peer_id_addr);
        return BLE_GAP_REPEAT_PAIRING_RETRY;
    }
    default:
        break;
    }
    if (s_task) xTaskNotifyGive(s_task);
    return 0;
}

static void advertise(void)
{
    if (s_stopping) return;
    static ble_uuid16_t hid = BLE_UUID16_INIT(0x1812);
    char name[LX_V3_BLE_NAME_MAX + 1];
    bool slow_adv;
    portENTER_CRITICAL(&s_lock);
    memcpy(name, s_ble_name, sizeof(name));
    slow_adv = s_standby && !s_pairing_open;
    portEXIT_CRITICAL(&s_lock);

    size_t full_len = strnlen(name, LX_V3_BLE_NAME_MAX);
    size_t adv_len = full_len <= BLE_ADV_NAME_MAX ? full_len : BLE_ADV_NAME_MAX;

    struct ble_hs_adv_fields fields = {
        .flags = BLE_HS_ADV_F_DISC_GEN | BLE_HS_ADV_F_BREDR_UNSUP,
        .name = (uint8_t *)name,
        .name_len = (uint8_t)adv_len,
        .name_is_complete = (adv_len == full_len) ? 1 : 0,
        .appearance = 0x3c1,
        .appearance_is_present = 1,
        .uuids16 = &hid,
        .num_uuids16 = 1,
        .uuids16_is_complete = 1,
    };
    struct ble_gap_adv_params params = {
        .conn_mode = BLE_GAP_CONN_MODE_UND,
        .disc_mode = BLE_GAP_DISC_MODE_GEN,
        .itvl_min = slow_adv ? 800 : 48,
        .itvl_max = slow_adv ? 1280 : 80,
    };

    int rc = ble_gap_adv_set_fields(&fields);
    if (!rc && full_len > BLE_ADV_NAME_MAX) {
        struct ble_hs_adv_fields rsp = {
            .name = (uint8_t *)name,
            .name_len = (uint8_t)full_len,
            .name_is_complete = 1,
        };
        (void)ble_gap_adv_rsp_set_fields(&rsp);
    }
    if (!rc) rc = ble_gap_adv_start(BLE_OWN_ADDR_RANDOM, NULL, BLE_HS_FOREVER, &params, gap_event, NULL);
    portENTER_CRITICAL(&s_lock);
    s_advertising = (rc == 0);
    portEXIT_CRITICAL(&s_lock);
    if (!rc) {
        esp_power_level_t adv_pwr = (slow_adv || s_power_mode == LX_V3_BLE_PWR_LOW) ? ESP_PWR_LVL_P9 : ESP_PWR_LVL_P20;
        int before = esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0);
        s_adv_power_result = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0, adv_pwr);
        printf("LX_BLE adv_power_result=%s before_level=%d level=%d slow=%u\n", esp_err_to_name(s_adv_power_result), before,
               (int)esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0), slow_adv ? 1u : 0u);
    }
    printf("LX_BLE advertising=%d slot=%u\n", rc, s_active_slot);
}

static void apply_pending_wipes_on_sync(void)
{
    uint8_t wipe;
    ble_slot_nvs_t slots[LX_V3_BLE_SLOT_COUNT];
    portENTER_CRITICAL(&s_lock);
    wipe = s_wipe_mask;
    memcpy(slots, s_slots, sizeof(slots));
    portEXIT_CRITICAL(&s_lock);
    if (!wipe) return;

    if (wipe == 0xFF) {
        ble_store_clear();
        portENTER_CRITICAL(&s_lock);
        memset(s_slots, 0, sizeof(s_slots));
        s_wipe_mask = 0;
        portEXIT_CRITICAL(&s_lock);
    } else {
        for (unsigned i = 0; i < LX_V3_BLE_SLOT_COUNT; i++) {
            if (!(wipe & (1u << i))) continue;
            if (slots[i].valid) {
                ble_addr_t peer = {.type = slots[i].peer_type};
                memcpy(peer.val, slots[i].peer_addr, 6);
                ble_store_util_delete_peer(&peer);
            }
            portENTER_CRITICAL(&s_lock);
            memset(&s_slots[i], 0, sizeof(s_slots[i]));
            portEXIT_CRITICAL(&s_lock);
        }
        portENTER_CRITICAL(&s_lock);
        s_wipe_mask = 0;
        portEXIT_CRITICAL(&s_lock);
    }
    (void)save_ble_nvs();
}

static void sync_host(void)
{
    s_host_synced = true;
    apply_pending_wipes_on_sync();
    apply_power_profile();
    ble_svc_gatt_changed(0x0001, 0xffff);
    int phy_rc = ble_gap_set_prefered_default_le_phy(BLE_GAP_LE_PHY_1M_MASK, BLE_GAP_LE_PHY_1M_MASK);
    printf("LX_BLE phy_default=1M result=%d\n", phy_rc);
    if (!apply_active_slot_identity()) advertise();
}

static void host_task(void *arg) { (void)arg; nimble_port_run(); nimble_port_freertos_deinit(); }

static bool ready(void)
{
    portENTER_CRITICAL(&s_lock);
    bool ok = s_conn != BLE_HS_CONN_HANDLE_NONE && s_encrypted && !s_suspended && (s_protocol ? s_key_sub : s_boot_sub);
    portEXIT_CRITICAL(&s_lock);
    return ok;
}

static bool send_report(const lx_key_report_t *report)
{
    struct os_mbuf *packet = ble_hs_mbuf_from_flat(report, 8);
    if (!packet) return false;
    portENTER_CRITICAL(&s_lock);
    uint16_t conn = s_conn, handle = s_protocol ? s_key_handle : s_boot_handle;
    portEXIT_CRITICAL(&s_lock);
    int rc = ble_gatts_notify_custom(conn, handle, packet);
    portENTER_CRITICAL(&s_lock);
    if (rc) s_errors++;
    else { s_current = *report; s_sent++; }
    portEXIT_CRITICAL(&s_lock);
    return rc == 0;
}

static void output_task(void *arg)
{
    (void)arg;
    bool connected = false, have = false, release_first = false;
    item_t item = {0}, snapshot = {0};
    lx_mouse_report_t mouse = {0};
    bool mouse_have = false;
    uint16_t consumer = 0;
    bool consumer_have = false;
    int64_t mouse_next = 0;
    while (1) {
        if (!ready()) {
            connected = false; have = false; mouse_have = false; consumer_have = false;
            portENTER_CRITICAL(&s_lock);
            s_count = 0; s_head = 0; s_mouse.count = 0; s_consumer.count = 0;
            portEXIT_CRITICAL(&s_lock);
        } else {
            portENTER_CRITICAL(&s_lock);
            bool resync = s_resync; s_resync = false;
            if (s_cancel_pending) { have = false; release_first = false; s_cancel_pending = false; }
            if (!connected || resync) {
                s_count = 0; s_head = 0; snapshot = s_latest;
                lx_mouse_queue_resync(&s_mouse); mouse_have = false;
                lx_consumer_resync(&s_consumer); consumer_have = false;
            }
            portEXIT_CRITICAL(&s_lock);
            if (!connected || resync) { connected = true; release_first = true; have = false; }
            if (release_first) {
                lx_key_report_t release = {0};
                if (send_report(&release)) { release_first = false; item = snapshot; have = true; }
            } else {
                if (!have) {
                    portENTER_CRITICAL(&s_lock);
                    if (s_count) { item = s_queue[s_head]; s_head = (s_head + 1) % 32; s_count--; have = true; }
                    portEXIT_CRITICAL(&s_lock);
                }
                if (have) {
                    int64_t sent = esp_timer_get_time();
                    if (send_report(&item.report)) {
                        portENTER_CRITICAL(&s_lock);
                        s_key_delivered_us = item.event_us;
                        if (s_trace && s_trace_count < 1200)
                            s_trace[s_trace_count++] = (trace_t){item.sequence, item.event_us, sent, esp_timer_get_time()};
                        portEXIT_CRITICAL(&s_lock);
                        have = false;
                    }
                } else {
                    portENTER_CRITICAL(&s_lock);
                    bool consumer_ready = s_consumer_sub && s_protocol;
                    if (consumer_ready && !consumer_have) consumer_have = lx_consumer_take(&s_consumer, &consumer);
                    bool mouse_ready = s_mouse_sub && s_protocol && esp_timer_get_time() >= mouse_next;
                    if (mouse_ready && !mouse_have) mouse_have = lx_mouse_queue_take(&s_mouse, &mouse);
                    uint16_t conn = s_conn;
                    portEXIT_CRITICAL(&s_lock);
                    if (consumer_ready && consumer_have) {
                        struct os_mbuf *packet = ble_hs_mbuf_from_flat(&consumer, 2);
                        if (packet && !ble_gatts_notify_custom(conn, s_consumer_handle, packet)) {
                            portENTER_CRITICAL(&s_lock); s_consumer_current = consumer; portEXIT_CRITICAL(&s_lock);
                            consumer_have = false;
                        }
                    } else if (mouse_ready && mouse_have) {
                        struct os_mbuf *packet = ble_hs_mbuf_from_flat(&mouse, sizeof(mouse));
                        if (packet && !ble_gatts_notify_custom(conn, s_mouse_handle, packet)) {
                            portENTER_CRITICAL(&s_lock); s_mouse_current = mouse; portEXIT_CRITICAL(&s_lock);
                            mouse_have = false; mouse_next = esp_timer_get_time() + 4000;
                        }
                    }
                }
            }
        }
        ulTaskNotifyTake(pdTRUE, 1);
    }
}

void ble_mouse_submit(const lx_mouse_sample_t *sample)
{
    if (!s_running) return;
    portENTER_CRITICAL(&s_lock);
    lx_mouse_queue_push(&s_mouse, sample);
    portEXIT_CRITICAL(&s_lock);
    if (s_task) xTaskNotifyGive(s_task);
}

void ble_keys_submit(const lx_key_report_t *report, uint32_t sequence, int64_t event_us)
{
    if (!s_running) return;
    item_t item = {.report = *report, .sequence = sequence, .event_us = event_us};
    portENTER_CRITICAL(&s_lock);
    s_latest = item;
    if (s_count < 32) { s_queue[(s_head + s_count) % 32] = item; s_count++; }
    else { s_full++; s_resync = true; }
    portEXIT_CRITICAL(&s_lock);
    if (s_task) xTaskNotifyGive(s_task);
}

bool ble_keys_text_room(bool *pending)
{
    portENTER_CRITICAL(&s_lock);
    bool room = s_count < 2;
    *pending = s_count || s_latest.event_us > s_key_delivered_us;
    portEXIT_CRITICAL(&s_lock);
    return room;
}

void ble_keys_cancel_pending(void)
{
    item_t release = {.event_us = esp_timer_get_time()};
    portENTER_CRITICAL(&s_lock);
    s_head = 0; s_count = 1; s_queue[0] = s_latest = release; s_resync = false; s_cancel_pending = true;
    portEXIT_CRITICAL(&s_lock);
    if (s_task) xTaskNotifyGive(s_task);
}

void ble_keys_notify_battery(uint8_t percent)
{
    if (!s_running || !s_host_synced || s_stopping || percent > 100) return;
    int64_t now = esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    uint16_t conn = s_conn;
    bool sub = s_encrypted && s_bas_sub && conn != BLE_HS_CONN_HANDLE_NONE;
    bool due = sub && (percent != s_last_bas_percent || now - s_last_bas_us >= 30000000LL);
    portEXIT_CRITICAL(&s_lock);
    if (!due) return;

    struct os_mbuf *om = ble_hs_mbuf_from_flat(&percent, 1);
    if (!om) return;
    if (ble_gatts_notify_custom(conn, s_bas_handle, om) == 0) {
        portENTER_CRITICAL(&s_lock);
        s_last_bas_percent = percent;
        s_last_bas_us = now;
        portEXIT_CRITICAL(&s_lock);
    }
}

bool ble_keys_v3_send(uint8_t type, uint32_t sequence, uint32_t session,
                      const void *payload, uint16_t length)
{
    if (!s_running || !s_host_synced || s_stopping) return false;
    portENTER_CRITICAL(&s_lock);
    uint16_t conn = s_conn;
    bool ok = conn != BLE_HS_CONN_HANDLE_NONE && s_encrypted && s_v3_sub;
    portEXIT_CRITICAL(&s_lock);
    if (!ok) return false;

    uint8_t frame[LX_PACKET_MAX];
    size_t total = lx_packet_encode_v3(frame, sizeof(frame), type, sequence, session, payload, length);
    if (!total) return false;

    uint16_t mtu = ble_att_mtu(conn);
    size_t chunk = (mtu > 23) ? (size_t)(mtu - 3) : 20u;
    if (chunk > 244u) chunk = 244u;

    for (size_t off = 0; off < total; off += chunk) {
        size_t n = total - off;
        if (n > chunk) n = chunk;
        bool sent = false;
        for (unsigned attempt = 0; attempt < 4 && !sent; attempt++) {
            struct os_mbuf *om = ble_hs_mbuf_from_flat(frame + off, (uint16_t)n);
            if (!om) { vTaskDelay(pdMS_TO_TICKS(5)); continue; }
            int rc = ble_gatts_notify_custom(conn, s_v3_handle, om);
            if (rc == 0) sent = true;
            else vTaskDelay(pdMS_TO_TICKS(5));
        }
        if (!sent) return false;
    }
    return true;
}

void ble_keys_v3_status(ble_v3_status_t *out)
{
    if (!out) return;
    ble_keys_config_init();
    memset(out, 0, sizeof(*out));
    out->rssi = 127;

    uint16_t conn;
    portENTER_CRITICAL(&s_lock);
    out->ble_running = s_running;
    conn = s_conn;
    out->connected = s_running && conn != BLE_HS_CONN_HANDLE_NONE;
    out->encrypted = out->connected && s_encrypted;
    out->advertising = s_running && s_advertising;
    out->pairing_open = s_running && s_pairing_open;
    out->bas_subscribed = out->connected && s_bas_sub;
    out->mgmt_subscribed = out->connected && s_v3_sub;
    out->active_slot = s_active_slot;
    out->bond_count = count_bonded_slots_locked();
    out->power_mode = s_power_mode;
    out->current_tx_dbm = s_running ? (s_power == ESP_PWR_LVL_P20 ? 20 : 9) : 0;
    memcpy(out->name, s_ble_name, sizeof(out->name));
    for (unsigned i = 0; i < LX_V3_BLE_SLOT_COUNT; i++) {
        out->slots[i].bonded = s_slots[i].valid != 0;
        out->slots[i].peer_addr_type = s_slots[i].valid ? s_slots[i].peer_type : LX_V3_UNKNOWN_U8;
        memcpy(out->slots[i].peer_addr, s_slots[i].peer_addr, 6);
    }
    portEXIT_CRITICAL(&s_lock);

    if (out->connected && s_host_synced) {
        int8_t rssi = 127;
        if (ble_gap_conn_rssi(conn, &rssi) == 0 && rssi >= -127 && rssi <= 20) {
            out->rssi = rssi;
        }
    }
}

static void schedule_radio_transition(bool disconnect_only, bool open_pairing, bool clear_store)
{
    portENTER_CRITICAL(&s_lock);
    s_pending_radio_op = true;
    s_pending_disconnect_only = disconnect_only;
    s_pending_open_pairing = open_pairing;
    s_pending_clear_store = clear_store;
    portEXIT_CRITICAL(&s_lock);
}

void ble_keys_v3_apply_pending(void)
{
    bool run, disconnect_only, open_pairing, clear_store;
    portENTER_CRITICAL(&s_lock);
    run = s_pending_radio_op;
    disconnect_only = s_pending_disconnect_only;
    open_pairing = s_pending_open_pairing;
    clear_store = s_pending_clear_store;
    s_pending_radio_op = false;
    s_pending_disconnect_only = false;
    s_pending_open_pairing = false;
    s_pending_clear_store = false;
    portEXIT_CRITICAL(&s_lock);
    if (!run || !s_running || !s_host_synced) return;

    release_all_inputs();
    portENTER_CRITICAL(&s_lock);
    uint16_t conn = s_conn;
    if (!disconnect_only) s_pairing_open = open_pairing;
    portEXIT_CRITICAL(&s_lock);

    if (disconnect_only) {
        if (conn != BLE_HS_CONN_HANDLE_NONE) {
            (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }
        return;
    }

    (void)ble_gap_adv_stop();
    if (clear_store) {
        if (conn != BLE_HS_CONN_HANDLE_NONE) {
            (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }
        ble_store_clear();
        if (conn == BLE_HS_CONN_HANDLE_NONE) {
            (void)apply_active_slot_identity();
            advertise();
        }
        return;
    }

    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        /* GAP disconnect callback will apply the active slot address and restart advertising. */
        (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    } else {
        (void)apply_active_slot_identity();
        advertise();
    }
}

lx_v3_status_t ble_keys_v3_action(uint8_t op, const uint8_t *args, size_t arg_len,
                                  uint8_t *out_active_slot, uint8_t *out_bond_count)
{
    ble_keys_config_init();
    lx_v3_status_t status = LX_V3_ERR_INVALID_ARG;

    switch (op) {
    case LX_V3_BLE_OP_PAIRING_START: {
        if (arg_len > 1) { status = LX_V3_ERR_INVALID_ARG; break; }
        if (!s_running || !s_host_synced) { status = LX_V3_ERR_BUSY; break; }
        if (arg_len == 1) {
            if (args[0] >= LX_V3_BLE_SLOT_COUNT) { status = LX_V3_ERR_INVALID_ARG; break; }
            portENTER_CRITICAL(&s_lock);
            s_active_slot = args[0];
            portEXIT_CRITICAL(&s_lock);
            if (save_ble_nvs() != ESP_OK) { status = LX_V3_ERR_FAILED; break; }
        }
        schedule_radio_transition(false, true, false);
        status = LX_V3_OK;
        break;
    }
    case LX_V3_BLE_OP_SELECT_SLOT: {
        if (arg_len != 1 || args[0] >= LX_V3_BLE_SLOT_COUNT) { status = LX_V3_ERR_INVALID_ARG; break; }
        bool changed;
        portENTER_CRITICAL(&s_lock);
        changed = s_active_slot != args[0];
        s_active_slot = args[0];
        portEXIT_CRITICAL(&s_lock);
        if (changed && save_ble_nvs() != ESP_OK) { status = LX_V3_ERR_FAILED; break; }
        if (changed && s_running && s_host_synced) {
            schedule_radio_transition(false, false, false);
        }
        status = LX_V3_OK;
        break;
    }
    case LX_V3_BLE_OP_CLEAR_SLOT: {
        if (arg_len != 1 || args[0] >= LX_V3_BLE_SLOT_COUNT) { status = LX_V3_ERR_INVALID_ARG; break; }
        uint8_t slot = args[0];
        ble_slot_nvs_t rec;
        bool is_active;
        portENTER_CRITICAL(&s_lock);
        rec = s_slots[slot];
        is_active = (slot == s_active_slot);
        memset(&s_slots[slot], 0, sizeof(s_slots[slot]));
        if (!s_running) s_wipe_mask |= (uint8_t)(1u << slot);
        portEXIT_CRITICAL(&s_lock);
        if (s_running && s_host_synced && rec.valid) {
            ble_addr_t peer = {.type = rec.peer_type};
            memcpy(peer.val, rec.peer_addr, 6);
            (void)ble_store_util_delete_peer(&peer);
        }
        if (save_ble_nvs() != ESP_OK) { status = LX_V3_ERR_FAILED; break; }
        if (s_running && s_host_synced && is_active) {
            schedule_radio_transition(false, true, false);
        }
        status = LX_V3_OK;
        break;
    }
    case LX_V3_BLE_OP_CLEAR_ALL: {
        if (arg_len != 0) { status = LX_V3_ERR_INVALID_ARG; break; }
        portENTER_CRITICAL(&s_lock);
        memset(s_slots, 0, sizeof(s_slots));
        s_wipe_mask = s_running ? 0 : 0xFF;
        portEXIT_CRITICAL(&s_lock);
        if (s_running && s_host_synced) {
            schedule_radio_transition(false, true, true);
        }
        status = (save_ble_nvs() == ESP_OK) ? LX_V3_OK : LX_V3_ERR_FAILED;
        break;
    }
    case LX_V3_BLE_OP_DISCONNECT: {
        if (arg_len != 0) { status = LX_V3_ERR_INVALID_ARG; break; }
        if (!s_running || !s_host_synced) { status = LX_V3_ERR_BUSY; break; }
        schedule_radio_transition(true, false, false);
        status = LX_V3_OK;
        break;
    }
    case LX_V3_BLE_OP_SET_POWER_MODE: {
        if (arg_len != 1 || args[0] > LX_V3_BLE_PWR_LOW) { status = LX_V3_ERR_INVALID_ARG; break; }
        bool changed;
        portENTER_CRITICAL(&s_lock);
        changed = s_power_mode != args[0];
        s_power_mode = args[0];
        s_strong_samples = 0;
        portEXIT_CRITICAL(&s_lock);
        if (changed && save_ble_nvs() != ESP_OK) { status = LX_V3_ERR_FAILED; break; }
        if (s_running && s_host_synced) apply_power_profile();
        status = LX_V3_OK;
        break;
    }
    case LX_V3_BLE_OP_SET_NAME: {
        if (arg_len < 1 || arg_len > LX_V3_BLE_NAME_MAX || memchr(args, 0, arg_len) != NULL) {
            status = LX_V3_ERR_INVALID_ARG;
            break;
        }
        char next[LX_V3_BLE_NAME_MAX + 1];
        memcpy(next, args, arg_len);
        next[arg_len] = 0;
        bool changed;
        portENTER_CRITICAL(&s_lock);
        changed = strcmp(s_ble_name, next) != 0;
        memcpy(s_ble_name, next, sizeof(next));
        portEXIT_CRITICAL(&s_lock);
        if (changed && save_ble_nvs() != ESP_OK) { status = LX_V3_ERR_FAILED; break; }
        if (changed && s_running && s_host_synced) {
            ble_svc_gap_device_name_set(next);
            portENTER_CRITICAL(&s_lock);
            bool adv = s_advertising;
            portEXIT_CRITICAL(&s_lock);
            if (adv) {
                (void)ble_gap_adv_stop();
                advertise();
            }
        }
        status = LX_V3_OK;
        break;
    }
    default:
        status = LX_V3_ERR_UNSUPPORTED;
        break;
    }

    portENTER_CRITICAL(&s_lock);
    if (out_active_slot) *out_active_slot = s_active_slot;
    if (out_bond_count) *out_bond_count = count_bonded_slots_locked();
    portEXIT_CRITICAL(&s_lock);
    return status;
}

esp_err_t ble_keys_start(void)
{
    if (s_started) {
        return ble_keys_set_active(true);
    }
    ble_keys_config_init();
    ESP_ERROR_CHECK(nimble_port_init());
    esp_power_level_t init_pwr = (s_power_mode == LX_V3_BLE_PWR_LOW) ? ESP_PWR_LVL_P9 : ESP_PWR_LVL_P20;
    s_power = init_pwr;
    ESP_ERROR_CHECK(esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, s_power));
    ESP_ERROR_CHECK(esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_ADV, s_power));
    esp_log_level_set("NimBLE", ESP_LOG_WARN);
    ble_svc_gap_init();
    ble_svc_gatt_init();
    ble_svc_gap_device_name_set(s_ble_name);
    ble_svc_gap_device_appearance_set(0x3c1);
    ble_hs_cfg.sync_cb = sync_host;
    ble_hs_cfg.sm_io_cap = BLE_HS_IO_NO_INPUT_OUTPUT;
    ble_hs_cfg.sm_bonding = 1;
    ble_hs_cfg.sm_sc = 1;
    ble_hs_cfg.sm_our_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.sm_their_key_dist = BLE_SM_PAIR_KEY_DIST_ENC | BLE_SM_PAIR_KEY_DIST_ID;
    ble_hs_cfg.store_status_cb = ble_store_util_status_rr;
    ble_store_config_init();
    if (ble_gatts_count_cfg(services) || ble_gatts_add_svcs(services)) return ESP_FAIL;
    if (xTaskCreatePinnedToCore(output_task, "ble_keys", 4096, NULL, 11, &s_task, 1) != pdPASS)
        return ESP_ERR_NO_MEM;
    s_stopping = false;
    s_running = true;
    s_started = true;
    nimble_port_freertos_init(host_task);
    return ESP_OK;
}

esp_err_t ble_keys_set_active(bool active)
{
    if (active) {
        if (!s_started) {
            return ble_keys_start();
        }
        if (s_running) {
            return ESP_OK;
        }
        portENTER_CRITICAL(&s_lock);
        s_head = 0;
        s_count = 0;
        s_latest = (item_t){0};
        s_resync = true;
        s_cancel_pending = false;
        s_pairing_open = false;
        lx_mouse_queue_resync(&s_mouse);
        lx_consumer_resync(&s_consumer);
        s_stopping = false;
        s_running = true;
        portEXIT_CRITICAL(&s_lock);
        if (s_host_synced) {
            apply_pending_wipes_on_sync();
            apply_power_profile();
            (void)ble_svc_gap_device_name_set(s_ble_name);
            if (!apply_active_slot_identity()) {
                advertise();
            }
        }
        if (s_task) xTaskNotifyGive(s_task);
        return ESP_OK;
    }

    if (!s_started || !s_running) {
        return ESP_OK;
    }
    if (ready()) {
        release_all_inputs();
        vTaskDelay(pdMS_TO_TICKS(25));
    }
    uint16_t conn;
    portENTER_CRITICAL(&s_lock);
    s_stopping = true;
    s_running = false;
    s_advertising = false;
    s_pairing_open = false;
    conn = s_conn;
    portEXIT_CRITICAL(&s_lock);

    (void)ble_gap_adv_stop();
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        for (unsigned i = 0; i < 25; i++) {
            portENTER_CRITICAL(&s_lock);
            bool done = (s_conn == BLE_HS_CONN_HANDLE_NONE);
            portEXIT_CRITICAL(&s_lock);
            if (done) break;
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    portENTER_CRITICAL(&s_lock);
    s_head = 0;
    s_count = 0;
    s_latest = (item_t){0};
    s_resync = false;
    s_cancel_pending = false;
    s_mouse.count = 0;
    s_consumer.count = 0;
    portEXIT_CRITICAL(&s_lock);
    if (s_task) xTaskNotifyGive(s_task);
    return ESP_OK;
}

void ble_keys_stats(void)
{
    int8_t rssi = 127;
    uint8_t tx_phy = 0, rx_phy = 0;
    int rssi_rc = BLE_HS_ENOTCONN, phy_rc = BLE_HS_ENOTCONN;
    esp_power_level_t conn_power = ESP_PWR_LVL_INVALID;
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
        rssi_rc = ble_gap_conn_rssi(s_conn, &rssi);
        phy_rc = ble_gap_read_le_phy(s_conn, &tx_phy, &rx_phy);
        conn_power = esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, s_conn);
    }
    printf("LX_BLE ready=%u connection=%u encrypted=%u interval_us=%u latency=%u sent=%lu queue_full=%lu errors=%lu leds=%u rssi=%d slot=%u bonds=%u\n",
           ready(), s_conn, s_encrypted, s_interval * 1250, s_latency,
           (unsigned long)s_sent, (unsigned long)s_full, (unsigned long)s_errors, s_leds, rssi,
           s_active_slot, count_bonded_slots_locked());
    printf("LX_BLE_POWER dbm=%u mode=%u modem_sleep=%d policy=range_guard result=%s conn_level=%d adv_level=%d strong_samples=%u adv_result=%s\n",
           s_power == ESP_PWR_LVL_P20 ? 20 : 9, s_power_mode, s_sleep, esp_err_to_name(s_power_result),
           (int)conn_power, (int)esp_ble_tx_power_get_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_ADV, 0),
           s_strong_samples, esp_err_to_name(s_adv_power_result));
    printf("LX_BLE_LINK rssi_valid=%u tx_phy=%u rx_phy=%u phy_result=%d bas_sub=%u v3_sub=%u\n",
           rssi_rc == 0 && rssi >= -127 && rssi <= 20, tx_phy, rx_phy, phy_rc, s_bas_sub, s_v3_sub);
}

void ble_keys_power(bool high)
{
    esp_power_level_t power = high ? ESP_PWR_LVL_P20 : ESP_PWR_LVL_P9;
    esp_err_t result = esp_ble_tx_power_set(ESP_BLE_PWR_TYPE_DEFAULT, power);
    if (result == ESP_OK && s_conn != BLE_HS_CONN_HANDLE_NONE)
        result = esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_CONN, s_conn, power);
    if (result == ESP_OK) s_power = power;
    s_power_result = result;
    printf("LX_BLE power_dbm=%u result=%s\n", high ? 20 : 9, esp_err_to_name(result));
}

void ble_keys_shutdown(void)
{
    s_stopping = true;
    ble_gap_adv_stop();
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
}

static bool range_high(bool high, bool valid, int rssi, unsigned *strong)
{
    /* HCI RSSI 127 means unavailable, not an exceptionally strong signal.
     * Four consecutive 5-second polls are needed before saving power. */
    if (!valid || rssi < -127 || rssi > 20 || rssi <= -65) { *strong = 0; return true; }
    if (!high) { *strong = 0; return false; }
    if (rssi < -55) { *strong = 0; return true; }
    if (*strong < 4) ++*strong;
    return *strong < 4;
}

unsigned ble_keys_policy_selftest(void)
{
    unsigned failures = 0, n = 0;
    for (unsigned i = 0; i < 3; i++) failures += !range_high(true, true, -40, &n);
    failures += range_high(true, true, -40, &n);
    failures += !range_high(false, true, -65, &n);
    failures += !range_high(false, true, 127, &n);
    failures += !range_high(false, false, 0, &n);
    failures += !range_high(true, true, -55, &n);
    failures += !range_high(true, true, -56, &n); failures += n != 0;
    failures += range_high(false, true, -64, &n);
    failures += !range_high(true, true, -100, &n);
    return failures;
}

void ble_keys_power_tick(void)
{
    if (s_stopping || !s_host_synced) return;
    uint8_t mode;
    bool standby;
    portENTER_CRITICAL(&s_lock);
    mode = s_power_mode;
    standby = s_standby;
    portEXIT_CRITICAL(&s_lock);
    if (standby) {
        if (s_power != ESP_PWR_LVL_P9 || s_power_result != ESP_OK) ble_keys_power(false);
        return;
    }
    if (mode != LX_V3_BLE_PWR_AUTO) {
        bool want_high = (mode == LX_V3_BLE_PWR_HIGH);
        if (want_high != (s_power == ESP_PWR_LVL_P20) || s_power_result != ESP_OK) ble_keys_power(want_high);
        return;
    }
    uint16_t conn = s_conn;
    int8_t rssi = 127;
    bool valid = conn != BLE_HS_CONN_HANDLE_NONE && ble_gap_conn_rssi(conn, &rssi) == 0;
    portENTER_CRITICAL(&s_lock);
    bool high = range_high(s_power == ESP_PWR_LVL_P20, valid && conn == s_conn, rssi, &s_strong_samples);
    portEXIT_CRITICAL(&s_lock);
    if (high != (s_power == ESP_PWR_LVL_P20) || s_power_result != ESP_OK) ble_keys_power(high);
}

void ble_keys_sleep(bool enabled)
{
    if (s_stopping || s_sleep == (int)enabled) return;
    esp_err_t rc = enabled ? esp_bt_sleep_enable() : esp_bt_sleep_disable();
    if (rc == ESP_OK) { s_sleep = enabled; printf("LX_BLE modem_sleep=%u\n", enabled); }
}

void ble_keys_standby(bool enabled)
{
    uint16_t conn;
    bool adv, pairing_open, changed;
    portENTER_CRITICAL(&s_lock);
    changed = (s_standby != enabled);
    s_standby = enabled;
    conn = s_conn;
    adv = s_advertising;
    pairing_open = s_pairing_open;
    portEXIT_CRITICAL(&s_lock);

    if (!changed || s_stopping || !s_host_synced) return;
    if (enabled) ble_keys_sleep(true);
    apply_power_profile();
    if (conn != BLE_HS_CONN_HANDLE_NONE) {
        request_conn_params(conn, enabled);
    } else if (adv && !pairing_open) {
        ble_gap_adv_stop();
        portENTER_CRITICAL(&s_lock);
        s_advertising = false;
        portEXIT_CRITICAL(&s_lock);
        advertise();
    }
}

void ble_keys_trace_clear(void)
{
    if (!s_trace) {
        trace_t *trace = heap_caps_calloc(1200, sizeof(trace_t), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        portENTER_CRITICAL(&s_lock); s_trace = trace; portEXIT_CRITICAL(&s_lock);
    }
    portENTER_CRITICAL(&s_lock); s_trace_count = 0; portEXIT_CRITICAL(&s_lock);
}

void ble_keys_trace_print(void)
{
    portENTER_CRITICAL(&s_lock);
    unsigned count = s_trace_count;
    portEXIT_CRITICAL(&s_lock);
    for (unsigned i = 0; i < count; i++) {
        portENTER_CRITICAL(&s_lock);
        trace_t t = s_trace[i];
        portEXIT_CRITICAL(&s_lock);
        printf("LX_TRACE %lu %lld %lld %lld\n",
               (unsigned long)t.sequence, (long long)t.event_us, (long long)t.sent_us, (long long)t.accepted_us);
    }
    printf("LX_TRACE_END %u\n", count);
}
