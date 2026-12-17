#include "wifi_manager.h"

#include <string.h>
#include <time.h>

#include "board_pins.h"
#include "c6_ctrl.h"
#include "esp_app_desc.h"
#include "esp_event.h"
#include "esp_hosted.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_sntp.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include "lwip/sockets.h"
#include "mdns.h"
#include "keypad_module.h"
#include "settings.h"

static const char *TAG = "wifi";

static volatile bool s_connected;
static volatile bool s_ap_up;
static char s_ip[16] = "0.0.0.0";
static char s_ap_ssid[32];
static volatile bool s_retry = true;
static bool s_sntp_started;

static void sntp_start(void)
{
    if (s_sntp_started) {
        return;
    }
    s_sntp_started = true;
    const app_config_t *cfg = settings_get();
    int off = cfg->utc_offset_min;
    int sign = off >= 0 ? '-' : '+';   /* POSIX TZ 的符号与 UTC 偏移相反 */
    int abs_off = off >= 0 ? off : -off;
    char tz[24];
    snprintf(tz, sizeof(tz), "UTC%c%d:%02d", sign, abs_off / 60, abs_off % 60);
    setenv("TZ", tz, 1);
    tzset();
    esp_sntp_setoperatingmode(SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "ntp.aliyun.com");
    esp_sntp_init();
    ESP_LOGI(TAG, "SNTP started");
}

static void mdns_start(void)
{
    static bool started;
    if (started) {
        return;
    }
    esp_err_t err = mdns_init();
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "mDNS init failed: %s", esp_err_to_name(err));
        return;
    }
    const app_config_t *cfg = settings_get();
    mdns_hostname_set(cfg->hostname);
    mdns_instance_name_set("Hub Keyboard");
    mdns_service_add(NULL, "_espkeyboard", "_tcp", 80, NULL, 0);
    mdns_service_add(NULL, "_http", "_tcp", 80, NULL, 0);
    mdns_txt_item_t txt[] = {
        {"model", "hub_keyboard"},
        {"fw", esp_app_get_description()->version},
    };
    mdns_service_txt_set("_espkeyboard", "_tcp", txt, 2);
    started = true;
    ESP_LOGI(TAG, "mDNS: %s.local", cfg->hostname);
}

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg;
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_STA_START) {
            const app_config_t *cfg = settings_get();
            if (cfg->wifi_ssid[0]) {
                esp_wifi_connect();
            }
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            s_connected = false;
            strlcpy(s_ip, "0.0.0.0", sizeof(s_ip));
            ESP_LOGW(TAG, "STA disconnected");
        } else if (id == WIFI_EVENT_AP_START) {
            s_ap_up = true;
            ESP_LOGI(TAG, "AP started: %s", s_ap_ssid);
            mdns_start();
        } else if (id == WIFI_EVENT_AP_STOP) {
            s_ap_up = false;
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *evt = (ip_event_got_ip_t *)data;
        snprintf(s_ip, sizeof(s_ip), IPSTR, IP2STR(&evt->ip_info.ip));
        s_connected = true;
        ESP_LOGI(TAG, "STA got IP: %s", s_ip);
        sntp_start();
        mdns_start();
    }
}

static void connect_sta(void)
{
    const app_config_t *cfg = settings_get();
    if (cfg->wifi_ssid[0] == 0) {
        return;
    }
    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, cfg->wifi_ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, cfg->wifi_pass, sizeof(wc.sta.password));
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
    wc.sta.pmf_cfg.capable = true;
    esp_wifi_set_config(WIFI_IF_STA, &wc);
    esp_wifi_connect();
    ESP_LOGI(TAG, "connecting to '%s'", cfg->wifi_ssid);
}

static void retry_task(void *arg)
{
    (void)arg;
    while (1) {
        vTaskDelay(pdMS_TO_TICKS(5000));
        const app_config_t *cfg = settings_get();
        if (!s_connected && cfg->wifi_ssid[0] && s_retry) {
            ESP_LOGI(TAG, "retry STA...");
            connect_sta();
        }
    }
}

static void discovery_task(void *arg)
{
    (void)arg;
    int sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_IP);
    if (sock < 0) {
        vTaskDelete(NULL);
        return;
    }
    int broadcast = 1;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, &broadcast, sizeof(broadcast));

    struct sockaddr_in dest = {
        .sin_family = AF_INET,
        .sin_port = htons(3232),
        .sin_addr.s_addr = htonl(INADDR_BROADCAST),
    };

    while (1) {
        if (s_connected || s_ap_up) {
            const app_config_t *cfg = settings_get();
            const char *mod = keypad_module_active_name();
            const char *side = keypad_module_side_name();
            const char *fw_ver = esp_app_get_description()->version;
            char msg[264];
            if (s_connected) {
                int n = snprintf(msg, sizeof(msg),
                                 "{\"magic\":\"HUBKB\",\"name\":\"%s\",\"ip\":\"%s\",\"port\":80,\"model\":\"hub_keyboard\",\"fw\":\"%s\",\"module\":\"%s\",\"side\":\"%s\"}",
                                 cfg->hostname, s_ip, fw_ver, mod, side);
                sendto(sock, msg, n, 0, (struct sockaddr *)&dest, sizeof(dest));
            }
            if (s_ap_up) {
                int n = snprintf(msg, sizeof(msg),
                                 "{\"magic\":\"HUBKB\",\"name\":\"%s\",\"ip\":\"192.168.4.1\",\"port\":80,\"model\":\"hub_keyboard\",\"fw\":\"%s\",\"module\":\"%s\",\"side\":\"%s\"}",
                                 cfg->hostname, fw_ver, mod, side);
                sendto(sock, msg, n, 0, (struct sockaddr *)&dest, sizeof(dest));
            }
        }
        vTaskDelay(pdMS_TO_TICKS(1500));
    }
}

esp_err_t wifi_manager_start(void)
{
    const app_config_t *cfg = settings_get();

    esp_err_t netif_err = esp_netif_init();
    if (netif_err != ESP_OK && netif_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(netif_err);
    }
    esp_err_t loop_err = esp_event_loop_create_default();
    if (loop_err != ESP_OK && loop_err != ESP_ERR_INVALID_STATE) {
        ESP_ERROR_CHECK(loop_err);
    }

    int hret = esp_hosted_init();
    if (hret != 0) {
        ESP_LOGE(TAG, "esp_hosted_init failed: 0x%x（C6 从机固件是否已烧录？）", hret);
    } else {
        /* C6 可能比 P4 晚上电，连接失败时重试几次 */
        for (int i = 0; i < 3; i++) {
            hret = esp_hosted_connect_to_slave();
            if (hret == 0) {
                break;
            }
            ESP_LOGW(TAG, "connect to C6 failed (try %d): 0x%x", i + 1, hret);
            vTaskDelay(pdMS_TO_TICKS(1000));
        }
        if (hret == 0) {
            ESP_LOGI(TAG, "ESP-Hosted transport ready");
            c6_ctrl_init();
        } else {
            ESP_LOGE(TAG, "give up connecting to C6: 0x%x", hret);
        }
    }

    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t init_cfg = WIFI_INIT_CONFIG_DEFAULT();
    esp_err_t err = esp_wifi_init(&init_cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_init failed: %s", esp_err_to_name(err));
        return err;
    }

    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, wifi_event_handler, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, wifi_event_handler, NULL));

    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA));
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));

    uint8_t mac[6] = {0};
    esp_read_mac(mac, ESP_MAC_WIFI_SOFTAP);
    snprintf(s_ap_ssid, sizeof(s_ap_ssid), "HubKeyboard-%02X%02X", mac[4], mac[5]);

    wifi_config_t ap = {0};
    strlcpy((char *)ap.ap.ssid, s_ap_ssid, sizeof(ap.ap.ssid));
    ap.ap.ssid_len = strlen(s_ap_ssid);
    strlcpy((char *)ap.ap.password, "hub12345", sizeof(ap.ap.password));
    ap.ap.channel = 6;
    ap.ap.max_connection = 4;
    ap.ap.authmode = WIFI_AUTH_WPA2_PSK;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap));

    if (cfg->wifi_ssid[0]) {
        wifi_config_t sta = {0};
        strlcpy((char *)sta.sta.ssid, cfg->wifi_ssid, sizeof(sta.sta.ssid));
        strlcpy((char *)sta.sta.password, cfg->wifi_pass, sizeof(sta.sta.password));
        sta.sta.threshold.authmode = WIFI_AUTH_OPEN;
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta));
    }

    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return err;
    }

    xTaskCreate(retry_task, "wifi_retry", 3072, NULL, 2, NULL);
    xTaskCreate(discovery_task, "discovery", 3072, NULL, 2, NULL);

    ESP_LOGI(TAG, "WiFi started, AP='%s' pass='hub12345'", s_ap_ssid);
    return ESP_OK;
}

bool wifi_manager_connected(void)
{
    return s_connected;
}

const char *wifi_manager_ip(void)
{
    return s_ip;
}

const char *wifi_manager_ap_ssid(void)
{
    return s_ap_ssid;
}

int wifi_manager_rssi(void)
{
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) {
        return ap.rssi;
    }
    return 0;
}

esp_err_t wifi_manager_set_credentials(const char *ssid, const char *pass)
{
    if (ssid == NULL || ssid[0] == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    settings_set_wifi(ssid, pass);

    wifi_config_t wc = {0};
    strlcpy((char *)wc.sta.ssid, ssid, sizeof(wc.sta.ssid));
    strlcpy((char *)wc.sta.password, pass ? pass : "", sizeof(wc.sta.password));
    wc.sta.threshold.authmode = WIFI_AUTH_OPEN;
    esp_wifi_set_config(WIFI_IF_STA, &wc);

    s_retry = true;
    esp_wifi_disconnect();
    vTaskDelay(pdMS_TO_TICKS(200));
    esp_wifi_connect();
    ESP_LOGI(TAG, "new credentials applied, connecting to '%s'", ssid);
    return ESP_OK;
}
