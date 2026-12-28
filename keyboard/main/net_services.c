#include "net_services.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "battery_led.h"
#include "ble_keys.h"
#include "cJSON.h"
#include "diag_log.h"
#include "esp_app_desc.h"
#include "esp_core_dump.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_mac.h"
#include "esp_netif_sntp.h"
#include "esp_partition.h"
#include "esp_spiffs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/portmacro.h"
#include "freertos/task.h"
#include "knob_link.h"
#include "link_control.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "lx_protocol.h"
#include "mqtt_client.h"
#include "network_link.h"
#include "nvs.h"
#include "ota_mgr.h"
#include "power_policy.h"
#include "touch_bar.h"
#include "typing_stats.h"
#include "user_controls.h"
#include "via_keymap.h"
#include "web_ui_gz.h"

#define NET_SVC_CFG_VER 1u
#define NET_SVC_URI_MAX 96u
#define NET_SVC_TOPIC_MAX 40u
#define NET_SVC_USER_MAX 32u
#define NET_SVC_PASS_MAX 48u
#define MAX_WS_CLIENTS 3u

typedef struct {
    uint8_t version;
    uint8_t flags;
    uint16_t http_port;
    char mqtt_uri[NET_SVC_URI_MAX + 1];
    char mqtt_topic[NET_SVC_TOPIC_MAX + 1];
    char mqtt_user[NET_SVC_USER_MAX + 1];
    char mqtt_pass[NET_SVC_PASS_MAX + 1];
} net_svc_cfg_t;

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static net_services_hooks_t s_hooks;
static net_svc_cfg_t s_cfg;
static volatile uint32_t s_cfg_gen;
static volatile bool s_stop_requested;
static volatile bool s_web_running;
static volatile bool s_mqtt_connected;
static volatile bool s_storage_ok;
static volatile bool s_coredump_present;
static httpd_handle_t s_httpd;
static esp_mqtt_client_handle_t s_mqtt;
static char s_mqtt_lwt_topic[NET_SVC_TOPIC_MAX + 20];
static char s_mqtt_active_topic[NET_SVC_TOPIC_MAX + 1];
static uint8_t s_mqtt_active_flags;

static void put_u16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)(v & 0xFFu);
    p[1] = (uint8_t)(v >> 8);
}

static uint16_t get_u16(const uint8_t *p)
{
    return (uint16_t)((uint16_t)p[0] | ((uint16_t)p[1] << 8));
}

static uint32_t get_u32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void cfg_defaults(net_svc_cfg_t *c)
{
    memset(c, 0, sizeof(*c));
    c->version = NET_SVC_CFG_VER;
    c->flags = NET_SVC_FLAG_WEB_EN | NET_SVC_FLAG_HA_DISC | NET_SVC_FLAG_KNOB_HAPTIC;
    c->http_port = 80;
    strlcpy(c->mqtt_topic, "lx/keyboard", sizeof(c->mqtt_topic));
}

static void cfg_load_nvs(void)
{
    net_svc_cfg_t tmp;
    cfg_defaults(&tmp);
    nvs_handle_t h;
    if (nvs_open("lx_dev", NVS_READONLY, &h) == ESP_OK) {
        size_t n = sizeof(tmp);
        net_svc_cfg_t loaded;
        if (nvs_get_blob(h, "net_svc", &loaded, &n) == ESP_OK &&
            n == sizeof(loaded) && loaded.version == NET_SVC_CFG_VER) {
            loaded.mqtt_uri[NET_SVC_URI_MAX] = '\0';
            loaded.mqtt_topic[NET_SVC_TOPIC_MAX] = '\0';
            loaded.mqtt_user[NET_SVC_USER_MAX] = '\0';
            loaded.mqtt_pass[NET_SVC_PASS_MAX] = '\0';
            if (loaded.http_port == 0) loaded.http_port = 80;
            if (!loaded.mqtt_topic[0]) strlcpy(loaded.mqtt_topic, "lx/keyboard", sizeof(loaded.mqtt_topic));
            tmp = loaded;
        }
        nvs_close(h);
    }
    portENTER_CRITICAL(&s_lock);
    s_cfg = tmp;
    portEXIT_CRITICAL(&s_lock);
}

static esp_err_t cfg_save_nvs(const net_svc_cfg_t *c)
{
    nvs_handle_t h;
    esp_err_t rc = nvs_open("lx_dev", NVS_READWRITE, &h);
    if (rc != ESP_OK) return rc;
    rc = nvs_set_blob(h, "net_svc", c, sizeof(*c));
    if (rc == ESP_OK) rc = nvs_commit(h);
    nvs_close(h);
    return rc;
}

static void cfg_snapshot(net_svc_cfg_t *out)
{
    portENTER_CRITICAL(&s_lock);
    *out = s_cfg;
    portEXIT_CRITICAL(&s_lock);
}

static void trigger_notify_effective(uint8_t effect, uint8_t r, uint8_t g, uint8_t b,
                                     uint16_t duration_ms, uint8_t knob_pulse)
{
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);
    if (!(cfg.flags & NET_SVC_FLAG_KNOB_HAPTIC)) knob_pulse = 0;
    user_controls_trigger_notify(effect, r, g, b, duration_ms, knob_pulse);
}

static bool parse_hex_color(const char *s, uint8_t *r, uint8_t *g, uint8_t *b)
{
    if (!s) return false;
    if (s[0] == '#') s++;
    if (strlen(s) < 6) return false;
    char buf[7];
    memcpy(buf, s, 6);
    buf[6] = '\0';
    for (int i = 0; i < 6; i++) {
        if (!isxdigit((unsigned char)buf[i])) return false;
    }
    unsigned long v = strtoul(buf, NULL, 16);
    *r = (uint8_t)((v >> 16) & 0xFFu);
    *g = (uint8_t)((v >> 8) & 0xFFu);
    *b = (uint8_t)(v & 0xFFu);
    return true;
}

static uint8_t parse_effect_item(const cJSON *fx)
{
    if (!fx) return LX_NOTIFY_FX_WAVE;
    if (cJSON_IsNumber(fx)) {
        int v = fx->valueint;
        return (v >= 0 && v <= 3) ? (uint8_t)v : LX_NOTIFY_FX_WAVE;
    }
    if (cJSON_IsString(fx) && fx->valuestring) {
        if (!strcasecmp(fx->valuestring, "breath")) return LX_NOTIFY_FX_BREATH;
        if (!strcasecmp(fx->valuestring, "top")) return LX_NOTIFY_FX_TOP_BAR;
        if (!strcasecmp(fx->valuestring, "split")) return LX_NOTIFY_FX_DUAL_SPLIT;
    }
    return LX_NOTIFY_FX_WAVE;
}

static void apply_notify_json(const cJSON *root)
{
    if (!root || !cJSON_IsObject(root)) return;
    uint8_t r = 0, g = 229, b = 160;
    const cJSON *col = cJSON_GetObjectItemCaseSensitive(root, "color");
    if (cJSON_IsString(col) && col->valuestring) {
        (void)parse_hex_color(col->valuestring, &r, &g, &b);
    } else {
        const cJSON *jr = cJSON_GetObjectItemCaseSensitive(root, "r");
        const cJSON *jg = cJSON_GetObjectItemCaseSensitive(root, "g");
        const cJSON *jb = cJSON_GetObjectItemCaseSensitive(root, "b");
        if (cJSON_IsNumber(jr)) r = (uint8_t)(jr->valueint & 0xFF);
        if (cJSON_IsNumber(jg)) g = (uint8_t)(jg->valueint & 0xFF);
        if (cJSON_IsNumber(jb)) b = (uint8_t)(jb->valueint & 0xFF);
    }
    uint8_t fx = parse_effect_item(cJSON_GetObjectItemCaseSensitive(root, "effect"));
    int dur = 2200;
    const cJSON *jdur = cJSON_GetObjectItemCaseSensitive(root, "duration_ms");
    if (cJSON_IsNumber(jdur)) dur = jdur->valueint;
    if (dur < 200) dur = 200;
    if (dur > 10000) dur = 10000;
    int pulse = 2;
    const cJSON *jp = cJSON_GetObjectItemCaseSensitive(root, "knob_pulse");
    if (cJSON_IsNumber(jp)) pulse = jp->valueint;
    if (pulse < 0) pulse = 0;
    if (pulse > 3) pulse = 3;
    const cJSON *jtitle = cJSON_GetObjectItemCaseSensitive(root, "title");
    const cJSON *jbody = cJSON_GetObjectItemCaseSensitive(root, "body");
    const cJSON *jicon = cJSON_GetObjectItemCaseSensitive(root, "icon");
    const char *title_s = (cJSON_IsString(jtitle) && jtitle->valuestring && jtitle->valuestring[0])
                              ? jtitle->valuestring
                              : NULL;
    const char *body_s = (cJSON_IsString(jbody) && jbody->valuestring) ? jbody->valuestring : "";
    uint8_t icon_id = 0;
    if (cJSON_IsNumber(jicon)) {
        icon_id = (uint8_t)(jicon->valueint & 0x07);
    } else if (cJSON_IsString(jicon) && jicon->valuestring) {
        if (!strcasecmp(jicon->valuestring, "msg") || !strcasecmp(jicon->valuestring, "chat")) icon_id = 1;
        else if (!strcasecmp(jicon->valuestring, "mail")) icon_id = 2;
        else if (!strcasecmp(jicon->valuestring, "cal") || !strcasecmp(jicon->valuestring, "calendar")) icon_id = 3;
        else if (!strcasecmp(jicon->valuestring, "pomo") || !strcasecmp(jicon->valuestring, "timer")) icon_id = 4;
        else if (!strcasecmp(jicon->valuestring, "alert") || !strcasecmp(jicon->valuestring, "warn")) icon_id = 5;
        else if (!strcasecmp(jicon->valuestring, "music")) icon_id = 6;
        else if (!strcasecmp(jicon->valuestring, "home")) icon_id = 7;
    }
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);
    uint8_t eff_pulse = (cfg.flags & NET_SVC_FLAG_KNOB_HAPTIC) ? (uint8_t)pulse : 0u;
    if (title_s || eff_pulse > 0) {
        uint8_t dur_s = (uint8_t)((dur + 999) / 1000);
        if (dur_s < 4) dur_s = 4;
        if (dur_s > 20) dur_s = 20;
        (void)knob_send_notify_card(icon_id, r, g, b, eff_pulse, 0, dur_s,
                                    title_s ? title_s : "LX Notice", body_s);
    }
    user_controls_trigger_notify(fx, r, g, b, (uint16_t)dur, 0);
}

static void apply_lighting_json(const cJSON *root)
{
    if (!root || !cJSON_IsObject(root)) return;
    user_lighting_t lt = {0};
    (void)user_controls_lighting_get(&lt);
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(root, "mode");
    const cJSON *jh = cJSON_GetObjectItemCaseSensitive(root, "h");
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(root, "s");
    const cJSON *jv = cJSON_GetObjectItemCaseSensitive(root, "v");
    const cJSON *jsp = cJSON_GetObjectItemCaseSensitive(root, "speed");
    if (cJSON_IsNumber(jm) && jm->valueint >= 0 && jm->valueint <= (int)LX_LIGHTING_MODE_MAX)
        lt.mode = (uint8_t)jm->valueint;
    if (cJSON_IsNumber(jh)) lt.h = (uint8_t)(jh->valueint & 0xFF);
    if (cJSON_IsNumber(js)) lt.s = (uint8_t)(js->valueint & 0xFF);
    if (cJSON_IsNumber(jv)) lt.v = (uint8_t)(jv->valueint & 0xFF);
    if (cJSON_IsNumber(jsp)) {
        int sp = jsp->valueint;
        if (sp < 1) sp = 1;
        if (sp > 100) sp = 100;
        lt.speed = (uint8_t)sp;
    }
    (void)user_controls_lighting_set(&lt);
    user_controls_wake();
    power_policy_activity();
}

static char *build_status_json(bool include_type)
{
    battery_snapshot_t batt = {0};
    battery_led_snapshot(&batt);
    network_info_t ni = {0};
    network_get_info(&ni);
    lx_v3_runtime_status_t st = {0};
    if (s_hooks.get_status) s_hooks.get_status(&st);
    ble_v3_status_t ble = {0};
    ble_keys_v3_status(&ble);
    uint16_t wpm = 0, peak = 0;
    uint32_t strokes = 0;
    bool typing_now = false;
    typing_stats_get_live(&wpm, &peak, &strokes, &typing_now);
    touch_bar_cfg_t tcfg = {0};
    touch_bar_cfg_get(&tcfg);
    user_lighting_t lt = {0};
    (void)user_controls_lighting_get(&lt);
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);

    char ip_str[20] = {0};
    if (ni.ip_addr) {
        const uint8_t *b = (const uint8_t *)&ni.ip_addr;
        snprintf(ip_str, sizeof(ip_str), "%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    }
    uint32_t int_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT) / 1024u);
    uint32_t ps_kb = (uint32_t)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) / 1024u);

    cJSON *root = cJSON_CreateObject();
    if (!root) return NULL;
    if (include_type) cJSON_AddStringToObject(root, "type", "status");
    cJSON_AddStringToObject(root, "ver", esp_app_get_description()->version);
    cJSON_AddBoolToObject(root, "batt_valid", batt.valid);
    cJSON_AddNumberToObject(root, "batt_pct", batt.valid ? batt.percent : 0);
    cJSON_AddBoolToObject(root, "charging", batt.valid && batt.charging_known && batt.charging);
    cJSON_AddNumberToObject(root, "batt_mv", batt.valid ? batt.mv : 0);
    cJSON_AddNumberToObject(root, "batt_ma", batt.valid ? batt.ma : 0);
    cJSON_AddStringToObject(root, "ip", ip_str);
    cJSON_AddStringToObject(root, "ssid", ni.ssid);
    cJSON_AddNumberToObject(root, "channel", ni.channel);
    cJSON_AddNumberToObject(root, "rssi", ni.rssi);
    cJSON_AddNumberToObject(root, "mode", st.active_input);
    cJSON_AddNumberToObject(root, "ble_slot", ble.active_slot);
    cJSON_AddNumberToObject(root, "wpm", wpm);
    cJSON_AddNumberToObject(root, "peak_wpm", peak);
    cJSON_AddNumberToObject(root, "strokes", strokes);
    cJSON_AddNumberToObject(root, "int_kb", int_kb);
    cJSON_AddNumberToObject(root, "psram_kb", ps_kb);
    cJSON_AddBoolToObject(root, "mqtt_enabled", (cfg.flags & NET_SVC_FLAG_MQTT_EN) != 0);
    cJSON_AddBoolToObject(root, "mqtt_connected", s_mqtt_connected);
    cJSON_AddStringToObject(root, "mqtt_topic", cfg.mqtt_topic);
    cJSON_AddBoolToObject(root, "storage", s_storage_ok);
    cJSON_AddBoolToObject(root, "coredump", s_coredump_present);
    lx_ota_status_t ost = {0};
    ota_mgr_get_status(&ost);
    cJSON_AddBoolToObject(root, "ota_supported", ost.supported);
    cJSON_AddNumberToObject(root, "running_slot", ost.running_slot);
    cJSON_AddNumberToObject(root, "udp_stream_port", NET_SVC_UDP_STREAM_PORT);
    cJSON_AddNumberToObject(root, "touch_mode", tcfg.mode);

    cJSON *jlt = cJSON_AddObjectToObject(root, "lighting");
    if (jlt) {
        cJSON_AddNumberToObject(jlt, "mode", lt.mode);
        cJSON_AddNumberToObject(jlt, "h", lt.h);
        cJSON_AddNumberToObject(jlt, "s", lt.s);
        cJSON_AddNumberToObject(jlt, "v", lt.v);
        cJSON_AddNumberToObject(jlt, "speed", lt.speed);
    }
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    return txt;
}

/* ==================== HTTP / WebSocket Server ==================== */

static void set_cors_headers(httpd_req_t *req)
{
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Methods", "GET, POST, OPTIONS");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Headers", "Content-Type, X-LX-SHA256");
}

static esp_err_t send_json_resp(httpd_req_t *req, const char *status, const char *json)
{
    set_cors_headers(req);
    httpd_resp_set_type(req, "application/json; charset=utf-8");
    if (status) httpd_resp_set_status(req, status);
    return httpd_resp_sendstr(req, json ? json : "{}");
}

static char *read_body_alloc(httpd_req_t *req, size_t max_len)
{
    if (req->content_len == 0 || req->content_len > max_len) return NULL;
    char *buf = malloc(req->content_len + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < req->content_len) {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);
        if (r <= 0) {
            if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
            free(buf);
            return NULL;
        }
        got += (size_t)r;
    }
    buf[got] = '\0';
    return buf;
}

static esp_err_t http_get_root(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Content-Encoding", "gzip");
    httpd_resp_set_hdr(req, "Cache-Control", "no-cache");
    return httpd_resp_send(req, (const char *)k_web_ui_gz, (ssize_t)k_web_ui_gz_len);
}

static esp_err_t http_options_api(httpd_req_t *req)
{
    set_cors_headers(req);
    httpd_resp_set_status(req, "204 No Content");
    return httpd_resp_send(req, NULL, 0);
}

static esp_err_t http_get_status(httpd_req_t *req)
{
    char *json = build_status_json(false);
    if (!json) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    esp_err_t rc = send_json_resp(req, NULL, json);
    free(json);
    return rc;
}

static esp_err_t http_post_notify(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 512);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false,\"err\":\"bad_body\"}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false,\"err\":\"bad_json\"}");
    apply_notify_json(root);
    cJSON_Delete(root);
    return send_json_resp(req, NULL, "{\"ok\":true}");
}

static esp_err_t http_post_lighting(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 384);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    apply_lighting_json(root);
    cJSON_Delete(root);
    return send_json_resp(req, NULL, "{\"ok\":true}");
}

static esp_err_t http_post_mode(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 256);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    esp_err_t rc = ESP_ERR_INVALID_ARG;
    const cJSON *jslot = cJSON_GetObjectItemCaseSensitive(root, "ble_slot");
    const cJSON *jmode = cJSON_GetObjectItemCaseSensitive(root, "mode");
    if (cJSON_IsNumber(jslot) && jslot->valueint >= 0 && jslot->valueint < (int)LX_V3_BLE_SLOT_COUNT &&
        s_hooks.request_ble_slot) {
        rc = s_hooks.request_ble_slot((uint8_t)jslot->valueint);
    } else if (cJSON_IsNumber(jmode) && jmode->valueint >= 0 && jmode->valueint <= 4 &&
               s_hooks.request_mode) {
        rc = s_hooks.request_mode((uint8_t)jmode->valueint);
    }
    cJSON_Delete(root);
    return send_json_resp(req, rc == ESP_OK ? NULL : "400 Bad Request",
                          rc == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}");
}

static esp_err_t http_post_touch(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 256);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    touch_bar_cfg_t cfg = {0};
    touch_bar_cfg_get(&cfg);
    const cJSON *jm = cJSON_GetObjectItemCaseSensitive(root, "mode");
    const cJSON *jf = cJSON_GetObjectItemCaseSensitive(root, "flags");
    const cJSON *js = cJSON_GetObjectItemCaseSensitive(root, "sensitivity");
    if (cJSON_IsNumber(jm)) cfg.mode = (uint8_t)jm->valueint;
    if (cJSON_IsNumber(jf)) cfg.flags = (uint8_t)jf->valueint;
    if (cJSON_IsNumber(js)) cfg.sensitivity = (uint8_t)js->valueint;
    cJSON_Delete(root);
    esp_err_t rc = touch_bar_cfg_set(&cfg);
    if (rc == ESP_OK) user_controls_wake();
    return send_json_resp(req, rc == ESP_OK ? NULL : "400 Bad Request",
                          rc == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}");
}

static esp_err_t http_get_keymap(httpd_req_t *req)
{
    uint8_t layer = 0;
    char qbuf[48] = {0};
    if (httpd_req_get_url_query_str(req, qbuf, sizeof(qbuf)) == ESP_OK) {
        char val[12] = {0};
        if (httpd_query_key_value(qbuf, "layer", val, sizeof(val)) == ESP_OK) {
            int l = atoi(val);
            if (l >= 0 && l < (int)LX_VIA_LAYERS) layer = (uint8_t)l;
        }
    }
    uint8_t vreq[2] = {0, layer};
    uint8_t *vrep = malloc(LX_PAYLOAD_MAX);
    if (!vrep) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    size_t n = via_keymap_handle_v3(vreq, sizeof(vreq), vrep, LX_PAYLOAD_MAX);
    if (n < 6 + LX_VIA_ROWS * LX_VIA_COLS * 2u || vrep[0] != LX_V3_OK) {
        free(vrep);
        return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddNumberToObject(root, "layer", vrep[2]);
    cJSON_AddNumberToObject(root, "rows", vrep[3]);
    cJSON_AddNumberToObject(root, "cols", vrep[4]);
    cJSON_AddBoolToObject(root, "customized", vrep[5] != 0);
    cJSON *arr = cJSON_AddArrayToObject(root, "keys");
    for (unsigned i = 0; i < LX_VIA_ROWS * LX_VIA_COLS; i++) {
        uint16_t kc = get_u16(vrep + 6 + i * 2u);
        cJSON_AddItemToArray(arr, cJSON_CreateNumber(kc));
    }
    free(vrep);
    char *txt = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!txt) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    esp_err_t rc = send_json_resp(req, NULL, txt);
    free(txt);
    return rc;
}

static esp_err_t http_post_keymap(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 384);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    const cJSON *jrst = cJSON_GetObjectItemCaseSensitive(root, "reset");
    if (cJSON_IsTrue(jrst)) {
        const cJSON *jrm = cJSON_GetObjectItemCaseSensitive(root, "reset_macros");
        esp_err_t rc = via_keymap_reset_defaults(cJSON_IsTrue(jrm));
        cJSON_Delete(root);
        return send_json_resp(req, rc == ESP_OK ? NULL : "500 Internal Server Error",
                              rc == ESP_OK ? "{\"ok\":true}" : "{\"ok\":false}");
    }
    const cJSON *jl = cJSON_GetObjectItemCaseSensitive(root, "layer");
    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(root, "row");
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "col");
    const cJSON *jk = cJSON_GetObjectItemCaseSensitive(root, "keycode");
    if (!cJSON_IsNumber(jl) || !cJSON_IsNumber(jr) || !cJSON_IsNumber(jc) || !cJSON_IsNumber(jk)) {
        cJSON_Delete(root);
        return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    }
    uint8_t vreq[6] = {
        1,
        (uint8_t)jl->valueint,
        (uint8_t)jr->valueint,
        (uint8_t)jc->valueint,
        (uint8_t)(jk->valueint & 0xFF),
        (uint8_t)((jk->valueint >> 8) & 0xFF),
    };
    cJSON_Delete(root);
    uint8_t vrep[16] = {0};
    size_t n = via_keymap_handle_v3(vreq, sizeof(vreq), vrep, sizeof(vrep));
    bool ok = (n >= 1 && vrep[0] == LX_V3_OK);
    return send_json_resp(req, ok ? NULL : "400 Bad Request", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

static esp_err_t http_get_macros(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "macros");
    uint16_t used = 0, cap = LX_VIA_MACRO_BUF_SIZE;
    uint8_t *vrep = malloc(LX_PAYLOAD_MAX);
    if (!vrep) {
        cJSON_Delete(root);
        return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    }
    for (uint8_t i = 0; i < LX_VIA_MACRO_COUNT; i++) {
        uint8_t vreq[2] = {3, i};
        size_t n = via_keymap_handle_v3(vreq, sizeof(vreq), vrep, LX_PAYLOAD_MAX);
        char txt[129] = {0};
        if (n >= 8 && vrep[0] == LX_V3_OK) {
            used = get_u16(vrep + 3);
            cap = get_u16(vrep + 5);
            uint8_t tlen = vrep[7];
            if (tlen > 128) tlen = 128;
            if ((size_t)(8u + tlen) <= n) memcpy(txt, vrep + 8, tlen);
            txt[tlen] = '\0';
        }
        cJSON_AddItemToArray(arr, cJSON_CreateString(txt));
    }
    free(vrep);
    cJSON_AddNumberToObject(root, "used", used);
    cJSON_AddNumberToObject(root, "cap", cap);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    esp_err_t rc = send_json_resp(req, NULL, json);
    free(json);
    return rc;
}

static esp_err_t http_post_macro(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 512);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    const cJSON *jid = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *jtxt = cJSON_GetObjectItemCaseSensitive(root, "text");
    if (!cJSON_IsNumber(jid) || !cJSON_IsString(jtxt) || !jtxt->valuestring) {
        cJSON_Delete(root);
        return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    }
    size_t tlen = strlen(jtxt->valuestring);
    if (jid->valueint < 0 || jid->valueint >= (int)LX_VIA_MACRO_COUNT || tlen > 128) {
        cJSON_Delete(root);
        return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    }
    uint8_t vreq[3 + 128];
    vreq[0] = 4;
    vreq[1] = (uint8_t)jid->valueint;
    vreq[2] = (uint8_t)tlen;
    if (tlen) memcpy(vreq + 3, jtxt->valuestring, tlen);
    cJSON_Delete(root);
    uint8_t vrep[16] = {0};
    size_t n = via_keymap_handle_v3(vreq, 3u + tlen, vrep, sizeof(vrep));
    bool ok = (n >= 1 && vrep[0] == LX_V3_OK);
    return send_json_resp(req, ok ? NULL : "400 Bad Request", ok ? "{\"ok\":true}" : "{\"ok\":false}");
}

static bool parse_hex_sha256(const char *hex, uint8_t out[32])
{
    if (!hex || strlen(hex) != 64) return false;
    for (int i = 0; i < 32; i++) {
        char hi = hex[i * 2], lo = hex[i * 2 + 1];
        if (!isxdigit((unsigned char)hi) || !isxdigit((unsigned char)lo)) return false;
        char pair[3] = {hi, lo, 0};
        out[i] = (uint8_t)strtoul(pair, NULL, 16);
    }
    return true;
}

static esp_err_t http_get_ota_status(httpd_req_t *req)
{
    lx_ota_status_t st = {0};
    ota_mgr_get_status(&st);
    cJSON *root = cJSON_CreateObject();
    if (!root) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    cJSON_AddBoolToObject(root, "supported", st.supported);
    cJSON_AddNumberToObject(root, "running_slot", st.running_slot);
    cJSON_AddStringToObject(root, "next_label", st.next_label);
    cJSON_AddNumberToObject(root, "part_size", st.part_size);
    cJSON_AddNumberToObject(root, "state", st.state);
    cJSON_AddNumberToObject(root, "received", st.received);
    cJSON_AddNumberToObject(root, "total", st.total_size);
    cJSON_AddStringToObject(root, "last_error", st.last_error);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false}");
    esp_err_t rc = send_json_resp(req, NULL, json);
    free(json);
    return rc;
}

static esp_err_t http_post_ota(httpd_req_t *req)
{
    if (req->content_len < 16384) {
        return send_json_resp(req, "400 Bad Request", "{\"ok\":false,\"err\":\"image_too_small\"}");
    }
    uint8_t expected_sha[32];
    bool has_sha = false;
    char sha_hdr[72] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-LX-SHA256", sha_hdr, sizeof(sha_hdr)) == ESP_OK) {
        has_sha = parse_hex_sha256(sha_hdr, expected_sha);
        if (!has_sha) {
            return send_json_resp(req, "400 Bad Request", "{\"ok\":false,\"err\":\"bad_sha256_header\"}");
        }
    }

    esp_err_t rc = ota_mgr_begin((uint32_t)req->content_len, expected_sha, has_sha);
    if (rc != ESP_OK) {
        lx_ota_status_t st = {0};
        ota_mgr_get_status(&st);
        char resp[140];
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"err\":\"%s\"}",
                 st.last_error[0] ? st.last_error : esp_err_to_name(rc));
        return send_json_resp(req, rc == ESP_ERR_NOT_SUPPORTED ? "409 Conflict" : "400 Bad Request", resp);
    }

    uint8_t *buf = malloc(4096);
    if (!buf) {
        ota_mgr_abort("oom");
        return send_json_resp(req, "500 Internal Server Error", "{\"ok\":false,\"err\":\"oom\"}");
    }
    uint32_t offset = 0;
    while (offset < (uint32_t)req->content_len) {
        size_t want = (uint32_t)req->content_len - offset;
        if (want > 4096) want = 4096;
        int r = httpd_req_recv(req, (char *)buf, want);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (r <= 0) {
            free(buf);
            ota_mgr_abort("rx_disconnected");
            return send_json_resp(req, "400 Bad Request", "{\"ok\":false,\"err\":\"rx_disconnected\"}");
        }
        rc = ota_mgr_write(offset, buf, (size_t)r);
        if (rc != ESP_OK) {
            free(buf);
            lx_ota_status_t st = {0};
            ota_mgr_get_status(&st);
            char resp[140];
            snprintf(resp, sizeof(resp), "{\"ok\":false,\"err\":\"%s\"}",
                     st.last_error[0] ? st.last_error : esp_err_to_name(rc));
            return send_json_resp(req, "400 Bad Request", resp);
        }
        offset += (uint32_t)r;
    }
    free(buf);

    rc = ota_mgr_finish_and_reboot();
    if (rc != ESP_OK) {
        lx_ota_status_t st = {0};
        ota_mgr_get_status(&st);
        char resp[140];
        snprintf(resp, sizeof(resp), "{\"ok\":false,\"err\":\"%s\"}",
                 st.last_error[0] ? st.last_error : esp_err_to_name(rc));
        return send_json_resp(req, "400 Bad Request", resp);
    }
    return send_json_resp(req, NULL, "{\"ok\":true,\"rebooting\":true}");
}

static esp_err_t http_post_stats(httpd_req_t *req)
{
    char *body = read_body_alloc(req, 256);
    if (!body) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return send_json_resp(req, "400 Bad Request", "{\"ok\":false}");
    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "cpu");
    const cJSON *jg = cJSON_GetObjectItemCaseSensitive(root, "gpu");
    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(root, "ram");
    uint8_t vals[3] = {
        cJSON_IsNumber(jc) ? (uint8_t)(jc->valueint < 0 ? 0 : (jc->valueint > 100 ? 100 : jc->valueint)) : 0,
        cJSON_IsNumber(jg) ? (uint8_t)(jg->valueint < 0 || jg->valueint > 100 ? 0xFF : jg->valueint) : 0xFF,
        cJSON_IsNumber(jr) ? (uint8_t)(jr->valueint < 0 ? 0 : (jr->valueint > 100 ? 100 : jr->valueint)) : 0,
    };
    cJSON_Delete(root);
    knob_host_stats(vals);
    return send_json_resp(req, NULL, "{\"ok\":true}");
}

static esp_err_t http_get_logs(httpd_req_t *req)
{
    static const char *const kCats[] = {"SYS", "MODE", "USB", "BLE", "WIFI", "PWR", "KNOB", "VIA"};
    uint8_t *vrep = malloc(1024);
    if (!vrep) return send_json_resp(req, "500 Internal Server Error", "{\"entries\":[]}");
    uint8_t vreq[4] = {1, 0xFF, 0xFF, 24};
    size_t n = diag_log_handle_v3(vreq, sizeof(vreq), vrep, 1024);
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");
    if (n >= 7 && vrep[0] == LX_V3_OK) {
        uint8_t cnt = vrep[4];
        size_t pos = 7;
        for (uint8_t i = 0; i < cnt && pos + 11 <= n; i++) {
            uint32_t seq = get_u32(vrep + pos);
            uint32_t ms = get_u32(vrep + pos + 4);
            uint8_t lvl = vrep[pos + 8];
            uint8_t cat = vrep[pos + 9];
            uint8_t mlen = vrep[pos + 10];
            if (pos + 11u + mlen > n) break;
            char msg[64] = {0};
            size_t cpy = mlen < sizeof(msg) - 1 ? mlen : sizeof(msg) - 1;
            memcpy(msg, vrep + pos + 11, cpy);
            msg[cpy] = '\0';
            pos += 11u + mlen;

            cJSON *item = cJSON_CreateObject();
            cJSON_AddNumberToObject(item, "seq", seq);
            cJSON_AddNumberToObject(item, "ms", ms);
            cJSON_AddStringToObject(item, "lvl", lvl == 2 ? "E" : (lvl == 1 ? "W" : "I"));
            cJSON_AddStringToObject(item, "cat", cat < 8 ? kCats[cat] : "UNK");
            cJSON_AddStringToObject(item, "msg", msg);
            cJSON_AddItemToArray(arr, item);
        }
    }
    free(vrep);
    char *json = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (!json) return send_json_resp(req, "500 Internal Server Error", "{\"entries\":[]}");
    esp_err_t rc = send_json_resp(req, NULL, json);
    free(json);
    return rc;
}

static esp_err_t http_ws_handler(httpd_req_t *req)
{
    httpd_ws_frame_t pkt = {.type = HTTPD_WS_TYPE_TEXT};
    esp_err_t rc = httpd_ws_recv_frame(req, &pkt, 0);
    if (rc != ESP_OK) return rc;
    if (pkt.type == HTTPD_WS_TYPE_CLOSE) return ESP_OK;
    if (pkt.len == 0 || pkt.len > 384) return ESP_OK;
    char *buf = calloc(1, pkt.len + 1);
    if (!buf) return ESP_ERR_NO_MEM;
    pkt.payload = (uint8_t *)buf;
    rc = httpd_ws_recv_frame(req, &pkt, pkt.len);
    if (rc == ESP_OK && pkt.type == HTTPD_WS_TYPE_TEXT) {
        cJSON *root = cJSON_Parse(buf);
        if (root) {
            const cJSON *cmd = cJSON_GetObjectItemCaseSensitive(root, "cmd");
            if (cJSON_IsString(cmd) && cmd->valuestring) {
                if (!strcmp(cmd->valuestring, "notify")) apply_notify_json(root);
                else if (!strcmp(cmd->valuestring, "lighting")) apply_lighting_json(root);
                else if (!strcmp(cmd->valuestring, "stats")) {
                    const cJSON *jc = cJSON_GetObjectItemCaseSensitive(root, "cpu");
                    const cJSON *jg = cJSON_GetObjectItemCaseSensitive(root, "gpu");
                    const cJSON *jr = cJSON_GetObjectItemCaseSensitive(root, "ram");
                    uint8_t vals[3] = {
                        cJSON_IsNumber(jc) ? (uint8_t)(jc->valueint < 0 ? 0 : (jc->valueint > 100 ? 100 : jc->valueint)) : 0,
                        cJSON_IsNumber(jg) ? (uint8_t)(jg->valueint < 0 || jg->valueint > 100 ? 0xFF : jg->valueint) : 0xFF,
                        cJSON_IsNumber(jr) ? (uint8_t)(jr->valueint < 0 ? 0 : (jr->valueint > 100 ? 100 : jr->valueint)) : 0,
                    };
                    knob_host_stats(vals);
                }
            }
            cJSON_Delete(root);
        }
    }
    free(buf);
    return rc;
}

static void ws_broadcast_status(void)
{
    if (!s_httpd || !s_web_running) return;
    int client_fds[6] = {0};
    size_t fds_cnt = sizeof(client_fds) / sizeof(client_fds[0]);
    if (httpd_get_client_list(s_httpd, &fds_cnt, client_fds) != ESP_OK || fds_cnt == 0) {
        return;
    }
    bool any_ws = false;
    for (size_t i = 0; i < fds_cnt; i++) {
        if (httpd_ws_get_fd_info(s_httpd, client_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            any_ws = true;
            break;
        }
    }
    if (!any_ws) return;
    char *json = build_status_json(true);
    if (!json) return;
    httpd_ws_frame_t frame = {
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)json,
        .len = strlen(json),
        .final = true,
    };
    for (size_t i = 0; i < fds_cnt; i++) {
        if (httpd_ws_get_fd_info(s_httpd, client_fds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            (void)httpd_ws_send_frame_async(s_httpd, client_fds[i], &frame);
        }
    }
    free(json);
}

static void http_server_stop_locked(void)
{
    if (!s_httpd) return;
    httpd_handle_t h = s_httpd;
    s_httpd = NULL;
    s_web_running = false;
    (void)httpd_stop(h);
}

static void http_server_start_port(uint16_t port)
{
    if (s_httpd) return;
    httpd_config_t hc = HTTPD_DEFAULT_CONFIG();
    hc.server_port = port;
    hc.ctrl_port = (uint16_t)(32768u + (port % 1000u));
    hc.stack_size = 5120;
    hc.max_uri_handlers = 18;
    hc.max_open_sockets = 5;
    hc.recv_wait_timeout = 15;
    hc.send_wait_timeout = 15;
    hc.lru_purge_enable = true;
    hc.uri_match_fn = httpd_uri_match_wildcard;

    esp_err_t hrc = httpd_start(&s_httpd, &hc);
    if (hrc != ESP_OK) {
        printf("LX_NET_SVC web=start_failed err=%s int_free=%u\n",
               esp_err_to_name(hrc),
               (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        s_httpd = NULL;
        s_web_running = false;
        return;
    }
    static const httpd_uri_t uris[] = {
        {.uri = "/",               .method = HTTP_GET,     .handler = http_get_root},
        {.uri = "/api/*",          .method = HTTP_OPTIONS, .handler = http_options_api},
        {.uri = "/api/status",     .method = HTTP_GET,     .handler = http_get_status},
        {.uri = "/api/notify",     .method = HTTP_POST,    .handler = http_post_notify},
        {.uri = "/api/lighting",   .method = HTTP_POST,    .handler = http_post_lighting},
        {.uri = "/api/mode",       .method = HTTP_POST,    .handler = http_post_mode},
        {.uri = "/api/touch",      .method = HTTP_POST,    .handler = http_post_touch},
        {.uri = "/api/keymap",     .method = HTTP_GET,     .handler = http_get_keymap},
        {.uri = "/api/keymap",     .method = HTTP_POST,    .handler = http_post_keymap},
        {.uri = "/api/macros",     .method = HTTP_GET,     .handler = http_get_macros},
        {.uri = "/api/macro",      .method = HTTP_POST,    .handler = http_post_macro},
        {.uri = "/api/logs",       .method = HTTP_GET,     .handler = http_get_logs},
        {.uri = "/api/ota/status", .method = HTTP_GET,     .handler = http_get_ota_status},
        {.uri = "/api/ota",        .method = HTTP_POST,    .handler = http_post_ota},
        {.uri = "/api/stats",      .method = HTTP_POST,    .handler = http_post_stats},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        (void)httpd_register_uri_handler(s_httpd, &uris[i]);
    }
    const httpd_uri_t ws_uri = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = http_ws_handler,
        .is_websocket = true,
    };
    (void)httpd_register_uri_handler(s_httpd, &ws_uri);
    s_web_running = true;
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "web started port=%u", (unsigned)port);
    printf("LX_NET_SVC web=started port=%u host=http://%s:%u/\n",
           (unsigned)port, NET_SVC_MDNS_HOST, (unsigned)port);
}

/* ==================== MQTT Client ==================== */

static void mqtt_publish_state(void)
{
    if (!s_mqtt || !s_mqtt_connected) return;
    char topic[NET_SVC_TOPIC_MAX + 16];
    snprintf(topic, sizeof(topic), "%s/state", s_mqtt_active_topic);
    char *json = build_status_json(false);
    if (!json) return;
    (void)esp_mqtt_client_publish(s_mqtt, topic, json, 0, 0, 1);
    free(json);
}

static void mqtt_publish_ha_discovery(void)
{
    if (!s_mqtt || !s_mqtt_connected || !(s_mqtt_active_flags & NET_SVC_FLAG_HA_DISC)) return;
    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_STA);
    char id[20];
    snprintf(id, sizeof(id), "lx_kb_%02x%02x%02x", mac[3], mac[4], mac[5]);

    char dev[128];
    snprintf(dev, sizeof(dev),
             "\"dev\":{\"ids\":[\"%s\"],\"name\":\"LX Keyboard\",\"mf\":\"LX\",\"mdl\":\"ESP32-S3\"}",
             id);

    char *payload = malloc(560);
    if (!payload) return;
    char topic[96];
    snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/battery/config", id);
    snprintf(payload, 560,
             "{\"name\":\"Battery\",\"uniq_id\":\"%s_batt\",\"stat_t\":\"%s/state\","
             "\"avty_t\":\"%s/availability\",\"val_tpl\":\"{{value_json.batt_pct}}\","
             "\"unit_of_meas\":\"%%\",\"dev_cla\":\"battery\",%s}",
             id, s_mqtt_active_topic, s_mqtt_active_topic, dev);
    (void)esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 1);

    snprintf(topic, sizeof(topic), "homeassistant/sensor/%s/wpm/config", id);
    snprintf(payload, 560,
             "{\"name\":\"Typing Speed\",\"uniq_id\":\"%s_wpm\",\"stat_t\":\"%s/state\","
             "\"avty_t\":\"%s/availability\",\"val_tpl\":\"{{value_json.wpm}}\","
             "\"unit_of_meas\":\"WPM\",%s}",
             id, s_mqtt_active_topic, s_mqtt_active_topic, dev);
    (void)esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 1);

    snprintf(topic, sizeof(topic), "homeassistant/button/%s/ping/config", id);
    snprintf(payload, 560,
             "{\"name\":\"Flash & Vibrate\",\"uniq_id\":\"%s_ping\",\"cmd_t\":\"%s/notify\","
             "\"avty_t\":\"%s/availability\",\"pl_prs\":\"{\\\"color\\\":\\\"#00e5a0\\\",\\\"effect\\\":\\\"wave\\\",\\\"duration_ms\\\":2200,\\\"knob_pulse\\\":2}\",%s}",
             id, s_mqtt_active_topic, s_mqtt_active_topic, dev);
    (void)esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 1);
    free(payload);
}

static bool topic_matches_suffix(const char *topic, int topic_len, const char *prefix, const char *suffix)
{
    size_t plen = strlen(prefix), slen = strlen(suffix);
    if ((size_t)topic_len != plen + slen) return false;
    return memcmp(topic, prefix, plen) == 0 && memcmp(topic + plen, suffix, slen) == 0;
}

static void mqtt_event_handler(void *arg, esp_event_base_t base, int32_t event_id, void *event_data)
{
    (void)arg;
    (void)base;
    esp_mqtt_event_handle_t ev = (esp_mqtt_event_handle_t)event_data;
    if (event_id == MQTT_EVENT_CONNECTED) {
        s_mqtt_connected = true;
        diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "mqtt connected");
        printf("LX_NET_SVC mqtt=connected prefix=%s\n", s_mqtt_active_topic);
        (void)esp_mqtt_client_publish(ev->client, s_mqtt_lwt_topic, "online", 0, 1, 1);
        char sub[NET_SVC_TOPIC_MAX + 20];
        snprintf(sub, sizeof(sub), "%s/notify", s_mqtt_active_topic);
        (void)esp_mqtt_client_subscribe(ev->client, sub, 0);
        snprintf(sub, sizeof(sub), "%s/light/set", s_mqtt_active_topic);
        (void)esp_mqtt_client_subscribe(ev->client, sub, 0);
        snprintf(sub, sizeof(sub), "%s/knob/pulse", s_mqtt_active_topic);
        (void)esp_mqtt_client_subscribe(ev->client, sub, 0);
        mqtt_publish_ha_discovery();
        mqtt_publish_state();
    } else if (event_id == MQTT_EVENT_DISCONNECTED) {
        s_mqtt_connected = false;
    } else if (event_id == MQTT_EVENT_DATA && ev->topic && ev->data && ev->data_len > 0 && ev->data_len <= 512) {
        char *buf = malloc((size_t)ev->data_len + 1);
        if (!buf) return;
        memcpy(buf, ev->data, (size_t)ev->data_len);
        buf[ev->data_len] = '\0';

        if (topic_matches_suffix(ev->topic, ev->topic_len, s_mqtt_active_topic, "/notify")) {
            cJSON *root = cJSON_Parse(buf);
            if (root) {
                apply_notify_json(root);
                cJSON_Delete(root);
            } else {
                uint8_t r = 0, g = 229, b = 160;
                if (parse_hex_color(buf, &r, &g, &b)) {
                    trigger_notify_effective(LX_NOTIFY_FX_WAVE, r, g, b, 2200, 2);
                } else {
                    trigger_notify_effective(LX_NOTIFY_FX_WAVE, 56, 189, 248, 2200, 0);
                    (void)knob_send_notify_card(1, 56, 189, 248, 2, 0, 6, "MQTT", buf);
                }
            }
        } else if (topic_matches_suffix(ev->topic, ev->topic_len, s_mqtt_active_topic, "/light/set")) {
            cJSON *root = cJSON_Parse(buf);
            if (root) {
                apply_lighting_json(root);
                cJSON_Delete(root);
            }
        } else if (topic_matches_suffix(ev->topic, ev->topic_len, s_mqtt_active_topic, "/knob/pulse")) {
            int pulse = atoi(buf);
            cJSON *root = cJSON_Parse(buf);
            if (root) {
                const cJSON *jp = cJSON_GetObjectItemCaseSensitive(root, "pulse");
                if (cJSON_IsNumber(jp)) pulse = jp->valueint;
                cJSON_Delete(root);
            }
            if (pulse < 1) pulse = 1;
            if (pulse > 3) pulse = 3;
            (void)knob_send_motor_cmd(3, (uint8_t)pulse, 0, 0);
        }
        free(buf);
    }
}

static void mqtt_client_stop_clean(void)
{
    if (!s_mqtt) return;
    esp_mqtt_client_handle_t c = s_mqtt;
    s_mqtt = NULL;
    s_mqtt_connected = false;
    (void)esp_mqtt_client_stop(c);
    (void)esp_mqtt_client_destroy(c);
}

static void mqtt_client_start_from_cfg(const net_svc_cfg_t *cfg)
{
    if (s_mqtt || !cfg->mqtt_uri[0]) return;
    strlcpy(s_mqtt_active_topic, cfg->mqtt_topic[0] ? cfg->mqtt_topic : "lx/keyboard",
            sizeof(s_mqtt_active_topic));
    s_mqtt_active_flags = cfg->flags;
    snprintf(s_mqtt_lwt_topic, sizeof(s_mqtt_lwt_topic), "%s/availability", s_mqtt_active_topic);

    esp_mqtt_client_config_t mc = {0};
    mc.broker.address.uri = cfg->mqtt_uri;
    if (cfg->mqtt_user[0]) mc.credentials.username = cfg->mqtt_user;
    if (cfg->mqtt_pass[0]) mc.credentials.authentication.password = cfg->mqtt_pass;
    mc.session.last_will.topic = s_mqtt_lwt_topic;
    mc.session.last_will.msg = "offline";
    mc.session.last_will.qos = 1;
    mc.session.last_will.retain = 1;
    mc.session.keepalive = 60;
    mc.task.stack_size = 4096;
    mc.buffer.size = 1024;

    esp_mqtt_client_handle_t c = esp_mqtt_client_init(&mc);
    if (!c) return;
    (void)esp_mqtt_client_register_event(c, MQTT_EVENT_ANY, mqtt_event_handler, NULL);
    if (esp_mqtt_client_start(c) != ESP_OK) {
        (void)esp_mqtt_client_destroy(c);
        return;
    }
    s_mqtt = c;
    diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "mqtt start %.32s", cfg->mqtt_uri);
}

/* ==================== Lightweight RFC 6762 mDNS Responder ==================== */

static int mdns_open_socket(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(5353);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    struct ip_mreq mreq = {0};
    mreq.imr_multiaddr.s_addr = inet_addr("224.0.0.251");
    mreq.imr_interface.s_addr = htonl(INADDR_ANY);
    (void)setsockopt(fd, IPPROTO_IP, IP_ADD_MEMBERSHIP, &mreq, sizeof(mreq));
    struct timeval tv = {.tv_sec = 0, .tv_usec = 150000};
    (void)setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    return fd;
}

static void mdns_poll_once(int fd, uint32_t my_ip)
{
    if (fd < 0 || !my_ip) return;
    uint8_t pkt[256];
    struct sockaddr_in src = {0};
    socklen_t srclen = sizeof(src);
    int len = recvfrom(fd, pkt, sizeof(pkt), 0, (struct sockaddr *)&src, &srclen);
    if (len < 16) return;
    if ((pkt[2] & 0x80u) != 0) return; /* Ignore responses */
    uint16_t qdcount = (uint16_t)(((uint16_t)pkt[4] << 8) | pkt[5]);
    if (qdcount == 0) return;

    /* Match first question against "lx-keyboard.local" (case-insensitive) */
    size_t pos = 12;
    char qname[64];
    size_t qlen = 0;
    while (pos < (size_t)len) {
        uint8_t llen = pkt[pos++];
        if (llen == 0) break;
        if ((llen & 0xC0u) || pos + llen > (size_t)len || qlen + llen + 1 >= sizeof(qname)) return;
        if (qlen) qname[qlen++] = '.';
        for (uint8_t i = 0; i < llen; i++) qname[qlen++] = (char)tolower((unsigned char)pkt[pos++]);
    }
    qname[qlen] = '\0';
    if (pos + 4 > (size_t)len) return;
    uint16_t qtype = (uint16_t)(((uint16_t)pkt[pos] << 8) | pkt[pos + 1]);
    uint16_t qclass = (uint16_t)(((uint16_t)pkt[pos + 2] << 8) | pkt[pos + 3]);
    if (strcmp(qname, NET_SVC_MDNS_HOST) != 0) return;
    if (qtype != 1u && qtype != 255u) return; /* A or ANY */

    /* Build compact RFC 6762 mDNS A-record reply */
    static const uint8_t kWireName[] = {
        11, 'l','x','-','k','e','y','b','o','a','r','d',
        5,  'l','o','c','a','l',
        0
    };
    uint8_t resp[12 + sizeof(kWireName) + 14];
    memset(resp, 0, sizeof(resp));
    resp[2] = 0x84; /* QR=1, AA=1 */
    resp[7] = 1;    /* ANCOUNT=1 */
    size_t off = 12;
    memcpy(resp + off, kWireName, sizeof(kWireName));
    off += sizeof(kWireName);
    resp[off++] = 0x00; resp[off++] = 0x01; /* TYPE A */
    resp[off++] = 0x80; resp[off++] = 0x01; /* CLASS IN + cache-flush */
    resp[off++] = 0x00; resp[off++] = 0x00; resp[off++] = 0x00; resp[off++] = 120; /* TTL 120s */
    resp[off++] = 0x00; resp[off++] = 0x04; /* RDLENGTH 4 */
    memcpy(resp + off, &my_ip, 4);
    off += 4;

    struct sockaddr_in mcast = {0};
    mcast.sin_family = AF_INET;
    mcast.sin_port = htons(5353);
    mcast.sin_addr.s_addr = inet_addr("224.0.0.251");
    (void)sendto(fd, resp, off, 0, (struct sockaddr *)&mcast, sizeof(mcast));
    if (qclass & 0x8000u) {
        (void)sendto(fd, resp, off, 0, (struct sockaddr *)&src, srclen);
    }
}

/* ==================== LAN UDP Stream Receiver (Music 25Hz + Host Stats) ==================== */

static int lan_stream_open_socket(void)
{
    int fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (fd < 0) return -1;
    int reuse = 1;
    (void)setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));
    struct sockaddr_in addr = {0};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(NET_SVC_UDP_STREAM_PORT);
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void lan_stream_handle_rx(int fd)
{
    uint8_t pkt[32];
    int len = recvfrom(fd, pkt, sizeof(pkt), MSG_DONTWAIT, NULL, NULL);
    if (len < 6 || memcmp(pkt, "LXS1", 4) != 0) return;
    uint8_t op = pkt[4];
    uint8_t dummy[10];
    if (op == 34 && len >= 6 && len <= 10) {
        (void)link_control_apply(pkt + 4, (size_t)(len - 4), dummy);
    } else if (op == 35 && len == 13) {
        (void)link_control_apply(pkt + 4, 9, dummy);
    } else if (op == 33 && len == 8) {
        knob_host_stats(pkt + 5);
    }
}

void net_services_publish_knob_mqtt(uint8_t channel, uint8_t action)
{
    if (!s_mqtt || !s_mqtt_connected) return;
    static const char *const kActs[] = {"toggle", "up", "down", "scene"};
    uint8_t ch = channel & 0x0Fu;
    const char *act = kActs[action & 0x03u];
    char topic[NET_SVC_TOPIC_MAX + 24];
    char payload[64];
    snprintf(topic, sizeof(topic), "%s/knob/smart/%u", s_mqtt_active_topic, (unsigned)ch);
    snprintf(payload, sizeof(payload), "{\"channel\":%u,\"action\":\"%s\"}", (unsigned)ch, act);
    (void)esp_mqtt_client_publish(s_mqtt, topic, payload, 0, 0, 0);
}

/* ==================== Background Service Task ==================== */

static void net_svc_task(void *arg)
{
    (void)arg;
    uint32_t applied_gen = 0xFFFFFFFFu;
    int mdns_fd = -1;
    int stream_fd = -1;
    int64_t last_ws_us = 0;
    int64_t last_mqtt_us = 0;

    while (!s_stop_requested) {
        bool ready = network_ready();
        net_svc_cfg_t cfg;
        cfg_snapshot(&cfg);
        uint32_t gen = s_cfg_gen;
        bool cfg_changed = (gen != applied_gen);

        if (!ready) {
            if (s_httpd) http_server_stop_locked();
            if (s_mqtt) mqtt_client_stop_clean();
            if (mdns_fd >= 0) { close(mdns_fd); mdns_fd = -1; }
            if (stream_fd >= 0) { close(stream_fd); stream_fd = -1; }
            vTaskDelay(pdMS_TO_TICKS(400));
            continue;
        }
        {
            static bool s_sntp_kicked = false;
            if (!s_sntp_kicked) {
                s_sntp_kicked = true;
                (void)esp_netif_sntp_start();
            }
        }

        if (cfg_changed) {
            applied_gen = gen;
            http_server_stop_locked();
            mqtt_client_stop_clean();
        }

        if (cfg.flags & NET_SVC_FLAG_WEB_EN) {
            if (!s_httpd) http_server_start_port(cfg.http_port ? cfg.http_port : 80);
            if (mdns_fd < 0) mdns_fd = mdns_open_socket();
        } else {
            if (s_httpd) http_server_stop_locked();
            if (mdns_fd >= 0) { close(mdns_fd); mdns_fd = -1; }
        }
        if (stream_fd < 0) stream_fd = lan_stream_open_socket();

        if ((cfg.flags & NET_SVC_FLAG_MQTT_EN) && cfg.mqtt_uri[0]) {
            if (!s_mqtt) mqtt_client_start_from_cfg(&cfg);
        } else {
            if (s_mqtt) mqtt_client_stop_clean();
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        int max_fd = -1;
        if (mdns_fd >= 0) { FD_SET(mdns_fd, &rfds); if (mdns_fd > max_fd) max_fd = mdns_fd; }
        if (stream_fd >= 0) { FD_SET(stream_fd, &rfds); if (stream_fd > max_fd) max_fd = stream_fd; }
        if (max_fd >= 0) {
            struct timeval tv = {.tv_sec = 0, .tv_usec = 120000};
            int n = select(max_fd + 1, &rfds, NULL, NULL, &tv);
            if (n > 0) {
                if (stream_fd >= 0 && FD_ISSET(stream_fd, &rfds)) {
                    for (int burst = 0; burst < 6; burst++) lan_stream_handle_rx(stream_fd);
                }
                if (mdns_fd >= 0 && FD_ISSET(mdns_fd, &rfds)) {
                    network_info_t ni = {0};
                    network_get_info(&ni);
                    mdns_poll_once(mdns_fd, ni.ip_addr);
                }
            }
        } else {
            vTaskDelay(pdMS_TO_TICKS(150));
        }

        int64_t now = esp_timer_get_time();
        if (s_httpd && (now - last_ws_us) >= 2000000LL) {
            last_ws_us = now;
            ws_broadcast_status();
        }
        if (s_mqtt && s_mqtt_connected && (now - last_mqtt_us) >= 30000000LL) {
            last_mqtt_us = now;
            mqtt_publish_state();
        }
    }

    http_server_stop_locked();
    mqtt_client_stop_clean();
    if (mdns_fd >= 0) close(mdns_fd);
    if (stream_fd >= 0) close(stream_fd);
    vTaskDelete(NULL);
}

/* ==================== Public API & LX v3 Handlers ==================== */

esp_err_t net_services_init(const net_services_hooks_t *hooks)
{
    if (hooks) s_hooks = *hooks;
    cfg_load_nvs();

    /* Probe optional 16MB storage SPIFFS partition without eagerly mounting at boot.
     * Lazy mount preserves ~20 KB of internal SRAM for Nova BLE + Wi-Fi + Voice coexistence. */
    s_storage_ok = (esp_partition_find_first(ESP_PARTITION_TYPE_DATA,
                                             ESP_PARTITION_SUBTYPE_DATA_SPIFFS,
                                             "storage") != NULL);

    /* Probe optional coredump partition safely. */
    if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, NULL)) {
        s_coredump_present = (esp_core_dump_image_check() == ESP_OK);
    } else {
        s_coredump_present = false;
    }

    s_stop_requested = false;
    /* net_svc_task never touches NVS directly, so its stack stays cleanly in PSRAM. */
    if (xTaskCreatePinnedToCoreWithCaps(net_svc_task, "net_svc", 4096, NULL, 3, NULL, 0,
                                        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    return ESP_OK;
}

void net_services_stop(void)
{
    s_stop_requested = true;
    vTaskDelay(pdMS_TO_TICKS(180));
}

bool net_services_web_running(void) { return s_web_running; }
bool net_services_mqtt_connected(void) { return s_mqtt_connected; }
bool net_services_storage_ready(void) { return s_storage_ok; }
bool net_services_coredump_present(void) { return s_coredump_present; }
uint16_t net_services_http_port(void)
{
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);
    return cfg.http_port ? cfg.http_port : 80;
}

void net_services_print(void)
{
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);
    network_info_t ni = {0};
    network_get_info(&ni);
    const uint8_t *b = (const uint8_t *)&ni.ip_addr;
    printf("LX_NET_SVC wifi_ready=%u ip=%u.%u.%u.%u ssid=%s rssi=%d web=%u port=%u mqtt_en=%u mqtt_conn=%u uri=%s topic=%s storage=%u coredump=%u\n",
           ni.ready ? 1u : 0u, b[0], b[1], b[2], b[3], ni.ssid, (int)ni.rssi,
           s_web_running ? 1u : 0u, (unsigned)cfg.http_port,
           (cfg.flags & NET_SVC_FLAG_MQTT_EN) ? 1u : 0u,
           s_mqtt_connected ? 1u : 0u,
           cfg.mqtt_uri[0] ? cfg.mqtt_uri : "-",
           cfg.mqtt_topic,
           s_storage_ok ? 1u : 0u, s_coredump_present ? 1u : 0u);
}

static size_t encode_wifi_reply(uint8_t status, uint8_t *out, size_t out_cap)
{
    if (!out || out_cap < 20) return 0;
    network_info_t ni = {0};
    network_get_info(&ni);
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);

    uint8_t flags = 0;
    if (ni.started) flags |= 1u << 0;
    if (ni.ready) flags |= 1u << 1;
    if (ni.connecting) flags |= 1u << 2;
    if (ni.power_save) flags |= 1u << 3;
    if (ni.profile_present) flags |= 1u << 4;
    if (s_web_running) flags |= 1u << 5;
    if (s_mqtt_connected) flags |= 1u << 6;
    if (cfg.flags & NET_SVC_FLAG_MQTT_EN) flags |= 1u << 7;

    size_t ssid_len = strnlen(ni.ssid, 32);
    const char *host = NET_SVC_MDNS_HOST;
    size_t host_len = strlen(host);
    if (18u + ssid_len + host_len > out_cap) return 0;

    out[0] = status;
    out[1] = flags;
    out[2] = ni.channel;
    out[3] = (uint8_t)ni.rssi;
    memcpy(out + 4, &ni.ip_addr, 4);
    put_u16(out + 8, ni.disconnect_reason);
    memcpy(out + 10, &ni.peer_addr, 4);
    put_u16(out + 14, cfg.http_port ? cfg.http_port : 80);
    out[16] = (uint8_t)ssid_len;
    if (ssid_len) memcpy(out + 17, ni.ssid, ssid_len);
    size_t pos = 17u + ssid_len;
    out[pos++] = (uint8_t)host_len;
    memcpy(out + pos, host, host_len);
    pos += host_len;
    return pos;
}

size_t net_services_handle_wifi_v3(bool is_set, const uint8_t *req, size_t req_len,
                                   uint8_t *out, size_t out_cap)
{
    if (!is_set) {
        if (req_len != 0) return encode_wifi_reply(LX_V3_ERR_INVALID_ARG, out, out_cap);
        return encode_wifi_reply(LX_V3_OK, out, out_cap);
    }
    if (!req || req_len < 1) return encode_wifi_reply(LX_V3_ERR_INVALID_ARG, out, out_cap);
    uint8_t op = req[0];
    uint8_t status = LX_V3_OK;

    if (op == 0) { /* Reconnect */
        if (req_len != 1) {
            status = LX_V3_ERR_INVALID_ARG;
        } else {
            network_set_join_enabled(true);
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "wifi reconnect requested");
        }
    } else if (op == 1) { /* Disconnect */
        if (req_len != 1) {
            status = LX_V3_ERR_INVALID_ARG;
        } else {
            network_auto_retry(false);
            (void)network_disconnect_test();
            diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "wifi disconnect requested");
        }
    } else if (op == 2) { /* Set credentials: [2, ssid_len, ssid..., pass_len, pass...] */
        if (req_len < 3) {
            status = LX_V3_ERR_INVALID_ARG;
        } else {
            uint8_t slen = req[1];
            if (slen < 1 || slen > 32 || req_len < (size_t)(3u + slen)) {
                status = LX_V3_ERR_INVALID_ARG;
            } else {
                uint8_t plen = req[2u + slen];
                if ((plen != 0 && (plen < 8 || plen > 63)) || req_len != (size_t)(3u + slen + plen)) {
                    status = LX_V3_ERR_INVALID_ARG;
                } else {
                    char ssid[33] = {0}, pass[64] = {0};
                    memcpy(ssid, req + 2, slen);
                    if (plen) memcpy(pass, req + 3u + slen, plen);
                    esp_err_t rc = network_set_credentials(ssid, pass);
                    memset(pass, 0, sizeof(pass));
                    if (rc == ESP_ERR_INVALID_STATE) status = LX_V3_ERR_BUSY;
                    else if (rc == ESP_ERR_INVALID_ARG) status = LX_V3_ERR_INVALID_ARG;
                    else if (rc != ESP_OK) status = LX_V3_ERR_FAILED;
                    else diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "wifi cred saved ssid=%.20s", ssid);
                }
            }
        }
    } else if (op == 3) { /* Set receiver IP: [3, ip0, ip1, ip2, ip3] */
        if (req_len != 5) {
            status = LX_V3_ERR_INVALID_ARG;
        } else {
            char ip_s[20];
            snprintf(ip_s, sizeof(ip_s), "%u.%u.%u.%u", req[1], req[2], req[3], req[4]);
            esp_err_t rc = network_setting("receiver", ip_s);
            if (rc == ESP_ERR_INVALID_ARG) status = LX_V3_ERR_INVALID_ARG;
            else if (rc != ESP_OK) status = LX_V3_ERR_FAILED;
        }
    } else {
        status = LX_V3_ERR_UNSUPPORTED;
    }
    return encode_wifi_reply(status, out, out_cap);
}

static size_t encode_notify_reply(uint8_t status, uint8_t op, uint8_t *out, size_t out_cap)
{
    net_svc_cfg_t cfg;
    cfg_snapshot(&cfg);
    size_t ulen = strnlen(cfg.mqtt_uri, NET_SVC_URI_MAX);
    size_t tlen = strnlen(cfg.mqtt_topic, NET_SVC_TOPIC_MAX);
    size_t nlen = strnlen(cfg.mqtt_user, NET_SVC_USER_MAX);
    if (!out || 9u + ulen + tlen + nlen > out_cap) return 0;

    uint8_t rt = 0;
    if (s_web_running) rt |= 1u << 0;
    if (s_mqtt_connected) rt |= 1u << 1;
    if (cfg.mqtt_pass[0]) rt |= 1u << 2;
    if (s_storage_ok) rt |= 1u << 3;
    if (s_coredump_present) rt |= 1u << 4;

    out[0] = status;
    out[1] = op;
    out[2] = cfg.flags;
    out[3] = rt;
    put_u16(out + 4, cfg.http_port ? cfg.http_port : 80);
    size_t pos = 6;
    out[pos++] = (uint8_t)ulen;
    if (ulen) { memcpy(out + pos, cfg.mqtt_uri, ulen); pos += ulen; }
    out[pos++] = (uint8_t)tlen;
    if (tlen) { memcpy(out + pos, cfg.mqtt_topic, tlen); pos += tlen; }
    out[pos++] = (uint8_t)nlen;
    if (nlen) { memcpy(out + pos, cfg.mqtt_user, nlen); pos += nlen; }
    return pos;
}

size_t net_services_handle_notify_v3(bool is_set, const uint8_t *req, size_t req_len,
                                     uint8_t *out, size_t out_cap)
{
    if (!is_set) {
        if (req_len != 0) return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        return encode_notify_reply(LX_V3_OK, 0, out, out_cap);
    }
    if (!req || req_len < 1) return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
    uint8_t op = req[0];

    if (op == 0) {
        /* [0, cfg_flags, port_lo, port_hi, uri_len, uri, topic_len, topic, user_len, user, pass_len(0xFF=keep), pass] */
        if (req_len < 8) return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        uint8_t flags = req[1] & 0x0Fu;
        uint16_t port = get_u16(req + 2);
        if (port == 0) port = 80;
        size_t pos = 4;
        uint8_t ulen = req[pos++];
        if (ulen > NET_SVC_URI_MAX || pos + ulen + 1 > req_len)
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        const uint8_t *uri = req + pos;
        pos += ulen;

        uint8_t tlen = req[pos++];
        if (tlen > NET_SVC_TOPIC_MAX || pos + tlen + 1 > req_len)
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        const uint8_t *topic = req + pos;
        pos += tlen;

        uint8_t nlen = req[pos++];
        if (nlen > NET_SVC_USER_MAX || pos + nlen + 1 > req_len)
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        const uint8_t *user = req + pos;
        pos += nlen;

        uint8_t plen = req[pos++];
        bool keep_pass = (plen == 0xFFu);
        if (!keep_pass && (plen > NET_SVC_PASS_MAX || pos + plen != req_len))
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);
        if (keep_pass && pos != req_len)
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 0, out, out_cap);

        net_svc_cfg_t next;
        cfg_snapshot(&next);
        next.version = NET_SVC_CFG_VER;
        next.flags = flags;
        next.http_port = port;
        memset(next.mqtt_uri, 0, sizeof(next.mqtt_uri));
        if (ulen) memcpy(next.mqtt_uri, uri, ulen);
        memset(next.mqtt_topic, 0, sizeof(next.mqtt_topic));
        if (tlen) memcpy(next.mqtt_topic, topic, tlen);
        else strlcpy(next.mqtt_topic, "lx/keyboard", sizeof(next.mqtt_topic));
        memset(next.mqtt_user, 0, sizeof(next.mqtt_user));
        if (nlen) memcpy(next.mqtt_user, user, nlen);
        if (!keep_pass) {
            memset(next.mqtt_pass, 0, sizeof(next.mqtt_pass));
            if (plen) memcpy(next.mqtt_pass, req + pos, plen);
        }

        esp_err_t rc = cfg_save_nvs(&next);
        if (rc != ESP_OK) return encode_notify_reply(LX_V3_ERR_FAILED, 0, out, out_cap);
        portENTER_CRITICAL(&s_lock);
        s_cfg = next;
        s_cfg_gen++;
        portEXIT_CRITICAL(&s_lock);
        diag_log_add(DIAG_LVL_INFO, DIAG_CAT_WIFI, "net cfg web=%u port=%u mqtt=%u",
                     (flags & NET_SVC_FLAG_WEB_EN) ? 1u : 0u, (unsigned)port,
                     (flags & NET_SVC_FLAG_MQTT_EN) ? 1u : 0u);
        return encode_notify_reply(LX_V3_OK, 0, out, out_cap);
    }

    if (op == 1) {
        /* [1, effect(0..3), r, g, b, duration_ds(2..100), knob_pulse(0..3)] */
        if (req_len != 7 || req[1] > 3 || req[5] < 2 || req[5] > 100 || req[6] > 3)
            return encode_notify_reply(LX_V3_ERR_INVALID_ARG, 1, out, out_cap);
        user_controls_trigger_notify(req[1], req[2], req[3], req[4],
                                     (uint16_t)req[5] * 100u, req[6]);
        return encode_notify_reply(LX_V3_OK, 1, out, out_cap);
    }

    return encode_notify_reply(LX_V3_ERR_UNSUPPORTED, op, out, out_cap);
}
