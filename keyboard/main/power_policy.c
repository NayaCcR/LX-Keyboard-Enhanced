#include <stdio.h>
#include <stdatomic.h>
#include "power_policy.h"
#include "voice_capture.h"
#include "network_link.h"
#include "ble_keys.h"
#include "esp_timer.h"
#include "nvs.h"
#include "bringup_usb.h"
#include "battery_led.h"
#include "link_control.h"
#include "freertos/FreeRTOS.h"

/* 默认 3 分钟熄灯、30 分钟自动关机；可在上位机修改，0 表示从不。 */
static uint32_t s_lights_off_s=180,s_shutdown_s=1800;
static uint8_t s_low_battery_percent;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static int64_t s_last,s_preview_until;
static bool s_mouse_held,s_committed,s_manual;
typedef struct {
    bool initialized,raw,stable,armed,fired;
    int64_t changed,pressed;
} button_t;
static button_t s_button;
static unsigned button_update(button_t *b,bool down,int64_t now)
{
    if(!b->initialized) { *b=(button_t){.initialized=true,.raw=down,.stable=down,.changed=now};return 0; }
    if(down!=b->raw) { b->raw=down;b->changed=now; }
    if(now-b->changed<50000) return 0;
    unsigned event=0;
    if(b->stable!=down) { b->stable=down;event=1;if(down && b->armed) b->pressed=now; }
    if(!down) { b->armed=true;b->fired=false;b->pressed=0; }
    if(down && b->armed && !b->fired && now-b->pressed>=2000000) { b->fired=true;event=2; }
    return event;
}
static atomic_bool s_dark;
static uint8_t s_mode;
static esp_err_t (*s_request)(void);
static int64_t s_next_request,s_next_wifi,s_next_ble;
static int s_wifi_ps=-1;
static unsigned state_at(int64_t idle,bool busy)
{
    if(busy) return 0;
    if(s_shutdown_s && idle>=(int64_t)s_shutdown_s*1000000) return 2;
    if(s_lights_off_s && idle>=(int64_t)s_lights_off_s*1000000) return 1;
    return 0;
}
static void settings_load(void)
{
    nvs_handle_t h;uint32_t value;
    if(nvs_open("lx_dev",NVS_READONLY,&h)!=ESP_OK) return;
    if(nvs_get_u32(h,"low_lights_s",&value)==ESP_OK && (value==0 || (value>=1 && value<=43200))) s_lights_off_s=value;
    if(nvs_get_u32(h,"low_off_s",&value)==ESP_OK && (value==0 || (value>=1 && value<=86400))) s_shutdown_s=value;
    uint8_t percent=0;
    if(nvs_get_u8(h,"low_batt_pct",&percent)==ESP_OK && percent<=100) s_low_battery_percent=percent;
    nvs_close(h);
    printf("LX_POWER_SETTINGS loaded lights_after_s=%u shutdown_after_s=%u low_percent=%u\n",
        (unsigned)s_lights_off_s,(unsigned)s_shutdown_s,(unsigned)s_low_battery_percent);
}
void power_policy_init(uint8_t mode,esp_err_t (*request)(void))
{ s_mode=mode;s_request=request;s_last=esp_timer_get_time();settings_load();
  battery_led_low_percent_set(s_low_battery_percent); }
static bool settings_valid(const power_settings_t *v)
{
    if(!v) return false;
    if(v->lights_off_s && (v->lights_off_s<1 || v->lights_off_s>43200)) return false;
    if(v->shutdown_s && (v->shutdown_s<1 || v->shutdown_s>86400)) return false;
    if(v->lights_off_s && v->shutdown_s && v->shutdown_s<v->lights_off_s) return false;
    if(v->low_battery_percent>100) return false;
    return true;
}
esp_err_t power_settings_get(power_settings_t *out)
{
    if(!out) return ESP_ERR_INVALID_ARG;
    out->lights_off_s=s_lights_off_s;out->shutdown_s=s_shutdown_s;
    out->low_battery_percent=s_low_battery_percent;return ESP_OK;
}
esp_err_t power_settings_set(const power_settings_t *value)
{
    if(!settings_valid(value)) return ESP_ERR_INVALID_ARG;
    if(power_policy_shutting_down()) return ESP_ERR_INVALID_STATE;
    if(value->lights_off_s==s_lights_off_s && value->shutdown_s==s_shutdown_s &&
       value->low_battery_percent==s_low_battery_percent) return ESP_OK;
    nvs_handle_t h;esp_err_t rc=nvs_open("lx_dev",NVS_READWRITE,&h);
    if(rc==ESP_OK) {
        rc=nvs_set_u32(h,"low_lights_s",value->lights_off_s);
        if(rc==ESP_OK) rc=nvs_set_u32(h,"low_off_s",value->shutdown_s);
        if(rc==ESP_OK) rc=nvs_set_u8(h,"low_batt_pct",value->low_battery_percent);
        if(rc==ESP_OK) rc=nvs_commit(h);
        nvs_close(h);
    }
    if(rc==ESP_OK) {
        s_lights_off_s=value->lights_off_s;s_shutdown_s=value->shutdown_s;
        s_low_battery_percent=value->low_battery_percent;
        battery_led_low_percent_set(s_low_battery_percent);
        power_policy_activity();
        printf("LX_POWER_SETTINGS saved lights_after_s=%u shutdown_after_s=%u low_percent=%u\n",
            (unsigned)s_lights_off_s,(unsigned)s_shutdown_s,(unsigned)s_low_battery_percent);
    }
    return rc;
}
void power_settings_receive(const lx_packet_t *packet)
{
    const uint8_t *p=packet->payload;uint8_t op=packet->length>=2?p[1]:255;
    power_settings_t value={s_lights_off_s,s_shutdown_s,s_low_battery_percent};
    esp_err_t rc=ESP_ERR_INVALID_ARG;
    if(packet->length>=2 && p[0]==1) {
        if(op==0 && packet->length==2) rc=ESP_OK;
        else if(op==1 && packet->length==11) {
            value.lights_off_s=(uint32_t)p[2]|((uint32_t)p[3]<<8)|((uint32_t)p[4]<<16)|((uint32_t)p[5]<<24);
            value.shutdown_s=(uint32_t)p[6]|((uint32_t)p[7]<<8)|((uint32_t)p[8]<<16)|((uint32_t)p[9]<<24);
            value.low_battery_percent=p[10];
            rc=power_settings_set(&value);
        }
    }
    if(rc!=ESP_OK) power_settings_get(&value);
    uint8_t reply[13]={1,op,(uint8_t)rc,(uint8_t)(rc>>8),
        (uint8_t)value.lights_off_s,(uint8_t)(value.lights_off_s>>8),(uint8_t)(value.lights_off_s>>16),(uint8_t)(value.lights_off_s>>24),
        (uint8_t)value.shutdown_s,(uint8_t)(value.shutdown_s>>8),(uint8_t)(value.shutdown_s>>16),(uint8_t)(value.shutdown_s>>24),
        value.low_battery_percent};
    bringup_usb_packet(LX_MSG_POWER_REPLY,packet->sequence,reply,sizeof(reply));
}
void power_policy_activity(void)
{
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) { s_last=esp_timer_get_time();s_preview_until=0; }
    portEXIT_CRITICAL(&s_lock);
}
void power_policy_mouse(bool held,bool moved)
{
    portENTER_CRITICAL(&s_lock);
    if(!s_committed && (held!=s_mouse_held || moved || held)) {
        s_last=esp_timer_get_time();s_preview_until=0;
    }
    s_mouse_held=held;portEXIT_CRITICAL(&s_lock);
}
void power_policy_button(bool down)
{
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    unsigned event=button_update(&s_button,down,now);
    if(!s_committed && event) { s_last=now;s_preview_until=0;if(event==2) s_manual=true; }
    portEXIT_CRITICAL(&s_lock);
}
bool power_policy_dark(void) { return atomic_load(&s_dark); }
bool power_policy_shutting_down(void)
{ portENTER_CRITICAL(&s_lock);bool value=s_committed;portEXIT_CRITICAL(&s_lock);return value; }
bool power_policy_commit_shutdown(void)
{
    bool busy=voice_busy();int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool commit=!s_committed && (s_manual || state_at(now-s_last,busy || s_mouse_held)==2);
    if(commit) s_committed=true;
    portEXIT_CRITICAL(&s_lock);return commit;
}
void power_policy_tick(void)
{
    int64_t now=esp_timer_get_time();bool busy=voice_busy();
    /* 电脑音乐有声音时视同持续活动：不熄灯、不自动关机；静音后恢复正常计时。 */
    bool music=link_control_audio_level()>10;
    portENTER_CRITICAL(&s_lock);
    busy|=s_mouse_held;
    if((busy || music) && !s_committed) { s_last=now;s_preview_until=0; }
    int64_t idle=now-s_last;
    bool preview=s_preview_until>now,committed=s_committed,manual=s_manual;
    portEXIT_CRITICAL(&s_lock);
    unsigned state=state_at(idle,busy);
    bool dark=committed || state>=1 || preview;
    if(atomic_exchange(&s_dark,dark)!=dark)
        printf("LX_POWER lights=%s idle_ms=%lld\n",dark?"off":"on",(long long)(idle/1000));
    if(committed) return;
    if(s_mode==1) ble_keys_sleep(!busy && idle>=2000000);
    if(s_mode==1 && now>=s_next_ble) { s_next_ble=now+5000000;ble_keys_power_tick(); }
    if((state==2 || manual) && now>=s_next_request && s_request) {
        s_next_request=now+1000000;
        printf("LX_POWER shutdown_request=%s\n",esp_err_to_name(s_request()));
    }
    /* Only a background router connection may sleep. HID Wi-Fi / ESP-NOW
     * remain awake; the receiver's shared network defaults are unchanged. */
    bool save=(s_mode==0 || s_mode==1) && !busy;
    if((s_wifi_ps!=(int)save || network_power_save_enabled()!=save) && (!save || now>=s_next_wifi)) {
        s_next_wifi=now+1000000;
        esp_err_t rc=network_power_save(save);
        if(rc==ESP_OK) { s_wifi_ps=save;printf("LX_POWER wifi_ps=%u\n",save); }
    }
}
void power_policy_lights_test(void)
{
    /* Ten-second light-only lease; never advances the real shutdown timer. */
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) s_preview_until=esp_timer_get_time()+10000000;
    portEXIT_CRITICAL(&s_lock);
}
void power_policy_stats(void)
{
    portENTER_CRITICAL(&s_lock);
    int64_t idle=esp_timer_get_time()-s_last;bool held=s_mouse_held,off=s_committed,armed=s_button.armed,down=s_button.stable,manual=s_manual;
    portEXIT_CRITICAL(&s_lock);
    printf("LX_POWER idle_ms=%lld lights_off=%u lights_after_s=%u shutdown_after_s=%u committed=%u mouse_held=%u voice_busy=%u wifi_ps=%d cpu_mhz=240\n",
        (long long)(idle/1000),power_policy_dark(),(unsigned)s_lights_off_s,(unsigned)s_shutdown_s,off,held,voice_busy(),s_wifi_ps);
    printf("LX_POWER_BUTTON source=scan raw_bit=69 active_low=1 armed=%u down=%u requested=%u hold_ms=2000\n",armed,down,manual);
}
unsigned power_policy_selftest(void)
{
    unsigned errors=0;
    int64_t dark=(int64_t)s_lights_off_s*1000000,off=(int64_t)s_shutdown_s*1000000;
    const int64_t ages[]={0,dark-1,dark,dark+1,off-1,off,off+1,48LL*3600*1000000};
    for(unsigned i=0;i<sizeof(ages)/sizeof(ages[0]);i++) {
        unsigned expected=s_shutdown_s && ages[i]>=off?2:(s_lights_off_s && ages[i]>=dark?1:0);
        if(state_at(ages[i],false)!=expected) errors++;
        if(state_at(ages[i],true)!=0) errors++;
    }
    button_t b={0};
    if(button_update(&b,true,0) || button_update(&b,true,10000000) || b.armed) errors++;
    button_update(&b,false,11000000);button_update(&b,false,11050000);
    if(!b.armed) errors++;
    button_update(&b,true,12000000);button_update(&b,true,12050000);
    if(button_update(&b,true,14049999)==2 || button_update(&b,true,14050000)!=2) errors++;
    if(button_update(&b,true,18000000)==2) errors++;
    /* A short press or contact bounce never completes a hold. */
    button_update(&b,false,19000000);button_update(&b,false,19050000);
    button_update(&b,true,20000000);button_update(&b,true,20050000);
    button_update(&b,false,21000000);button_update(&b,false,21050000);
    if(button_update(&b,false,23000000)==2) errors++;
    button_update(&b,true,24000000);button_update(&b,false,24020000);
    if(button_update(&b,false,27000000)==2) errors++;
    return errors;
}
