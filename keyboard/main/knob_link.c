#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include "knob_link.h"
#include "board.h"
#include "battery_led.h"
#include "ble_keys.h"
#include "network_link.h"
#include "user_controls.h"
#include "power_policy.h"
#include "esp_app_desc.h"
#include "esp_now.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "esp_heap_caps.h"
#include "driver/uart.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"
#include "freertos/queue.h"

/* Reimplemented from the knob's public LX v1 protocol document + automatic ESP-NOW return bridge. */
static QueueHandle_t s_stats_queue;
static QueueHandle_t s_preview_queue;
static QueueHandle_t s_motor_queue;
static QueueHandle_t s_cfg_queue;
typedef struct { uint8_t op,a0,a1,a2; } motor_cmd_t;
typedef struct { uint8_t len,bytes[20]; } custom_cfg_msg_t;
static custom_cfg_msg_t s_latest_cfg;
static bool s_have_latest_cfg;
static uint8_t s_preview_sent=2;
static uint32_t s_preview_written;
typedef struct { uint8_t size,bytes[54]; } injection_t;
static QueueHandle_t s_inject;
static esp_err_t (*s_handler)(uint8_t,const uint8_t *,size_t);
static uint32_t s_written,s_received,s_bad,s_applied,s_rejected,s_power_written,s_power_errors,s_rf_written;
static bool s_knob_direct_rx_ok=false,s_knob_rf_rx_ok=false;
static bool s_rf_peer_ready=false;
static uint8_t s_rf_mac[6]={0};
static uint8_t s_rf_token[4]={0};
static int64_t s_last_rf_seen_us=0;
static uint16_t s_mv;
static int16_t s_ma;
static uint8_t s_values[3];
static uint32_t s_power_changes,s_switch_errors;

static uint8_t crc8(const uint8_t *bytes,size_t n)
{
    uint8_t crc=0;
    while(n--) { crc^=*bytes++;for(unsigned i=0;i<8;i++) crc=crc&0x80?(crc<<1)^7:crc<<1; }
    return crc;
}
void knob_set_handler(esp_err_t (*handler)(uint8_t,const uint8_t *,size_t)) { s_handler=handler; }
esp_err_t knob_inject(const uint8_t *bytes,size_t n)
{
    if(!n || n>54) return ESP_ERR_INVALID_ARG;
    injection_t item={.size=n};memcpy(item.bytes,bytes,n);
    return xQueueSend(s_inject,&item,0)==pdTRUE?ESP_OK:ESP_ERR_TIMEOUT;
}
static size_t encode_frame(uint8_t *dst,uint8_t type,const uint8_t *payload,size_t n)
{
    if(n>48) return 0;
    dst[0]=0x4c;dst[1]=0x58;dst[2]=1;dst[3]=type;dst[4]=(uint8_t)n;
    if(n && payload) memcpy(dst+5,payload,n);
    dst[5+n]=crc8(dst+2,n+3);
    return n+6;
}
static bool rf_send_raw_frames(const uint8_t *frames,size_t flen)
{
    if(!s_rf_peer_ready || !flen || flen>230) return false;
    if((esp_timer_get_time()-s_last_rf_seen_us)>15000000LL) return false;
    uint8_t pkt[8+230];
    pkt[0]='L';pkt[1]='X';pkt[2]='E';pkt[3]=0x01;
    memcpy(pkt+4,s_rf_token,4);
    memcpy(pkt+8,frames,flen);
    if(esp_now_send(s_rf_mac,pkt,8+flen)==ESP_OK) {
        s_rf_written++;
        return true;
    }
    return false;
}
static bool send_frame(uint8_t type,const uint8_t *payload,size_t n)
{
    uint8_t frame[54];
    size_t flen=encode_frame(frame,type,payload,n);
    if(!flen) return false;
    bool wired_ok=(board_knob_write(frame,flen)==(int)flen);
    bool rf_ok=false;
    if(!s_knob_direct_rx_ok && s_rf_peer_ready) {
        rf_ok=rf_send_raw_frames(frame,flen);
    }
    return wired_ok || rf_ok;
}
static size_t encode_keyboard_fw_info(uint8_t *dst)
{
    const char *ver=esp_app_get_description()->version;
    size_t vlen=ver?strlen(ver):0;
    if(vlen>31) vlen=31;
    uint8_t payload[32]={0};
    payload[0]=(uint8_t)board_hw_version();
    if(vlen) memcpy(payload+1,ver,vlen);
    return encode_frame(dst,0x87,payload,1+vlen);
}
static bool send_keyboard_fw_info(void)
{
    const char *ver=esp_app_get_description()->version;
    size_t vlen=ver?strlen(ver):0;
    if(vlen>31) vlen=31;
    uint8_t payload[32]={0};
    payload[0]=(uint8_t)board_hw_version();
    if(vlen) memcpy(payload+1,ver,vlen);
    return send_frame(0x87,payload,1+vlen);
}
static void knob_rf_on_beacon(const uint8_t *payload,size_t len)
{
    if(len<12 || payload[0]!=0xE0) return;
    const uint8_t *mac=payload+1;
    const uint8_t *tok=payload+7;
    uint8_t kb_ch=0;
    wifi_second_chan_t sec=WIFI_SECOND_CHAN_NONE;
    if(esp_wifi_get_channel(&kb_ch,&sec)!=ESP_OK) {
        (void)network_start(false);
        (void)esp_wifi_get_channel(&kb_ch,&sec);
    }
    esp_now_peer_num_t pnum={0};
    if(esp_now_get_peer_num(&pnum)==ESP_ERR_ESPNOW_NOT_INIT) {
        if(esp_now_init()!=ESP_OK) return;
    }
    esp_now_peer_info_t peer={
        .channel=0,
        .ifidx=WIFI_IF_STA,
        .encrypt=false,
    };
    memcpy(peer.peer_addr,mac,6);
    esp_err_t rc=esp_now_is_peer_exist(mac)?esp_now_mod_peer(&peer):esp_now_add_peer(&peer);
    if(rc!=ESP_OK) return;

    bool peer_changed=!s_rf_peer_ready || memcmp(s_rf_mac,mac,6)!=0 || memcmp(s_rf_token,tok,4)!=0;
    memcpy(s_rf_mac,mac,6);
    memcpy(s_rf_token,tok,4);
    s_rf_peer_ready=true;
    s_last_rf_seen_us=esp_timer_get_time();

    /* Only send welcome burst on initial channel lock or when Knob rebooted with a new session token */
    if(!s_knob_direct_rx_ok && (peer_changed || !s_knob_rf_rx_ok)) {
        uint8_t welcome[128];
        size_t wlen=encode_keyboard_fw_info(welcome);
        if(s_mv>0) {
            uint8_t p[4]={(uint8_t)s_mv,(uint8_t)(s_mv>>8),(uint8_t)((uint16_t)s_ma),(uint8_t)((uint16_t)s_ma>>8)};
            wlen+=encode_frame(welcome+wlen,0x82,p,4);
        }
        if(s_have_latest_cfg) {
            wlen+=encode_frame(welcome+wlen,0x85,s_latest_cfg.bytes,s_latest_cfg.len);
        }
        uint8_t sound=user_controls_sound_on();
        wlen+=encode_frame(welcome+wlen,0x84,&sound,1);
        (void)rf_send_raw_frames(welcome,wlen);
    }
}
void knob_host_stats(const uint8_t values[3])
{
    /* GPU 0xFF means "no sample"; forward it so the knob can show "--". */
    if(values[0]>100 || values[2]>100 || (values[1]>100 && values[1]!=0xFF)) return;
    if(s_stats_queue) xQueueOverwrite(s_stats_queue,values);
}
void knob_power_preview(bool pressed)
{
    uint8_t value=pressed;
    /* Scan never waits on UART; the knob task forwards the latest held state. */
    if(s_preview_queue) xQueueOverwrite(s_preview_queue,&value);
}
esp_err_t knob_send_custom_cfg(bool active,uint8_t haptic_profile,uint8_t preset_idx,const char *label)
{
    if(!s_cfg_queue) return ESP_ERR_INVALID_STATE;
    custom_cfg_msg_t msg={0};
    msg.bytes[0]=active?1:0;
    msg.bytes[1]=haptic_profile;
    msg.bytes[2]=preset_idx&0x03;
    size_t n=3;
    if(label) {
        while(*label && n<18) {
            unsigned char ch=(unsigned char)*label++;
            if(ch>=0x20 && ch<=0x7E) msg.bytes[n++]=(uint8_t)ch;
        }
    }
    msg.len=(uint8_t)n;
    xQueueOverwrite(s_cfg_queue,&msg);
    return ESP_OK;
}
esp_err_t knob_send_motor_cmd(uint8_t op,uint8_t a0,uint8_t a1,uint8_t a2)
{
    if(!s_motor_queue) return ESP_ERR_INVALID_STATE;
    power_policy_activity();
    motor_cmd_t cmd={op,a0,a1,a2};
    return xQueueSend(s_motor_queue,&cmd,0)==pdTRUE?ESP_OK:ESP_ERR_TIMEOUT;
}
bool knob_link_online(void)
{
    return board_knob_powered();
}
static void knob_task(void *arg)
{
    (void)arg;uint8_t buffer[96];size_t used=0;int64_t next_power=0,next_audio=0,next_fw=0;
    uint8_t preview=0,desired[3]={0};bool stats_pending=false,cfg_pending=false;
    int64_t ready_at=0,resync_at=0;
    while(1) {
        int64_t now=esp_timer_get_time();
        bool on=!power_policy_dark() && !power_policy_shutting_down();
        if(on!=board_knob_powered()) {
            esp_err_t rc=board_knob_power(on);
            if(rc==ESP_OK) {
                s_power_changes++;used=0;uart_flush_input(UART_NUM_1);
                ready_at=now+800000;resync_at=on?now+3000000:0;
                stats_pending=true;cfg_pending=s_have_latest_cfg;s_preview_sent=2;next_audio=0;next_fw=0;
                printf("LX_KNOB_POWER on=%u gpio39=%d\n",on,board_knob_power_level());
            } else s_switch_errors++;
        }
        bool ready=on && board_knob_powered() && now>=ready_at;
        if(resync_at && now>=resync_at) {
            resync_at=0;stats_pending=true;cfg_pending=s_have_latest_cfg;s_preview_sent=2;next_audio=0;next_power=0;next_fw=0;
        }
        custom_cfg_msg_t next_cfg;
        if(xQueueReceive(s_cfg_queue,&next_cfg,0)==pdTRUE) {
            s_latest_cfg=next_cfg;s_have_latest_cfg=true;cfg_pending=true;
        }
        if(ready && cfg_pending && s_have_latest_cfg && send_frame(0x85,s_latest_cfg.bytes,s_latest_cfg.len)) {
            cfg_pending=false;
        }
        if(ready) {
            motor_cmd_t mcmd;
            while(xQueueReceive(s_motor_queue,&mcmd,0)==pdTRUE) {
                if(mcmd.op==8) {
                    motor_cmd_t peek;
                    while(xQueuePeek(s_motor_queue,&peek,0)==pdTRUE && peek.op==8) {
                        uint8_t rel_flag=(uint8_t)(mcmd.a2 & 0x02u);
                        (void)xQueueReceive(s_motor_queue,&mcmd,0);
                        mcmd.a2 |= rel_flag;
                    }
                }
                uint8_t mp[4]={mcmd.op,mcmd.a0,mcmd.a1,mcmd.a2};
                (void)send_frame(0x86,mp,sizeof(mp));
            }
        }
        xQueueReceive(s_preview_queue,&preview,0);
        if(ready && preview!=s_preview_sent && send_frame(0x83,&preview,1)) {
            s_preview_sent=preview;s_preview_written++;
        }
        uint8_t values[3];
        if(xQueueReceive(s_stats_queue,values,0)==pdTRUE) {
            memcpy(desired,values,3);
            stats_pending|=!s_written || memcmp(values,s_values,3)!=0;
        }
        if(ready && stats_pending && send_frame(0x80,desired,3)) {
            s_written++;memcpy(s_values,desired,3);stats_pending=false;
        }
        bool standby=power_policy_standby();
        if(now>=next_power) {
            next_power=now+(standby?5000000:500000);
            if(board_power_read(&s_mv,&s_ma)==ESP_OK) {
                uint8_t pct=board_battery_percent();
                bool chg=board_battery_charging();
                battery_led_sample(true,s_mv,s_ma,pct,chg);
                ble_keys_notify_battery(pct);
                uint8_t p[]={(uint8_t)s_mv,(uint8_t)(s_mv>>8),(uint8_t)((uint16_t)s_ma),(uint8_t)((uint16_t)s_ma>>8)};
                if(ready && send_frame(0x82,p,4)) s_power_written++;
            } else { s_power_errors++;battery_led_sample(false,0,0,0,false); }
        }
        if(ready && now>=next_audio) {
            next_audio=now+1000000;uint8_t sound=user_controls_sound_on();send_frame(0x84,&sound,1);
        }
        if(ready && now>=next_fw) {
            if(send_keyboard_fw_info()) next_fw=now+3000000;
            else next_fw=now+1000000;
        }
        injection_t item;
        if(sizeof(buffer)-used>=54 && xQueueReceive(s_inject,&item,0)==pdTRUE) {
            memcpy(buffer+used,item.bytes,item.size);used+=item.size;
        }
        int n=0;
        if(ready)n=uart_read_bytes(UART_NUM_1,buffer+used,sizeof(buffer)-used,pdMS_TO_TICKS(15));
        else { uart_flush_input(UART_NUM_1);vTaskDelay(pdMS_TO_TICKS(standby?200:20)); }
        if(n>0) used+=n;
        while(used>=6) {
            size_t total=6+buffer[4];
            bool header=buffer[0]==0x4c && buffer[1]==0x58 && buffer[2]==1 && buffer[4]<=48;
            if(header && used<total) break;
            size_t consumed=1;
            if(header && crc8(buffer+2,total-3)==buffer[total-1]) {
                s_received++;consumed=total;
                if(buffer[3]==0x13 && buffer[4]>=2) {
                    s_knob_direct_rx_ok=(buffer[6] & 0x80u)!=0;
                    s_knob_rf_rx_ok=(buffer[6] & 0x40u)!=0;
                }
                if(buffer[3]==0x40 && buffer[4]==12 && buffer[5]==0xE0) {
                    knob_rf_on_beacon(buffer+5,buffer[4]);
                    s_applied++;
                } else {
                    esp_err_t result=s_handler?s_handler(buffer[3],buffer+5,buffer[4]):ESP_ERR_NOT_SUPPORTED;
                    if(result==ESP_OK) s_applied++;else s_rejected++;
                    if(buffer[3]!=0x13 || result!=ESP_OK)
                        printf("LX_KNOB rx_type=%u length=%u result=%s\n",buffer[3],buffer[4],esp_err_to_name(result));
                }
            } else s_bad++;
            memmove(buffer,buffer+consumed,used-consumed);used-=consumed;
        }
    }
}
esp_err_t knob_link_start(void)
{
    s_stats_queue=xQueueCreate(1,3);if(!s_stats_queue) return ESP_ERR_NO_MEM;
    s_preview_queue=xQueueCreate(1,1);if(!s_preview_queue) return ESP_ERR_NO_MEM;
    s_motor_queue=xQueueCreate(8,sizeof(motor_cmd_t));if(!s_motor_queue) return ESP_ERR_NO_MEM;
    s_cfg_queue=xQueueCreate(1,sizeof(custom_cfg_msg_t));if(!s_cfg_queue) return ESP_ERR_NO_MEM;
    s_inject=xQueueCreate(4,sizeof(injection_t));if(!s_inject) return ESP_ERR_NO_MEM;
    return xTaskCreatePinnedToCoreWithCaps(knob_task,"knob_link",4608,NULL,5,NULL,0,
        MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
}
void knob_link_stats(void)
{
    printf("LX_KNOB written=%lu rf_written=%lu direct_rx=%u rf_rx=%u received=%lu bad_bytes=%lu cpu=%u gpu=%u ram=%u display=not_observed\n",
        (unsigned long)s_written,(unsigned long)s_rf_written,s_knob_direct_rx_ok?1:0,s_knob_rf_rx_ok?1:0,(unsigned long)s_received,(unsigned long)s_bad,s_values[0],s_values[1],s_values[2]);
    printf("LX_KNOB_CONTROL accepted=%lu rejected=%lu power_written=%lu power_errors=%lu bus_mv=%u raw_ma=%d\n",
        (unsigned long)s_applied,(unsigned long)s_rejected,(unsigned long)s_power_written,(unsigned long)s_power_errors,s_mv,s_ma);
    printf("LX_KNOB_PREVIEW sent=%u written=%lu\n",s_preview_sent,(unsigned long)s_preview_written);
    printf("LX_KNOB_POWER on=%u gpio39=%d changes=%lu errors=%lu physical=not_measured\n",
        board_knob_powered(),board_knob_power_level(),(unsigned long)s_power_changes,(unsigned long)s_switch_errors);
}
