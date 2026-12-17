#include "web_server.h"

#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include "audio_codec.h"
#include "cJSON.h"
#include "c6_ctrl.h"
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lcd_ili9806.h"
#include "keypad_module.h"
#include "macro.h"
#include "pc_stats.h"
#include "power.h"
#include "settings.h"
#include "spectrum.h"
#include "storage.h"
#include "touch_gt911.h"
#include "ui.h"
#include "usb_hid.h"
#include "usb_monitor.h"
#include "usb_msc.h"
#include "usb_role.h"
#include "voice_ai.h"
#include "weather.h"
#include "wifi_manager.h"

static const char *TAG = "web";

/* GET /api/config 时不回传明文密码/API Key，前端原样发回也视为“不修改” */
#define SECRET_MASK "******"

extern const char web_config_html_start[] asm("_binary_web_config_html_start");
extern const char web_config_html_end[] asm("_binary_web_config_html_end");

static httpd_handle_t s_server;
static int s_clients[4];
static SemaphoreHandle_t s_ws_lock;
static int s_last_usb_count = -1;

/* ------------------------------ 工具 ------------------------------ */
static void send_json(httpd_req_t *req, cJSON *root)
{
    char *out = cJSON_PrintUnformatted(root);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    if (out) {
        httpd_resp_sendstr(req, out);
        free(out);
    } else {
        httpd_resp_sendstr(req, "{}");
    }
}

static void send_ok(httpd_req_t *req, const char *msg)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", true);
    if (msg) {
        cJSON_AddStringToObject(root, "msg", msg);
    }
    send_json(req, root);
    cJSON_Delete(root);
}

static esp_err_t send_error(httpd_req_t *req, const char *msg)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddBoolToObject(root, "ok", false);
    cJSON_AddStringToObject(root, "error", msg ? msg : "error");
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static int read_body(httpd_req_t *req, char *buf, int max)
{
    int total = 0;
    int remaining = req->content_len;
    if (remaining >= max) {
        return -1;
    }
    while (remaining > 0) {
        int r = httpd_req_recv(req, buf + total, remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            return -1;
        }
        total += r;
        remaining -= r;
    }
    buf[total] = 0;
    return total;
}

static bool get_query(httpd_req_t *req, const char *key, char *out, size_t out_len)
{
    char query[512];
    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK) {
        return false;
    }
    if (httpd_query_key_value(query, key, out, out_len) != ESP_OK) {
        return false;
    }
    return true;
}

static void url_decode(char *s)
{
    char *d = s;
    while (*s) {
        if (*s == '%' && s[1] && s[2]) {
            char hex[3] = {s[1], s[2], 0};
            *d++ = (char)strtol(hex, NULL, 16);
            s += 3;
        } else if (*s == '+') {
            *d++ = ' ';
            s++;
        } else {
            *d++ = *s++;
        }
    }
    *d = 0;
}

static bool path_allowed(const char *path)
{
    if (strncmp(path, "/usb", 4) != 0 && strncmp(path, "/storage", 8) != 0) {
        return false;
    }
    return strstr(path, "..") == NULL;
}

/* ------------------------------ WebSocket ------------------------------ */
static void ws_add_client(int fd)
{
    xSemaphoreTake(s_ws_lock, portMAX_DELAY);
    for (int i = 0; i < 4; i++) {
        if (s_clients[i] == fd) {
            xSemaphoreGive(s_ws_lock);
            return;
        }
    }
    for (int i = 0; i < 4; i++) {
        if (s_clients[i] < 0) {
            s_clients[i] = fd;
            break;
        }
    }
    xSemaphoreGive(s_ws_lock);
}

static void ws_remove_client(int fd)
{
    xSemaphoreTake(s_ws_lock, portMAX_DELAY);
    for (int i = 0; i < 4; i++) {
        if (s_clients[i] == fd) {
            s_clients[i] = -1;
        }
    }
    xSemaphoreGive(s_ws_lock);
}

static void broadcast_raw(const char *json)
{
    if (s_server == NULL || json == NULL) {
        return;
    }
    httpd_ws_frame_t frame = {
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = (uint8_t *)json,
        .len = strlen(json),
    };
    xSemaphoreTake(s_ws_lock, portMAX_DELAY);
    for (int i = 0; i < 4; i++) {
        int fd = s_clients[i];
        if (fd < 0) {
            continue;
        }
        if (httpd_ws_get_fd_info(s_server, fd) != HTTPD_WS_CLIENT_WEBSOCKET) {
            s_clients[i] = -1;
            continue;
        }
        if (httpd_ws_send_frame_async(s_server, fd, &frame) != ESP_OK) {
            s_clients[i] = -1;
        }
    }
    xSemaphoreGive(s_ws_lock);
}

void web_server_broadcast_event(const char *type, const char *payload)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", type);
    if (payload) {
        cJSON *data = cJSON_Parse(payload);
        if (data) {
            cJSON_AddItemToObject(root, "data", data);
        } else {
            cJSON_AddStringToObject(root, "data", payload);
        }
    }
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

void web_server_send_media(const char *action)
{
    if (action == NULL) {
        return;
    }
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "media");
    cJSON_AddStringToObject(root, "action", action);
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);

    if (usb_role_get() == USB_ROLE_WIRED) {
        /* HID 键盘暂不发送多媒体键，上位机未连接时保持无操作 */
    }
}

void web_server_send_key(uint8_t mod, uint8_t key)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "key");
    cJSON_AddNumberToObject(root, "mod", mod);
    cJSON_AddNumberToObject(root, "key", key);
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

static void voice_event_cb(const char *event, const char *text)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "voice");
    cJSON_AddStringToObject(root, "event", event);
    cJSON_AddStringToObject(root, "text", text ? text : "");
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

static void macro_event_cb(const char *event, const char *payload)
{
    (void)event;
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "macro_play");
    cJSON_AddStringToObject(root, "name", payload ? payload : "");
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

static void module_change_cb(const char *module_name, const char *side_name)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "module");
    cJSON_AddStringToObject(root, "module", module_name ? module_name : "screen");
    cJSON_AddStringToObject(root, "side", side_name ? side_name : "right");
    cJSON_AddNumberToObject(root, "module_mode", settings_get()->module_mode);
    cJSON_AddBoolToObject(root, "gt911", gt911_ready());
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

static void matrix_key_event_cb(int key_index, bool pressed)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "type", "matrix_key");
    cJSON_AddNumberToObject(root, "index", key_index);
    cJSON_AddBoolToObject(root, "pressed", pressed);
    char *out = cJSON_PrintUnformatted(root);
    if (out) {
        broadcast_raw(out);
        free(out);
    }
    cJSON_Delete(root);
}

static esp_err_t ws_handler(httpd_req_t *req)
{
    int fd = httpd_req_to_sockfd(req);
    if (req->method == HTTP_GET) {
        ws_add_client(fd);
        ESP_LOGI(TAG, "WS client connected fd=%d", fd);
        return ESP_OK;
    }

    uint8_t buf[2049];
    httpd_ws_frame_t frame = {
        .type = HTTPD_WS_TYPE_TEXT,
        .payload = buf,
    };
    esp_err_t err = httpd_ws_recv_frame(req, &frame, sizeof(buf) - 1);
    if (err != ESP_OK) {
        ws_remove_client(fd);
        return err;
    }
    buf[frame.len] = 0;

    cJSON *root = cJSON_Parse((char *)buf);
    if (root == NULL) {
        return ESP_OK;
    }
    cJSON *type = cJSON_GetObjectItemCaseSensitive(root, "type");
    if (!cJSON_IsString(type)) {
        cJSON_Delete(root);
        return ESP_OK;
    }

    if (strcmp(type->valuestring, "stats") == 0) {
        pc_stats_update_json((char *)buf);
    } else if (strcmp(type->valuestring, "voice") == 0) {
        cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "text");
        if (cJSON_IsString(text)) {
            voice_chat_text(text->valuestring);
        }
    } else if (strcmp(type->valuestring, "light") == 0) {
        cJSON *mode = cJSON_GetObjectItemCaseSensitive(root, "mode");
        cJSON *bright = cJSON_GetObjectItemCaseSensitive(root, "brightness");
        cJSON *hue = cJSON_GetObjectItemCaseSensitive(root, "hue");
        app_config_t cfg = *settings_get();
        if (cJSON_IsNumber(mode)) cfg.led_mode = mode->valueint;
        if (cJSON_IsNumber(bright)) cfg.led_brightness = bright->valueint;
        if (cJSON_IsNumber(hue)) cfg.led_hue = hue->valueint;
        settings_apply(&cfg, true);
        spectrum_set_mode(cfg.led_mode);
        spectrum_set_brightness(cfg.led_brightness);
        spectrum_set_hue(cfg.led_hue);
    } else if (strcmp(type->valuestring, "macro_play") == 0) {
        cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "name");
        if (cJSON_IsString(name)) {
            macro_play(name->valuestring);
        }
    } else if (strcmp(type->valuestring, "ping") == 0) {
        httpd_ws_frame_t pong = {
            .type = HTTPD_WS_TYPE_TEXT,
            .payload = (uint8_t *)"{\"type\":\"pong\"}",
            .len = 15,
        };
        xSemaphoreTake(s_ws_lock, portMAX_DELAY);
        httpd_ws_send_frame(req, &pong);
        xSemaphoreGive(s_ws_lock);
    }
    cJSON_Delete(root);
    return ESP_OK;
}

/* ------------------------------ 配置 JSON ------------------------------ */
static cJSON *config_json(void)
{
    const app_config_t *c = settings_get();
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "wifi_ssid", c->wifi_ssid);
    cJSON_AddStringToObject(root, "wifi_pass", c->wifi_pass[0] ? SECRET_MASK : "");
    cJSON_AddStringToObject(root, "hostname", c->hostname);
    cJSON_AddStringToObject(root, "stt_base", c->stt_base);
    cJSON_AddStringToObject(root, "stt_key", c->stt_key[0] ? SECRET_MASK : "");
    cJSON_AddStringToObject(root, "stt_model", c->stt_model);
    cJSON_AddStringToObject(root, "llm_base", c->llm_base);
    cJSON_AddStringToObject(root, "llm_key", c->llm_key[0] ? SECRET_MASK : "");
    cJSON_AddStringToObject(root, "llm_model", c->llm_model);
    cJSON_AddStringToObject(root, "tts_base", c->tts_base);
    cJSON_AddStringToObject(root, "tts_key", c->tts_key[0] ? SECRET_MASK : "");
    cJSON_AddStringToObject(root, "tts_model", c->tts_model);
    cJSON_AddStringToObject(root, "tts_voice", c->tts_voice);
    cJSON_AddStringToObject(root, "system_prompt", c->system_prompt);
    cJSON_AddStringToObject(root, "weather_city", c->weather_city);
    cJSON_AddNumberToObject(root, "latitude", c->latitude);
    cJSON_AddNumberToObject(root, "longitude", c->longitude);
    cJSON_AddNumberToObject(root, "utc_offset_min", c->utc_offset_min);
    cJSON_AddNumberToObject(root, "volume", c->volume);
    cJSON_AddNumberToObject(root, "mic_gain_db", c->mic_gain_db);
    cJSON_AddNumberToObject(root, "brightness", c->brightness);
    cJSON_AddNumberToObject(root, "keyboard_link", c->keyboard_link);
    cJSON_AddNumberToObject(root, "led_on", c->led_on);
    cJSON_AddNumberToObject(root, "led_mode", c->led_mode);
    cJSON_AddNumberToObject(root, "led_brightness", c->led_brightness);
    cJSON_AddNumberToObject(root, "led_hue", c->led_hue);
    cJSON_AddNumberToObject(root, "led_speed", c->led_speed);
    cJSON_AddNumberToObject(root, "led_count", c->led_count);
    cJSON_AddNumberToObject(root, "led_sensitivity", c->led_sensitivity);
    cJSON_AddStringToObject(root, "bg_path", c->bg_path);
    cJSON_AddNumberToObject(root, "module_mode", c->module_mode);
    cJSON_AddNumberToObject(root, "dock_side", c->dock_side);
    cJSON_AddStringToObject(root, "active_module", keypad_module_active_name());
    cJSON_AddBoolToObject(root, "gt911", gt911_ready());
    cJSON_AddStringToObject(root, "ap_ssid", wifi_manager_ap_ssid());
    return root;
}

/* /api/led 和 WS 灯光消息只改灯光，不触发天气刷新 / WiFi 重连 */
static void apply_led_from_json(cJSON *root, bool save)
{
    app_config_t cfg = *settings_get();
    cJSON *v;

    v = cJSON_GetObjectItemCaseSensitive(root, "led_on");
    if (cJSON_IsNumber(v)) cfg.led_on = v->valueint ? 1 : 0;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_mode");
    if (cJSON_IsNumber(v)) cfg.led_mode = (uint8_t)v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_brightness");
    if (cJSON_IsNumber(v)) cfg.led_brightness = (uint8_t)v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_hue");
    if (cJSON_IsNumber(v)) cfg.led_hue = (uint8_t)v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_speed");
    if (cJSON_IsNumber(v)) cfg.led_speed = (uint8_t)v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_sensitivity");
    if (cJSON_IsNumber(v)) cfg.led_sensitivity = (uint8_t)v->valueint;
    v = cJSON_GetObjectItemCaseSensitive(root, "led_count");
    if (cJSON_IsNumber(v)) cfg.led_count = (uint16_t)v->valueint;

    if (cfg.led_brightness > 100) cfg.led_brightness = 100;
    if (cfg.led_speed > 100) cfg.led_speed = 100;
    if (cfg.led_sensitivity > 100) cfg.led_sensitivity = 100;
    if (cfg.led_count < 1) cfg.led_count = 1;
    if (cfg.led_count > 300) cfg.led_count = 300;

    settings_apply(&cfg, save);

    spectrum_set_mode(cfg.led_mode);
    spectrum_set_enabled(cfg.led_on != 0);
    spectrum_set_brightness(cfg.led_brightness);
    spectrum_set_hue(cfg.led_hue);
    spectrum_set_speed(cfg.led_speed);
    spectrum_set_sensitivity(cfg.led_sensitivity);
    spectrum_set_led_count(cfg.led_count);
}

static void apply_config_from_json(cJSON *root)
{
    app_config_t cfg = *settings_get();
    char old_ssid[33];
    char old_pass[65];
    strlcpy(old_ssid, cfg.wifi_ssid, sizeof(old_ssid));
    strlcpy(old_pass, cfg.wifi_pass, sizeof(old_pass));

#define GET_STR(key, field) do { \
        cJSON *v = cJSON_GetObjectItemCaseSensitive(root, key); \
        if (cJSON_IsString(v) && v->valuestring && \
            strcmp(v->valuestring, SECRET_MASK) != 0) { \
            strlcpy(cfg.field, v->valuestring, sizeof(cfg.field)); \
        } \
    } while (0)
#define GET_NUM(key, field) do { \
        cJSON *v = cJSON_GetObjectItemCaseSensitive(root, key); \
        if (cJSON_IsNumber(v)) cfg.field = (__typeof__(cfg.field))v->valueint; \
    } while (0)

    GET_STR("wifi_ssid", wifi_ssid);
    GET_STR("wifi_pass", wifi_pass);
    GET_STR("hostname", hostname);
    GET_STR("stt_base", stt_base);
    GET_STR("stt_key", stt_key);
    GET_STR("stt_model", stt_model);
    GET_STR("llm_base", llm_base);
    GET_STR("llm_key", llm_key);
    GET_STR("llm_model", llm_model);
    GET_STR("tts_base", tts_base);
    GET_STR("tts_key", tts_key);
    GET_STR("tts_model", tts_model);
    GET_STR("tts_voice", tts_voice);
    GET_STR("system_prompt", system_prompt);
    GET_STR("weather_city", weather_city);
    GET_STR("bg_path", bg_path);

    GET_NUM("volume", volume);
    GET_NUM("mic_gain_db", mic_gain_db);
    GET_NUM("brightness", brightness);
    GET_NUM("keyboard_link", keyboard_link);
    GET_NUM("led_on", led_on);
    GET_NUM("led_mode", led_mode);
    GET_NUM("led_brightness", led_brightness);
    GET_NUM("led_hue", led_hue);
    GET_NUM("led_speed", led_speed);
    GET_NUM("led_count", led_count);
    GET_NUM("led_sensitivity", led_sensitivity);
    GET_NUM("module_mode", module_mode);
    GET_NUM("dock_side", dock_side);

    if (cfg.module_mode > KEYPAD_MODULE_MATRIX) cfg.module_mode = KEYPAD_MODULE_AUTO;
    if (cfg.dock_side > KEYPAD_SIDE_LEFT) cfg.dock_side = KEYPAD_SIDE_RIGHT;

    cJSON *lat = cJSON_GetObjectItemCaseSensitive(root, "latitude");
    cJSON *lon = cJSON_GetObjectItemCaseSensitive(root, "longitude");
    if (cJSON_IsNumber(lat)) cfg.latitude = (float)lat->valuedouble;
    if (cJSON_IsNumber(lon)) cfg.longitude = (float)lon->valuedouble;

    if (cfg.led_count < 1) cfg.led_count = 1;
    if (cfg.led_count > 300) cfg.led_count = 300;

    settings_apply(&cfg, true);

#undef GET_STR
#undef GET_NUM

    audio_set_volume(cfg.volume);
    audio_set_mic_gain(cfg.mic_gain_db);
    lcd_backlight_set(cfg.brightness);
    spectrum_set_mode(cfg.led_mode);
    spectrum_set_enabled(cfg.led_on != 0);
    spectrum_set_brightness(cfg.led_brightness);
    spectrum_set_hue(cfg.led_hue);
    spectrum_set_speed(cfg.led_speed);
    spectrum_set_sensitivity(cfg.led_sensitivity);
    spectrum_set_led_count(cfg.led_count);
    keypad_module_notify_config_changed();
    weather_refresh();

    if ((strcmp(old_ssid, cfg.wifi_ssid) != 0 || strcmp(old_pass, cfg.wifi_pass) != 0) &&
        cfg.wifi_ssid[0]) {
        wifi_manager_set_credentials(cfg.wifi_ssid, cfg.wifi_pass);
    }
}

/* ------------------------------ REST ------------------------------ */
static esp_err_t index_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_send(req, web_config_html_start, web_config_html_end - web_config_html_start);
    return ESP_OK;
}

static esp_err_t config_get_handler(httpd_req_t *req)
{
    cJSON *root = config_json();
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t config_post_handler(httpd_req_t *req)
{
    char *body = heap_caps_malloc(4097, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL) {
        return send_error(req, "no mem"), ESP_OK;
    }
    int len = read_body(req, body, 4096);
    if (len <= 0) {
        heap_caps_free(body);
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    heap_caps_free(body);
    if (root == NULL) {
        return send_error(req, "bad json"), ESP_OK;
    }
    apply_config_from_json(root);
    cJSON_Delete(root);
    send_ok(req, "saved");
    return ESP_OK;
}

static esp_err_t wifi_post_handler(httpd_req_t *req)
{
    char body[512];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return send_error(req, "bad json"), ESP_OK;
    }
    cJSON *ssid = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    cJSON *pass = cJSON_GetObjectItemCaseSensitive(root, "pass");
    if (!cJSON_IsString(ssid)) {
        cJSON_Delete(root);
        return send_error(req, "missing ssid"), ESP_OK;
    }
    const char *pass_str = cJSON_IsString(pass) ? pass->valuestring : "";
    if (strcmp(pass_str, SECRET_MASK) == 0) {
        pass_str = settings_get()->wifi_pass;   /* 前端回传掩码，沿用已保存的密码 */
    }
    wifi_manager_set_credentials(ssid->valuestring, pass_str);
    cJSON_Delete(root);
    send_ok(req, "connecting");
    return ESP_OK;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "fw", esp_app_get_description()->version);
    cJSON_AddBoolToObject(root, "wifi", wifi_manager_connected());
    cJSON_AddStringToObject(root, "ip", wifi_manager_ip());
    cJSON_AddStringToObject(root, "ap", wifi_manager_ap_ssid());
    cJSON_AddNumberToObject(root, "rssi", wifi_manager_rssi());
    cJSON_AddNumberToObject(root, "usb_count", usb_monitor_device_count());
    cJSON_AddBoolToObject(root, "msc", usb_msc_mounted());
    cJSON_AddStringToObject(root, "msc_name", usb_msc_name());
    cJSON_AddNumberToObject(root, "msc_gb",
                            (double)usb_msc_total_bytes() / (1024.0 * 1024.0 * 1024.0));
    char voice_text[64];
    voice_copy_state_text(voice_text, sizeof(voice_text));
    cJSON_AddStringToObject(root, "voice", voice_text);
    cJSON_AddNumberToObject(root, "uptime", esp_timer_get_time() / 1000000);
    cJSON_AddNumberToObject(root, "heap_kb", esp_get_free_heap_size() / 1024);
    cJSON_AddStringToObject(root, "module", keypad_module_active_name());
    cJSON_AddNumberToObject(root, "module_mode", settings_get()->module_mode);
    cJSON_AddStringToObject(root, "side", keypad_module_side_name());
    cJSON_AddBoolToObject(root, "gt911", gt911_ready());
    cJSON_AddStringToObject(root, "usb_role", usb_role_get() == USB_ROLE_WIRED ? "wired" : "wireless");
    cJSON_AddNumberToObject(root, "pressed_mask", (double)keypad_module_pressed_mask());

    pc_stats_t st;
    pc_stats_get(&st);
    cJSON *pc = cJSON_AddObjectToObject(root, "pc");
    cJSON_AddBoolToObject(pc, "valid", st.valid);
    cJSON_AddNumberToObject(pc, "cpu", st.cpu_usage);
    cJSON_AddNumberToObject(pc, "mem", st.mem_usage);
    cJSON_AddNumberToObject(pc, "gpu", st.gpu_usage);
    cJSON_AddNumberToObject(pc, "cpu_temp", st.cpu_temp);
    cJSON_AddNumberToObject(pc, "gpu_temp", st.gpu_temp);

    weather_info_t wi;
    weather_get(&wi);
    cJSON *w = cJSON_AddObjectToObject(root, "weather");
    cJSON_AddBoolToObject(w, "valid", wi.valid);
    cJSON_AddNumberToObject(w, "temp", wi.temperature);
    cJSON_AddStringToObject(w, "desc", wi.desc);

    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

static esp_err_t voice_post_handler(httpd_req_t *req)
{
    char body[512];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    if (root == NULL) {
        return send_error(req, "bad json"), ESP_OK;
    }
    cJSON *text = cJSON_GetObjectItemCaseSensitive(root, "text");
    if (cJSON_IsString(text)) {
        voice_chat_text(text->valuestring);
    }
    cJSON_Delete(root);
    send_ok(req, "ok");
    return ESP_OK;
}

static esp_err_t voice_start_handler(httpd_req_t *req)
{
    voice_start_listen();
    send_ok(req, "listening");
    return ESP_OK;
}

static esp_err_t voice_stop_handler(httpd_req_t *req)
{
    voice_stop_listen();
    send_ok(req, "stopping");
    return ESP_OK;
}

static esp_err_t media_post_handler(httpd_req_t *req)
{
    char body[256];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    if (root) {
        cJSON *action = cJSON_GetObjectItemCaseSensitive(root, "action");
        if (cJSON_IsString(action)) {
            web_server_send_media(action->valuestring);
        }
        cJSON_Delete(root);
    }
    send_ok(req, "ok");
    return ESP_OK;
}

static esp_err_t led_post_handler(httpd_req_t *req)
{
    char body[512];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    if (root) {
        apply_led_from_json(root, true);
        cJSON_Delete(root);
    }
    send_ok(req, "ok");
    return ESP_OK;
}

static esp_err_t macro_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    char *json = macro_dup_json();
    if (json == NULL) {
        return send_error(req, "no mem"), ESP_OK;
    }
    httpd_resp_sendstr(req, json);
    free(json);
    return ESP_OK;
}

static esp_err_t macro_post_handler(httpd_req_t *req)
{
    char *body = heap_caps_malloc(16385, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL) {
        return send_error(req, "no mem"), ESP_OK;
    }
    int len = read_body(req, body, 16384);
    if (len <= 0) {
        heap_caps_free(body);
        return send_error(req, "bad body"), ESP_OK;
    }
    esp_err_t err = macro_set_json(body);
    heap_caps_free(body);
    if (err != ESP_OK) {
        return send_error(req, "invalid json"), ESP_OK;
    }
    send_ok(req, "saved");
    return ESP_OK;
}

static esp_err_t macro_play_handler(httpd_req_t *req)
{
    char body[256];
    if (read_body(req, body, sizeof(body)) <= 0) {
        return send_error(req, "bad body"), ESP_OK;
    }
    cJSON *root = cJSON_Parse(body);
    if (root) {
        cJSON *name = cJSON_GetObjectItemCaseSensitive(root, "name");
        if (cJSON_IsString(name)) {
            macro_play(name->valuestring);
        }
        cJSON_Delete(root);
    }
    send_ok(req, "ok");
    return ESP_OK;
}

static esp_err_t keymap_get_handler(httpd_req_t *req)
{
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Access-Control-Allow-Origin", "*");
    char *json = keypad_module_keymap_dup_json();
    if (json == NULL) {
        return send_error(req, "no mem"), ESP_OK;
    }
    httpd_resp_sendstr(req, json);
    free(json);
    return ESP_OK;
}

static esp_err_t keymap_post_handler(httpd_req_t *req)
{
    char *body = heap_caps_malloc(16385, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL) {
        return send_error(req, "no mem"), ESP_OK;
    }
    int len = read_body(req, body, 16384);
    if (len <= 0) {
        heap_caps_free(body);
        return send_error(req, "bad body"), ESP_OK;
    }
    esp_err_t err = keypad_module_keymap_set_json(body);
    heap_caps_free(body);
    if (err != ESP_OK) {
        return send_error(req, "invalid keymap json"), ESP_OK;
    }
    send_ok(req, "saved");
    return ESP_OK;
}

static esp_err_t usb_devices_handler(httpd_req_t *req)
{
    usb_mon_info_t list[16];
    int n = usb_monitor_get_devices(list, 16);
    cJSON *root = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(root, "devices");
    for (int i = 0; i < n; i++) {
        cJSON *d = cJSON_CreateObject();
        cJSON_AddNumberToObject(d, "addr", list[i].addr);
        cJSON_AddNumberToObject(d, "vid", list[i].vid);
        cJSON_AddNumberToObject(d, "pid", list[i].pid);
        cJSON_AddNumberToObject(d, "class", list[i].dev_class);
        cJSON_AddNumberToObject(d, "speed", list[i].speed);
        cJSON_AddStringToObject(d, "product", list[i].product);
        cJSON_AddItemToArray(arr, d);
    }
    cJSON_AddBoolToObject(root, "msc", usb_msc_mounted());
    cJSON_AddStringToObject(root, "msc_name", usb_msc_name());
    cJSON_AddNumberToObject(root, "msc_bytes", (double)usb_msc_total_bytes());
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

/* ------------------------------ 文件 ------------------------------ */
static esp_err_t fs_list_handler(httpd_req_t *req)
{
    char path[512];
    if (!get_query(req, "path", path, sizeof(path))) {
        strlcpy(path, "/usb", sizeof(path));
    }
    url_decode(path);
    if (!path_allowed(path)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }

    cJSON *root = cJSON_CreateObject();
    cJSON_AddStringToObject(root, "path", path);
    cJSON *arr = cJSON_AddArrayToObject(root, "entries");

    DIR *dir = opendir(path);
    if (dir) {
        struct dirent *ent;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char full[1024];
            snprintf(full, sizeof(full), "%s/%s", path, ent->d_name);
            struct stat st;
            if (stat(full, &st) != 0) {
                continue;
            }
            cJSON *e = cJSON_CreateObject();
            cJSON_AddStringToObject(e, "name", ent->d_name);
            cJSON_AddBoolToObject(e, "dir", S_ISDIR(st.st_mode));
            cJSON_AddNumberToObject(e, "size", (double)st.st_size);
            cJSON_AddItemToArray(arr, e);
        }
        closedir(dir);
    }
    send_json(req, root);
    cJSON_Delete(root);
    return ESP_OK;
}

#define FS_XFER_CHUNK (16 * 1024)

/* 文件传输缓冲优先放内部 RAM，避免 PSRAM 访问拖慢 USB/WiFi 搬运 */
static void *fs_xfer_alloc(size_t size)
{
    void *p = heap_caps_malloc(size, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (p == NULL) {
        p = heap_caps_malloc(size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return p;
}

static esp_err_t fs_download_handler(httpd_req_t *req)
{
    char path[512];
    if (!get_query(req, "path", path, sizeof(path))) {
        return send_error(req, "missing path"), ESP_OK;
    }
    url_decode(path);
    if (!path_allowed(path)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    FILE *f = fopen(path, "rb");
    if (f == NULL) {
        return send_error(req, "open failed"), ESP_OK;
    }
    httpd_resp_set_type(req, "application/octet-stream");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment");
    char *buf = fs_xfer_alloc(FS_XFER_CHUNK);
    if (buf == NULL) {
        fclose(f);
        return ESP_FAIL;
    }
    size_t n;
    while ((n = fread(buf, 1, FS_XFER_CHUNK, f)) > 0) {
        if (httpd_resp_send_chunk(req, buf, n) != ESP_OK) {
            break;
        }
    }
    heap_caps_free(buf);
    fclose(f);
    httpd_resp_send_chunk(req, NULL, 0);
    return ESP_OK;
}

static esp_err_t fs_upload_handler(httpd_req_t *req)
{
    char path[512];
    if (!get_query(req, "path", path, sizeof(path))) {
        return send_error(req, "missing path"), ESP_OK;
    }
    url_decode(path);
    if (!path_allowed(path)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    FILE *f = fopen(path, "wb");
    if (f == NULL) {
        return send_error(req, "open failed"), ESP_OK;
    }
    char *buf = fs_xfer_alloc(FS_XFER_CHUNK);
    if (buf == NULL) {
        fclose(f);
        return send_error(req, "no mem"), ESP_OK;
    }
    int remaining = req->content_len;
    while (remaining > 0) {
        int r = httpd_req_recv(req, buf, remaining > FS_XFER_CHUNK ? FS_XFER_CHUNK : remaining);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            break;
        }
        fwrite(buf, 1, r, f);
        remaining -= r;
    }
    heap_caps_free(buf);
    fclose(f);
    send_ok(req, "uploaded");
    return ESP_OK;
}

static esp_err_t fs_remove_recursive(const char *path, int depth)
{
    if (depth > 8) {
        return ESP_ERR_INVALID_ARG;
    }
    struct stat st;
    if (stat(path, &st) != 0) {
        return ESP_FAIL;
    }
    if (!S_ISDIR(st.st_mode)) {
        return remove(path) == 0 ? ESP_OK : ESP_FAIL;
    }

    DIR *dir = opendir(path);
    if (dir == NULL) {
        return ESP_FAIL;
    }
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
            continue;
        }
        char *child = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (child == NULL) {
            closedir(dir);
            return ESP_ERR_NO_MEM;
        }
        snprintf(child, 1024, "%s/%s", path, ent->d_name);
        fs_remove_recursive(child, depth + 1);
        heap_caps_free(child);
    }
    closedir(dir);
    return rmdir(path) == 0 ? ESP_OK : ESP_FAIL;
}

static esp_err_t fs_delete_handler(httpd_req_t *req)
{
    char path[512];
    if (!get_query(req, "path", path, sizeof(path))) {
        return send_error(req, "missing path"), ESP_OK;
    }
    url_decode(path);
    if (!path_allowed(path)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    if (fs_remove_recursive(path, 0) != ESP_OK) {
        return send_error(req, "delete failed"), ESP_OK;
    }
    send_ok(req, "deleted");
    return ESP_OK;
}

/* 递归复制（U 盘内部复制粘贴用） */
static esp_err_t fs_copy_recursive(const char *src, const char *dst, int depth)
{
    if (depth > 8) {
        return ESP_ERR_INVALID_ARG;
    }
    struct stat st;
    if (stat(src, &st) != 0) {
        return ESP_FAIL;
    }

    if (S_ISDIR(st.st_mode)) {
        if (mkdir(dst, 0777) != 0) {
            struct stat d;
            if (stat(dst, &d) != 0 || !S_ISDIR(d.st_mode)) {
                return ESP_FAIL;
            }
        }
        DIR *dir = opendir(src);
        if (dir == NULL) {
            return ESP_FAIL;
        }
        struct dirent *ent;
        esp_err_t err = ESP_OK;
        while ((ent = readdir(dir)) != NULL) {
            if (strcmp(ent->d_name, ".") == 0 || strcmp(ent->d_name, "..") == 0) {
                continue;
            }
            char *s = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            char *d = heap_caps_malloc(1024, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (s == NULL || d == NULL) {
                heap_caps_free(s);
                heap_caps_free(d);
                err = ESP_ERR_NO_MEM;
                break;
            }
            snprintf(s, 1024, "%s/%s", src, ent->d_name);
            snprintf(d, 1024, "%s/%s", dst, ent->d_name);
            err = fs_copy_recursive(s, d, depth + 1);
            heap_caps_free(s);
            heap_caps_free(d);
            if (err != ESP_OK) {
                break;
            }
        }
        closedir(dir);
        return err;
    }

    FILE *fi = fopen(src, "rb");
    if (fi == NULL) {
        return ESP_FAIL;
    }
    FILE *fo = fopen(dst, "wb");
    if (fo == NULL) {
        fclose(fi);
        return ESP_FAIL;
    }
    char *buf = fs_xfer_alloc(FS_XFER_CHUNK);
    if (buf == NULL) {
        fclose(fi);
        fclose(fo);
        remove(dst);
        return ESP_ERR_NO_MEM;
    }
    esp_err_t err = ESP_OK;
    size_t n;
    while ((n = fread(buf, 1, FS_XFER_CHUNK, fi)) > 0) {
        if (fwrite(buf, 1, n, fo) != n) {
            err = ESP_FAIL;
            break;
        }
    }
    heap_caps_free(buf);
    fclose(fi);
    fclose(fo);
    if (err != ESP_OK) {
        remove(dst);
    }
    return err;
}

static esp_err_t fs_mkdir_handler(httpd_req_t *req)
{
    char path[512];
    if (!get_query(req, "path", path, sizeof(path))) {
        return send_error(req, "missing path"), ESP_OK;
    }
    url_decode(path);
    if (!path_allowed(path)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    if (mkdir(path, 0777) != 0) {
        return send_error(req, "mkdir failed"), ESP_OK;
    }
    send_ok(req, "created");
    return ESP_OK;
}

static esp_err_t fs_rename_handler(httpd_req_t *req)
{
    char src[512];
    char dst[512];
    if (!get_query(req, "path", src, sizeof(src)) || !get_query(req, "to", dst, sizeof(dst))) {
        return send_error(req, "missing path/to"), ESP_OK;
    }
    url_decode(src);
    url_decode(dst);
    if (!path_allowed(src) || !path_allowed(dst)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    if (rename(src, dst) != 0) {
        return send_error(req, "rename failed"), ESP_OK;
    }
    send_ok(req, "renamed");
    return ESP_OK;
}

static esp_err_t fs_copy_handler(httpd_req_t *req)
{
    char src[512];
    char dst[512];
    if (!get_query(req, "path", src, sizeof(src)) || !get_query(req, "to", dst, sizeof(dst))) {
        return send_error(req, "missing path/to"), ESP_OK;
    }
    url_decode(src);
    url_decode(dst);
    if (!path_allowed(src) || !path_allowed(dst)) {
        return send_error(req, "path not allowed"), ESP_OK;
    }
    struct stat st;
    if (stat(dst, &st) == 0) {
        return send_error(req, "target exists"), ESP_OK;
    }
    if (fs_copy_recursive(src, dst, 0) != ESP_OK) {
        return send_error(req, "copy failed"), ESP_OK;
    }
    send_ok(req, "copied");
    return ESP_OK;
}

/* ------------------------------ 背景 ------------------------------ */
static uint32_t rd32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static int bmp_to_rgb565(const uint8_t *bmp, int len, uint16_t *out)
{
    if (len < 54 || bmp[0] != 'B' || bmp[1] != 'M') {
        return -1;
    }
    uint32_t offset = rd32(bmp + 10);
    int32_t w = (int32_t)rd32(bmp + 18);
    int32_t h = (int32_t)rd32(bmp + 22);
    uint16_t bpp = (uint16_t)(bmp[28] | (bmp[29] << 8));
    uint32_t comp = rd32(bmp + 30);
    if (w != LCD_H_RES || (h != LCD_V_RES && h != -LCD_V_RES) ||
        (bpp != 24 && bpp != 32) || comp != 0) {
        return -2;
    }
    bool bottom_up = h > 0;
    int abs_h = h > 0 ? h : -h;
    int row_bytes = (w * bpp / 8 + 3) & ~3;
    if (offset + (uint32_t)row_bytes * abs_h > (uint32_t)len) {
        return -3;
    }
    for (int y = 0; y < abs_h; y++) {
        int src_y = bottom_up ? (abs_h - 1 - y) : y;
        const uint8_t *row = bmp + offset + (size_t)src_y * row_bytes;
        for (int x = 0; x < w; x++) {
            uint8_t b = row[x * (bpp / 8) + 0];
            uint8_t g = row[x * (bpp / 8) + 1];
            uint8_t r = row[x * (bpp / 8) + 2];
            out[y * LCD_H_RES + x] = (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
        }
    }
    return 0;
}

static esp_err_t bg_upload_handler(httpd_req_t *req)
{
    int len = req->content_len;
    if (len < 44 || len > 4 * 1024 * 1024) {
        return send_error(req, "bad size"), ESP_OK;
    }
    uint8_t *body = heap_caps_malloc(len, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    uint16_t *rgb = heap_caps_malloc((size_t)LCD_H_RES * LCD_V_RES * 2,
                                     MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (body == NULL || rgb == NULL) {
        heap_caps_free(body);
        heap_caps_free(rgb);
        return send_error(req, "no mem"), ESP_OK;
    }
    int total = 0;
    while (total < len) {
        int r = httpd_req_recv(req, (char *)body + total, len - total);
        if (r == HTTPD_SOCK_ERR_TIMEOUT) {
            continue;
        }
        if (r <= 0) {
            break;
        }
        total += r;
    }

    int rc;
    if (total >= 2 && body[0] == 'B' && body[1] == 'M') {
        rc = bmp_to_rgb565(body, total, rgb);
    } else if (total == LCD_H_RES * LCD_V_RES * 2) {
        memcpy(rgb, body, total);
        rc = 0;
    } else {
        rc = -4;
    }
    heap_caps_free(body);
    if (rc != 0) {
        heap_caps_free(rgb);
        return send_error(req, "unsupported image"), ESP_OK;
    }

    FILE *f = fopen("/storage/bg.raw", "wb");
    if (f == NULL) {
        heap_caps_free(rgb);
        return send_error(req, "open failed"), ESP_OK;
    }
    fwrite(rgb, 1, (size_t)LCD_H_RES * LCD_V_RES * 2, f);
    fclose(f);
    heap_caps_free(rgb);

    app_config_t cfg = *settings_get();
    strlcpy(cfg.bg_path, "/storage/bg.raw", sizeof(cfg.bg_path));
    settings_apply(&cfg, true);
    ui_reload_background();
    send_ok(req, "背景已更新");
    return ESP_OK;
}

static esp_err_t bg_clear_handler(httpd_req_t *req)
{
    app_config_t cfg = *settings_get();
    cfg.bg_path[0] = 0;
    settings_apply(&cfg, true);
    remove("/storage/bg.raw");
    ui_reload_background();
    send_ok(req, "已恢复默认");
    return ESP_OK;
}

/* ------------------------------ 系统操作 ------------------------------ */
static void delayed_restart_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(400));
    esp_restart();
}

static esp_err_t reboot_handler(httpd_req_t *req)
{
    send_ok(req, "rebooting");
    xTaskCreate(delayed_restart_task, "reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static void delayed_poweroff_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(300));
    power_off();
    vTaskDelete(NULL);
}

static esp_err_t poweroff_handler(httpd_req_t *req)
{
    send_ok(req, "powering off");
    xTaskCreate(delayed_poweroff_task, "poweroff", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static esp_err_t factory_handler(httpd_req_t *req)
{
    settings_factory_reset();
    send_ok(req, "factory reset");
    xTaskCreate(delayed_restart_task, "reboot", 2048, NULL, 5, NULL);
    return ESP_OK;
}

static void delayed_toggle_task(void *arg)
{
    (void)arg;
    vTaskDelay(pdMS_TO_TICKS(400));
    usb_role_switch(usb_role_get() == USB_ROLE_WIRED ? USB_ROLE_WIRELESS : USB_ROLE_WIRED);
}

static esp_err_t usb_toggle_handler(httpd_req_t *req)
{
    send_ok(req, "restarting");
    xTaskCreate(delayed_toggle_task, "usbtoggle", 2048, NULL, 5, NULL);
    return ESP_OK;
}

/* ------------------------------ 状态广播 ------------------------------ */
static void broadcast_task(void *arg)
{
    (void)arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(2000));

        cJSON *root = cJSON_CreateObject();
        cJSON_AddStringToObject(root, "type", "status");
        cJSON_AddBoolToObject(root, "wifi", wifi_manager_connected());
        cJSON_AddStringToObject(root, "ip", wifi_manager_ip());
        cJSON_AddNumberToObject(root, "usb_count", usb_monitor_device_count());
        cJSON_AddBoolToObject(root, "msc", usb_msc_mounted());
        char voice_text[64];
        voice_copy_state_text(voice_text, sizeof(voice_text));
        cJSON_AddStringToObject(root, "voice", voice_text);
        cJSON_AddNumberToObject(root, "heap_kb", esp_get_free_heap_size() / 1024);
        cJSON_AddStringToObject(root, "module", keypad_module_active_name());
        cJSON_AddNumberToObject(root, "module_mode", settings_get()->module_mode);
        cJSON_AddStringToObject(root, "side", keypad_module_side_name());
        cJSON_AddBoolToObject(root, "gt911", gt911_ready());
        cJSON_AddStringToObject(root, "usb_role", usb_role_get() == USB_ROLE_WIRED ? "wired" : "wireless");
        char *out = cJSON_PrintUnformatted(root);
        if (out) {
            broadcast_raw(out);
            free(out);
        }
        cJSON_Delete(root);

        int count = usb_monitor_device_count();
        if (count != s_last_usb_count) {
            s_last_usb_count = count;
            cJSON *u = cJSON_CreateObject();
            cJSON_AddStringToObject(u, "type", "usb");
            cJSON_AddNumberToObject(u, "count", count);
            char *s = cJSON_PrintUnformatted(u);
            if (s) {
                broadcast_raw(s);
                free(s);
            }
            cJSON_Delete(u);
        }
    }
}

/* ------------------------------ 注册 ------------------------------ */
esp_err_t web_server_start(void)
{
    s_ws_lock = xSemaphoreCreateMutex();
    for (int i = 0; i < 4; i++) {
        s_clients[i] = -1;
    }

    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.max_uri_handlers = 36;
    cfg.stack_size = 10240;
    cfg.lru_purge_enable = true;
    cfg.max_open_sockets = 8;
    cfg.uri_match_fn = httpd_uri_match_wildcard;

    esp_err_t err = httpd_start(&s_server, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(err));
        return err;
    }

    static const httpd_uri_t uris[] = {
        {.uri = "/", .method = HTTP_GET, .handler = index_handler},
        {.uri = "/api/config", .method = HTTP_GET, .handler = config_get_handler},
        {.uri = "/api/config", .method = HTTP_POST, .handler = config_post_handler},
        {.uri = "/api/wifi", .method = HTTP_POST, .handler = wifi_post_handler},
        {.uri = "/api/status", .method = HTTP_GET, .handler = status_handler},
        {.uri = "/api/voice", .method = HTTP_POST, .handler = voice_post_handler},
        {.uri = "/api/voice/start", .method = HTTP_POST, .handler = voice_start_handler},
        {.uri = "/api/voice/stop", .method = HTTP_POST, .handler = voice_stop_handler},
        {.uri = "/api/media", .method = HTTP_POST, .handler = media_post_handler},
        {.uri = "/api/led", .method = HTTP_POST, .handler = led_post_handler},
        {.uri = "/api/macro", .method = HTTP_GET, .handler = macro_get_handler},
        {.uri = "/api/macro", .method = HTTP_POST, .handler = macro_post_handler},
        {.uri = "/api/macro/play", .method = HTTP_POST, .handler = macro_play_handler},
        {.uri = "/api/keymap", .method = HTTP_GET, .handler = keymap_get_handler},
        {.uri = "/api/keymap", .method = HTTP_POST, .handler = keymap_post_handler},
        {.uri = "/api/usb/devices", .method = HTTP_GET, .handler = usb_devices_handler},
        {.uri = "/api/fs/list", .method = HTTP_GET, .handler = fs_list_handler},
        {.uri = "/api/fs/download", .method = HTTP_GET, .handler = fs_download_handler},
        {.uri = "/api/fs/upload", .method = HTTP_POST, .handler = fs_upload_handler},
        {.uri = "/api/fs/delete", .method = HTTP_POST, .handler = fs_delete_handler},
        {.uri = "/api/fs/mkdir", .method = HTTP_POST, .handler = fs_mkdir_handler},
        {.uri = "/api/fs/rename", .method = HTTP_POST, .handler = fs_rename_handler},
        {.uri = "/api/fs/copy", .method = HTTP_POST, .handler = fs_copy_handler},
        {.uri = "/api/bg/upload", .method = HTTP_POST, .handler = bg_upload_handler},
        {.uri = "/api/bg/clear", .method = HTTP_POST, .handler = bg_clear_handler},
        {.uri = "/api/reboot", .method = HTTP_POST, .handler = reboot_handler},
        {.uri = "/api/poweroff", .method = HTTP_POST, .handler = poweroff_handler},
        {.uri = "/api/factory", .method = HTTP_POST, .handler = factory_handler},
        {.uri = "/api/usb_mode/toggle", .method = HTTP_POST, .handler = usb_toggle_handler},
    };
    for (size_t i = 0; i < sizeof(uris) / sizeof(uris[0]); i++) {
        httpd_register_uri_handler(s_server, &uris[i]);
    }

    static const httpd_uri_t ws_uri = {
        .uri = "/ws",
        .method = HTTP_GET,
        .handler = ws_handler,
        .user_ctx = NULL,
        .is_websocket = true,
    };
    httpd_register_uri_handler(s_server, &ws_uri);

    voice_set_event_callback(voice_event_cb);
    macro_set_broadcast_callback(macro_event_cb);
    keypad_module_set_change_callback(module_change_cb);
    keypad_module_set_key_event_callback(matrix_key_event_cb);

    xTaskCreate(broadcast_task, "ws_status", 4096, NULL, 2, NULL);
    ESP_LOGI(TAG, "web server started on :80");
    return ESP_OK;
}
