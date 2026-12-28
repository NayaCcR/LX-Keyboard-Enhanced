#include <stdio.h>
#include <stdatomic.h>
#include "power_policy.h"
#include "voice_capture.h"
#include "network_link.h"
#include "ble_keys.h"
#include "esp_pm.h"
#include "esp_timer.h"
#include "nvs.h"
#include "bringup_usb.h"
#include "battery_led.h"
#include "link_control.h"
#include "sdkconfig.h"
#include "freertos/FreeRTOS.h"

/* 默认三级节能阶梯：3 分钟熄灯 → 10 分钟伪关机深度待机 → 30 分钟自动真关机；
 * 可在上位机单独设为 0 关闭任意一级（例如关机=0 表示永远伪关机按任意键秒醒）。 */
static uint32_t s_lights_off_s=180,s_standby_s=600,s_shutdown_s=1800;
static uint8_t s_low_battery_percent;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static int64_t s_last,s_preview_until,s_standby_preview_until;
static bool s_mouse_held,s_committed,s_manual;
static TaskHandle_t s_wake_task;

enum {
    POWER_TIER_ACTIVE = 0,
    POWER_TIER_LIGHTS_OFF = 1,
    POWER_TIER_STANDBY = 2,
    POWER_TIER_SHUTDOWN = 3,
};

#ifdef CONFIG_PM_ENABLE
static esp_pm_lock_handle_t s_pm_cpu_lock;
static bool s_pm_ready;
static bool s_pm_cpu_held;
#endif
static atomic_uint s_cpu_mhz=240;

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
static atomic_bool s_standby;
static uint8_t s_mode;
static esp_err_t (*s_request)(void);
static int64_t s_next_request,s_next_wifi,s_next_ble;
static int s_wifi_ps=-1;
static int s_ble_standby=-1;
static bool s_logged_dark,s_logged_standby;

static unsigned state_at_for(uint32_t lights_s,uint32_t standby_s,uint32_t shutdown_s,int64_t idle,bool busy)
{
    if(busy) return POWER_TIER_ACTIVE;
    if(shutdown_s && idle>=(int64_t)shutdown_s*1000000LL) return POWER_TIER_SHUTDOWN;
    if(standby_s && idle>=(int64_t)standby_s*1000000LL) return POWER_TIER_STANDBY;
    if(lights_s && idle>=(int64_t)lights_s*1000000LL) return POWER_TIER_LIGHTS_OFF;
    return POWER_TIER_ACTIVE;
}

static unsigned state_at(int64_t idle,bool busy)
{
    return state_at_for(s_lights_off_s,s_standby_s,s_shutdown_s,idle,busy);
}

static uint32_t clamp_standby_for_legacy(uint32_t lights_s,uint32_t standby_s,uint32_t shutdown_s)
{
    if(!standby_s) return 0;
    if(lights_s && standby_s<lights_s) standby_s=lights_s;
    if(shutdown_s && standby_s>shutdown_s) standby_s=shutdown_s;
    return standby_s;
}

static void pm_init(void)
{
#ifdef CONFIG_PM_ENABLE
    /* Keep min_freq_mhz = 80 so Octal 80 MHz PSRAM instruction/rodata XIP and
     * APB peripherals remain clock-invariant while standby drops CPU 240 -> 80 MHz. */
    esp_pm_config_t cfg = {
        .max_freq_mhz = 240,
        .min_freq_mhz = 80,
        .light_sleep_enable = false,
    };
    esp_err_t rc = esp_pm_configure(&cfg);
    if (rc == ESP_OK &&
        esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "lx_active", &s_pm_cpu_lock) == ESP_OK) {
        s_pm_ready = true;
        if (esp_pm_lock_acquire(s_pm_cpu_lock) == ESP_OK) {
            s_pm_cpu_held = true;
            atomic_store(&s_cpu_mhz, 240);
        }
    } else {
        printf("LX_POWER pm_init=%s\n", esp_err_to_name(rc));
    }
#endif
}

/* Single owner: only called from power_policy_tick() on controls_task. */
static void pm_apply_standby(bool standby)
{
#ifdef CONFIG_PM_ENABLE
    if (!s_pm_ready || !s_pm_cpu_lock) return;
    bool want_max = !standby;
    if (want_max && !s_pm_cpu_held) {
        if (esp_pm_lock_acquire(s_pm_cpu_lock) == ESP_OK) {
            s_pm_cpu_held = true;
            atomic_store(&s_cpu_mhz, 240);
        }
    } else if (!want_max && s_pm_cpu_held) {
        if (esp_pm_lock_release(s_pm_cpu_lock) == ESP_OK) {
            s_pm_cpu_held = false;
            atomic_store(&s_cpu_mhz, 80);
        }
    }
#else
    (void)standby;
#endif
}

static void settings_load(void)
{
    nvs_handle_t h;uint32_t value;
    bool have_standby=false;
    if(nvs_open("lx_dev",NVS_READONLY,&h)!=ESP_OK) return;
    if(nvs_get_u32(h,"low_lights_s",&value)==ESP_OK && (value==0 || (value>=1 && value<=43200))) s_lights_off_s=value;
    if(nvs_get_u32(h,"low_stby_s",&value)==ESP_OK && (value==0 || (value>=1 && value<=86400))) {
        s_standby_s=value;
        have_standby=true;
    }
    if(nvs_get_u32(h,"low_off_s",&value)==ESP_OK && (value==0 || (value>=1 && value<=86400))) s_shutdown_s=value;
    uint8_t percent=0;
    if(nvs_get_u8(h,"low_batt_pct",&percent)==ESP_OK && percent<=100) s_low_battery_percent=percent;
    nvs_close(h);
    if(!have_standby || (s_lights_off_s && s_standby_s && s_standby_s<s_lights_off_s) ||
       (s_shutdown_s && s_standby_s && s_standby_s>s_shutdown_s)) {
        s_standby_s=clamp_standby_for_legacy(s_lights_off_s,s_standby_s,s_shutdown_s);
    }
    printf("LX_POWER_SETTINGS loaded lights_after_s=%u standby_after_s=%u shutdown_after_s=%u low_percent=%u\n",
        (unsigned)s_lights_off_s,(unsigned)s_standby_s,(unsigned)s_shutdown_s,(unsigned)s_low_battery_percent);
}

void power_policy_init(uint8_t mode,esp_err_t (*request)(void))
{
    s_mode=mode;s_request=request;s_last=esp_timer_get_time();
    pm_init();
    settings_load();
    battery_led_low_percent_set(s_low_battery_percent);
}

void power_policy_set_wake_task(TaskHandle_t task)
{
    portENTER_CRITICAL(&s_lock);
    s_wake_task=task;
    portEXIT_CRITICAL(&s_lock);
}

void power_policy_set_mode(uint8_t mode)
{
    portENTER_CRITICAL(&s_lock);
    s_mode=mode;
    s_wifi_ps=-1;
    s_ble_standby=-1;
    portEXIT_CRITICAL(&s_lock);
    power_policy_activity();
}

static bool settings_valid(const power_settings_t *v)
{
    if(!v) return false;
    if(v->lights_off_s && (v->lights_off_s<1 || v->lights_off_s>43200)) return false;
    if(v->standby_s && (v->standby_s<1 || v->standby_s>86400)) return false;
    if(v->shutdown_s && (v->shutdown_s<1 || v->shutdown_s>86400)) return false;
    if(v->lights_off_s && v->standby_s && v->standby_s<v->lights_off_s) return false;
    if(v->standby_s && v->shutdown_s && v->shutdown_s<v->standby_s) return false;
    if(v->lights_off_s && v->shutdown_s && v->shutdown_s<v->lights_off_s) return false;
    if(v->low_battery_percent>100) return false;
    return true;
}

esp_err_t power_settings_get(power_settings_t *out)
{
    if(!out) return ESP_ERR_INVALID_ARG;
    out->lights_off_s=s_lights_off_s;
    out->standby_s=s_standby_s;
    out->shutdown_s=s_shutdown_s;
    out->low_battery_percent=s_low_battery_percent;
    return ESP_OK;
}

esp_err_t power_settings_set(const power_settings_t *value)
{
    if(!settings_valid(value)) return ESP_ERR_INVALID_ARG;
    if(power_policy_shutting_down()) return ESP_ERR_INVALID_STATE;
    if(value->lights_off_s==s_lights_off_s && value->standby_s==s_standby_s &&
       value->shutdown_s==s_shutdown_s && value->low_battery_percent==s_low_battery_percent)
        return ESP_OK;
    nvs_handle_t h;esp_err_t rc=nvs_open("lx_dev",NVS_READWRITE,&h);
    if(rc==ESP_OK) {
        rc=nvs_set_u32(h,"low_lights_s",value->lights_off_s);
        if(rc==ESP_OK) rc=nvs_set_u32(h,"low_stby_s",value->standby_s);
        if(rc==ESP_OK) rc=nvs_set_u32(h,"low_off_s",value->shutdown_s);
        if(rc==ESP_OK) rc=nvs_set_u8(h,"low_batt_pct",value->low_battery_percent);
        if(rc==ESP_OK) rc=nvs_commit(h);
        nvs_close(h);
    }
    if(rc==ESP_OK) {
        s_lights_off_s=value->lights_off_s;
        s_standby_s=value->standby_s;
        s_shutdown_s=value->shutdown_s;
        s_low_battery_percent=value->low_battery_percent;
        battery_led_low_percent_set(s_low_battery_percent);
        power_policy_activity();
        printf("LX_POWER_SETTINGS saved lights_after_s=%u standby_after_s=%u shutdown_after_s=%u low_percent=%u\n",
            (unsigned)s_lights_off_s,(unsigned)s_standby_s,(unsigned)s_shutdown_s,(unsigned)s_low_battery_percent);
    }
    return rc;
}

void power_settings_receive(const lx_packet_t *packet)
{
    const uint8_t *p=packet->payload;
    uint8_t ver=packet->length>=1?p[0]:0;
    uint8_t op=packet->length>=2?p[1]:255;
    power_settings_t value={s_lights_off_s,s_standby_s,s_shutdown_s,s_low_battery_percent};
    esp_err_t rc=ESP_ERR_INVALID_ARG;

    if(packet->length>=2 && ver==1) {
        /* Legacy v1 format (13-byte reply) preserved for backward compatibility with pc_app/power.py. */
        if(op==0 && packet->length==2) rc=ESP_OK;
        else if(op==1 && packet->length==11) {
            value.lights_off_s=(uint32_t)p[2]|((uint32_t)p[3]<<8)|((uint32_t)p[4]<<16)|((uint32_t)p[5]<<24);
            value.shutdown_s=(uint32_t)p[6]|((uint32_t)p[7]<<8)|((uint32_t)p[8]<<16)|((uint32_t)p[9]<<24);
            value.low_battery_percent=p[10];
            value.standby_s=clamp_standby_for_legacy(value.lights_off_s,s_standby_s,value.shutdown_s);
            rc=power_settings_set(&value);
        }
        if(rc!=ESP_OK) power_settings_get(&value);
        uint8_t reply[13]={1,op,(uint8_t)rc,(uint8_t)(rc>>8),
            (uint8_t)value.lights_off_s,(uint8_t)(value.lights_off_s>>8),(uint8_t)(value.lights_off_s>>16),(uint8_t)(value.lights_off_s>>24),
            (uint8_t)value.shutdown_s,(uint8_t)(value.shutdown_s>>8),(uint8_t)(value.shutdown_s>>16),(uint8_t)(value.shutdown_s>>24),
            value.low_battery_percent};
        bringup_usb_packet(LX_MSG_POWER_REPLY,packet->sequence,reply,sizeof(reply));
        return;
    }

    if(packet->length>=2 && ver==2) {
        /* Extended v2 format (17-byte reply) adding pseudo-off deep standby timeout (standby_s). */
        if(op==0 && packet->length==2) rc=ESP_OK;
        else if(op==1 && packet->length==15) {
            value.lights_off_s=(uint32_t)p[2]|((uint32_t)p[3]<<8)|((uint32_t)p[4]<<16)|((uint32_t)p[5]<<24);
            value.standby_s=(uint32_t)p[6]|((uint32_t)p[7]<<8)|((uint32_t)p[8]<<16)|((uint32_t)p[9]<<24);
            value.shutdown_s=(uint32_t)p[10]|((uint32_t)p[11]<<8)|((uint32_t)p[12]<<16)|((uint32_t)p[13]<<24);
            value.low_battery_percent=p[14];
            rc=power_settings_set(&value);
        }
        if(rc!=ESP_OK) power_settings_get(&value);
        uint8_t reply[17]={2,op,(uint8_t)rc,(uint8_t)(rc>>8),
            (uint8_t)value.lights_off_s,(uint8_t)(value.lights_off_s>>8),(uint8_t)(value.lights_off_s>>16),(uint8_t)(value.lights_off_s>>24),
            (uint8_t)value.standby_s,(uint8_t)(value.standby_s>>8),(uint8_t)(value.standby_s>>16),(uint8_t)(value.standby_s>>24),
            (uint8_t)value.shutdown_s,(uint8_t)(value.shutdown_s>>8),(uint8_t)(value.shutdown_s>>16),(uint8_t)(value.shutdown_s>>24),
            value.low_battery_percent};
        bringup_usb_packet(LX_MSG_POWER_REPLY,packet->sequence,reply,sizeof(reply));
        return;
    }

    power_settings_get(&value);
    uint8_t reply[13]={1,op,(uint8_t)rc,(uint8_t)(rc>>8),
        (uint8_t)value.lights_off_s,(uint8_t)(value.lights_off_s>>8),(uint8_t)(value.lights_off_s>>16),(uint8_t)(value.lights_off_s>>24),
        (uint8_t)value.shutdown_s,(uint8_t)(value.shutdown_s>>8),(uint8_t)(value.shutdown_s>>16),(uint8_t)(value.shutdown_s>>24),
        value.low_battery_percent};
    bringup_usb_packet(LX_MSG_POWER_REPLY,packet->sequence,reply,sizeof(reply));
}

static void record_activity_and_wake(int64_t now)
{
    TaskHandle_t wake=NULL;
    bool was_sleeping=atomic_load(&s_standby) || atomic_load(&s_dark);
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) {
        s_last=now;
        s_preview_until=0;
        s_standby_preview_until=0;
        wake=s_wake_task;
    }
    portEXIT_CRITICAL(&s_lock);
    if(wake) {
        if(atomic_exchange(&s_standby,false)) was_sleeping=true;
        if(atomic_exchange(&s_dark,false)) was_sleeping=true;
        if(was_sleeping) xTaskNotifyGive(wake);
    }
}

void power_policy_activity(void)
{
    record_activity_and_wake(esp_timer_get_time());
}

void power_policy_mouse(bool held,bool moved)
{
    int64_t now=esp_timer_get_time();
    bool active=false;
    portENTER_CRITICAL(&s_lock);
    if(!s_committed && (held!=s_mouse_held || moved || held)) active=true;
    s_mouse_held=held;
    portEXIT_CRITICAL(&s_lock);
    if(active) record_activity_and_wake(now);
}

void power_policy_button(bool down)
{
    int64_t now=esp_timer_get_time();
    bool active=false;
    portENTER_CRITICAL(&s_lock);
    unsigned event=button_update(&s_button,down,now);
    if(!s_committed && event) {
        active=true;
        if(event==2) s_manual=true;
    }
    portEXIT_CRITICAL(&s_lock);
    if(active) record_activity_and_wake(now);
}

bool power_policy_dark(void) { return atomic_load(&s_dark); }
bool power_policy_standby(void) { return atomic_load(&s_standby); }
bool power_policy_shutting_down(void)
{ portENTER_CRITICAL(&s_lock);bool value=s_committed;portEXIT_CRITICAL(&s_lock);return value; }
bool power_policy_commit_shutdown(void)
{
    bool busy=voice_busy();int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    bool commit=!s_committed && (s_manual || state_at(now-s_last,busy || s_mouse_held)==POWER_TIER_SHUTDOWN);
    if(commit) s_committed=true;
    portEXIT_CRITICAL(&s_lock);return commit;
}
void power_policy_request_shutdown(void)
{
    esp_err_t (*req)(void)=NULL;
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) {
        s_manual=true;
        req=s_request;
    }
    portEXIT_CRITICAL(&s_lock);
    if(req) (void)req();
}
void power_policy_tick(void)
{
    int64_t now=esp_timer_get_time();bool busy=voice_busy();
    /* 电脑音乐有声音时视同持续活动：不熄灯、不伪关机、不自动关机；静音后恢复正常计时。 */
    bool music=link_control_audio_level()>10;
    portENTER_CRITICAL(&s_lock);
    busy|=s_mouse_held;
    if((busy || music) && !s_committed) {
        s_last=now;
        s_preview_until=0;
        s_standby_preview_until=0;
    }
    int64_t idle=now-s_last;
    bool preview=s_preview_until>now;
    bool standby_preview=s_standby_preview_until>now;
    bool committed=s_committed,manual=s_manual;
    portEXIT_CRITICAL(&s_lock);

    unsigned state=state_at(idle,busy);
    bool standby=!committed && !busy && (state==POWER_TIER_STANDBY || standby_preview);
    bool dark=committed || state>=POWER_TIER_LIGHTS_OFF || preview || standby;

    atomic_store(&s_dark,dark);
    atomic_store(&s_standby,standby);
    if(s_logged_dark!=dark) {
        s_logged_dark=dark;
        printf("LX_POWER lights=%s idle_ms=%lld\n",dark?"off":"on",(long long)(idle/1000));
    }
    if(s_logged_standby!=standby) {
        s_logged_standby=standby;
        printf("LX_POWER standby=%s idle_ms=%lld cpu_mhz=%u\n",
            standby?"enter":"wake",(long long)(idle/1000),standby?80u:240u);
    }

    pm_apply_standby(committed || standby);
    if(committed) return;

    if(s_mode==1) {
        if(s_ble_standby!=(int)standby) {
            s_ble_standby=(int)standby;
            ble_keys_standby(standby);
        }
        ble_keys_sleep(standby || (!busy && idle>=2000000));
        if(!standby && now>=s_next_ble) { s_next_ble=now+5000000;ble_keys_power_tick(); }
    }
    if((state==POWER_TIER_SHUTDOWN || manual) && now>=s_next_request && s_request) {
        s_next_request=now+1000000;
        printf("LX_POWER shutdown_request=%s\n",esp_err_to_name(s_request()));
    }
    /* Background router connections sleep whenever idle; Wi-Fi HID (mode 2) also
     * enables modem power-save during pseudo-off standby and restores full rate on wake. */
    bool save=((s_mode==0 || s_mode==1) && !busy) || (s_mode==2 && standby);
    if((s_wifi_ps!=(int)save || network_power_save_enabled()!=save) && (!save || now>=s_next_wifi)) {
        s_next_wifi=now+1000000;
        esp_err_t rc=network_power_save(save);
        if(rc==ESP_OK) { s_wifi_ps=save;printf("LX_POWER wifi_ps=%u\n",save); }
    }
}
void power_policy_lights_test(void)
{
    /* Ten-second light-only lease; never advances the real shutdown timer. */
    TaskHandle_t wake=NULL;
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) { s_preview_until=esp_timer_get_time()+10000000;wake=s_wake_task; }
    portEXIT_CRITICAL(&s_lock);
    if(wake) xTaskNotifyGive(wake);
}
void power_policy_standby_test(void)
{
    /* Fifteen-second pseudo-off deep standby lease; any key press wakes immediately. */
    TaskHandle_t wake=NULL;
    portENTER_CRITICAL(&s_lock);
    if(!s_committed) { s_standby_preview_until=esp_timer_get_time()+15000000;wake=s_wake_task; }
    portEXIT_CRITICAL(&s_lock);
    if(wake) xTaskNotifyGive(wake);
}
void power_policy_stats(void)
{
    portENTER_CRITICAL(&s_lock);
    int64_t idle=esp_timer_get_time()-s_last;bool held=s_mouse_held,off=s_committed,armed=s_button.armed,down=s_button.stable,manual=s_manual;
    portEXIT_CRITICAL(&s_lock);
    printf("LX_POWER idle_ms=%lld lights_off=%u standby=%u lights_after_s=%u standby_after_s=%u shutdown_after_s=%u committed=%u mouse_held=%u voice_busy=%u wifi_ps=%d cpu_mhz=%u\n",
        (long long)(idle/1000),power_policy_dark(),power_policy_standby(),
        (unsigned)s_lights_off_s,(unsigned)s_standby_s,(unsigned)s_shutdown_s,
        off,held,voice_busy(),s_wifi_ps,atomic_load(&s_cpu_mhz));
    printf("LX_POWER_BUTTON source=scan raw_bit=69 active_low=1 armed=%u down=%u requested=%u hold_ms=2000\n",armed,down,manual);
}
unsigned power_policy_selftest(void)
{
    unsigned errors=0;
    int64_t dark=(int64_t)s_lights_off_s*1000000LL;
    int64_t stby=(int64_t)s_standby_s*1000000LL;
    int64_t off=(int64_t)s_shutdown_s*1000000LL;
    const int64_t ages[]={0,dark>0?dark-1:0,dark,dark+1,stby>0?stby-1:0,stby,stby+1,off>0?off-1:0,off,off+1,48LL*3600*1000000LL};
    for(unsigned i=0;i<sizeof(ages)/sizeof(ages[0]);i++) {
        if(ages[i]<0) continue;
        unsigned expected = (s_shutdown_s && ages[i]>=off) ? POWER_TIER_SHUTDOWN
                          : (s_standby_s && ages[i]>=stby) ? POWER_TIER_STANDBY
                          : (s_lights_off_s && ages[i]>=dark) ? POWER_TIER_LIGHTS_OFF
                          : POWER_TIER_ACTIVE;
        if(state_at(ages[i],false)!=expected) errors++;
        if(state_at(ages[i],true)!=POWER_TIER_ACTIVE) errors++;
    }
    /* Verify pseudo-off-only profile (shutdown_s == 0 never triggers hard shutdown). */
    if(state_at_for(180,600,0,72LL*3600*1000000LL,false)!=POWER_TIER_STANDBY) errors++;
    if(state_at_for(0,600,1800,600LL*1000000LL,false)!=POWER_TIER_STANDBY) errors++;
    if(state_at_for(180,0,1800,900LL*1000000LL,false)!=POWER_TIER_LIGHTS_OFF) errors++;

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
