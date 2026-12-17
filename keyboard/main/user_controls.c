#include <stdio.h>
#include <string.h>
#include "user_controls.h"
#include "board.h"
#include "voice_capture.h"
#include "link_control.h"
#include "power_policy.h"
#include "battery_led.h"
#include "activation_ui.h"
#include "keypad_link.h"
#include "touch_bar.h"
#include "nvs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"

typedef struct { uint8_t mode,h,s,v,mute; } preferences_t;
typedef struct { uint8_t type,p[4]; } command_t;
static preferences_t s_p={.s=255,.mute=1};
static QueueHandle_t s_commands;
static SemaphoreHandle_t s_lock;
static TaskHandle_t s_controls_task;
static uint8_t s_speed=60;
static uint32_t s_applied,s_saved,s_errors;
static int64_t s_last_audio;
/* 上次已同步给磁吸小键盘的灯效状态（来自清秋）。 */
static struct { uint8_t mode,h,s,v,speed; bool valid; } s_keypad_synced;
bool user_controls_sound_on(void) { return !s_p.mute; }
void user_controls_wake(void) { if(s_controls_task) xTaskNotifyGive(s_controls_task); }
esp_err_t user_controls_command(uint8_t type,const uint8_t *p,size_t n)
{
    if(power_policy_shutting_down()) return ESP_ERR_INVALID_STATE;
    if(!((type==0x20 && n==4 && (p[0]==4 || p[0]==9)) ||
         (type==0x21 && n==3 && (p[0]==5 || p[0]==6)) ||
         (type==0x30 && n==3 && (p[0]==7 || p[0]==8)))) return ESP_ERR_INVALID_ARG;
    command_t command={.type=type};memcpy(command.p,p,n);
    if(xQueueSend(s_commands,&command,0)!=pdTRUE) return ESP_ERR_TIMEOUT;
    if(s_controls_task) xTaskNotifyGive(s_controls_task);
    return ESP_OK;
}
static esp_err_t save(const preferences_t *prefs,uint8_t speed)
{
    nvs_handle_t h;esp_err_t result=nvs_open("lx_ui",NVS_READWRITE,&h);
    if(result==ESP_OK) {
        result=nvs_set_blob(h,"prefs",prefs,sizeof(*prefs));
        if(result==ESP_OK) result=nvs_set_u8(h,"led_speed",speed);
        if(result==ESP_OK) result=nvs_commit(h);
        nvs_close(h);
    }
    if(result==ESP_OK) s_saved++;else s_errors++;
    return result;
}
esp_err_t user_controls_lighting_get(user_lighting_t *out)
{
    if(!out || !s_lock || xSemaphoreTake(s_lock,pdMS_TO_TICKS(1000))!=pdTRUE)return ESP_ERR_INVALID_STATE;
    *out=(user_lighting_t){s_p.mode,s_p.h,s_p.s,s_p.v,s_speed};
    xSemaphoreGive(s_lock);return ESP_OK;
}
esp_err_t user_controls_lighting_set(const user_lighting_t *value)
{
    if(!value || value->mode>14 || value->speed<1 || value->speed>100)return ESP_ERR_INVALID_ARG;
    if(power_policy_shutting_down() || !s_lock || xSemaphoreTake(s_lock,pdMS_TO_TICKS(1000))!=pdTRUE)return ESP_ERR_INVALID_STATE;
    preferences_t next=s_p;
    next.mode=value->mode;next.h=value->h;next.s=value->s;next.v=value->v;
    esp_err_t rc=ESP_OK;
    if(memcmp(&next,&s_p,sizeof(next)) || s_speed!=value->speed) {
        rc=save(&next,value->speed);
        if(rc==ESP_OK) { s_p=next;s_speed=value->speed;s_applied++; }
    }
    xSemaphoreGive(s_lock);
    if(rc==ESP_OK) {
        power_policy_activity();
        if(s_controls_task) xTaskNotifyGive(s_controls_task);
    }
    return rc;
}
static void rgb(unsigned h,unsigned s,unsigned v,uint8_t out[3])
{
    unsigned sector=h*6/256,f=h*6%256;
    unsigned a=v*(255-s)/255,b=v*(255-s*f/255)/255,c=v*(255-s*(255-f)/255)/255;
    const uint8_t colors[6][3]={{v,c,a},{b,v,a},{a,v,c},{a,b,v},{c,a,v},{v,a,b}};
    memcpy(out,colors[sector],3);
}
#define FLOW_BAND 16
static uint8_t s_flow[BOARD_LED_COUNT][3];
static int64_t s_flow_at;
#define RIPPLE_MAX 6
#define RIPPLE_TOP 128          /* 峰值 255/255 */
#define RIPPLE_LIFE_US 450000LL
#define RIPPLE_WIDTH 12         /* 光斑半径（颗），二次衰减 */
typedef struct { unsigned center;int64_t start;unsigned amp; } ripple_t;
static ripple_t s_ripples[RIPPLE_MAX];
static unsigned s_ripple_next;
static unsigned s_ripple_seed=0x1234567u;
static unsigned s_level_avg;
static int64_t s_beat_at;
static void ripple_spawn(unsigned level,unsigned base,int64_t now)
{
    s_ripple_seed=s_ripple_seed*1664525u+1013904223u;
    ripple_t *r=&s_ripples[s_ripple_next];
    r->center=(s_ripple_seed>>8)%BOARD_LED_COUNT;
    r->start=now;
    r->amp=(RIPPLE_TOP-base)*level/255;
    s_ripple_next=(s_ripple_next+1)%RIPPLE_MAX;
}
/* B 方案：鼓点从随机位置向外推开一圈亮环，环外回到 50 的底亮。 */
static void ripple_pixels(unsigned h,unsigned s,unsigned level,unsigned base,int64_t now,int rainbow,unsigned shift)
{
    if(base>RIPPLE_TOP) base=RIPPLE_TOP;
    s_level_avg=(s_level_avg*7+level)/8;
    if(level>40 && level*10>s_level_avg*12 && now-s_beat_at>80000) {
        s_beat_at=now;
        ripple_spawn(level,base,now);
    }
    unsigned hue_shift=link_control_ripple_hue_shift();
    unsigned shifted=((h*360/256+hue_shift)%360)*256/360;
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
        unsigned value=base,added=0;
        for(unsigned k=0;k<RIPPLE_MAX;k++) {
            ripple_t *r=&s_ripples[k];
            if(!r->amp) continue;
            int64_t age=now-r->start;
            if(age<0 || age>=RIPPLE_LIFE_US) { r->amp=0;continue; }
            unsigned dist=i>r->center?i-r->center:r->center-i;
            if(dist>=RIPPLE_WIDTH) continue;
            unsigned fall=RIPPLE_WIDTH-dist;
            uint64_t add=(uint64_t)r->amp*fall*fall/(RIPPLE_WIDTH*RIPPLE_WIDTH);
            add=add*(RIPPLE_LIFE_US-age)/RIPPLE_LIFE_US;
            value+= (unsigned)add;added+= (unsigned)add;
        }
        if(value>RIPPLE_TOP) value=RIPPLE_TOP;
        if(rainbow) {
            /* 色相沿灯带铺满一圈，再按时间整体流动；涟漪调制亮度与偏移色相。 */
            unsigned hue=(h*360/256+(unsigned)i*360/BOARD_LED_COUNT+shift+hue_shift)%360;
            rgb((hue*256/360)&255,255,value,s_flow[i]);
        } else rgb(added>16?shifted:h,s,value,s_flow[i]);
    }
}

/* 彩虹渐变：色相在 96 颗灯上铺满一整圈（24 段色轮，每段 15°），
 * 三种过渡共用同一底色，只是逐像素的色相偏移不同。 */
static void hue_color(unsigned hue,unsigned value,uint8_t out[3])
{
    rgb((hue*256/360)&255,255,value,out);
}
static unsigned base_hue(const preferences_t *p,unsigned i)
{
    return ((unsigned)p->h*360/256+(unsigned)i*360/BOARD_LED_COUNT)%360;
}
/* 模式 6/7：整条渐变按 shift 平移，shift 跨 360° 时首尾同色，看不出接缝。 */
static void rainbow_flow(const preferences_t *p,unsigned value,unsigned shift)
{
    for(unsigned i=0;i<BOARD_LED_COUNT;i++)
        hue_color((base_hue(p,i)+shift)%360,value,s_flow[i]);
}
/* 模式 8：每次整体前进 15°，用一个从左向右的过渡带把新旧色刷过去。 */
static void rainbow_wipe(const preferences_t *p,unsigned value,unsigned long step,unsigned front)
{
    unsigned base_add=(unsigned)((step*15)%360);
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
        unsigned t=front>i?(front-i):0;
        if(t>FLOW_BAND)t=FLOW_BAND;
        hue_color((base_hue(p,i)+base_add+t*15/FLOW_BAND)%360,value,s_flow[i]);
    }
}

/* 灯珠序号 -> 键位坐标（半键单位）。80-95 为电源显示区，坐标置远不参与灯效。 */
static const int8_t s_key_xy[BOARD_LED_COUNT][2] = {
    {0,0}, {4,0}, {6,0}, {8,0}, {10,0}, {13,0}, {15,0}, {17,0},
    {19,0}, {22,0}, {24,0}, {26,0}, {28,0}, {27,2}, {24,2}, {22,2},
    {20,2}, {18,2}, {16,2}, {14,2}, {12,2}, {10,2}, {8,2}, {6,2},
    {4,2}, {2,2}, {0,2}, {0,4}, {3,4}, {5,4}, {7,4}, {9,4},
    {11,4}, {13,4}, {15,4}, {17,4}, {19,4}, {21,4}, {23,4}, {25,4},
    {27,4}, {26,6}, {23,6}, {21,6}, {19,6}, {17,6}, {15,6}, {13,6},
    {11,6}, {9,6}, {7,6}, {5,6}, {3,6}, {0,6}, {0,8}, {3,8},
    {5,8}, {7,8}, {9,8}, {11,8}, {13,8}, {15,8}, {17,8}, {19,8},
    {21,8}, {24,8}, {21,10}, {24,10}, {17,10}, {20,10}, {11,10}, {4,10},
    {2,10}, {0,10}, {27,6}, {29,6}, {27,8}, {25,8}, {27,10}, {29,10},
    {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40},
    {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40}, {40,40},
};
/* 区域涟漪的色相偏移由上位机下拉框给定，默认 30°，让光斑和底色区分开。 */
static int8_t s_ripple_xy[RIPPLE_MAX][2];

static void ripple2d_spawn(unsigned level,unsigned base,int64_t now)
{
    s_ripple_seed=s_ripple_seed*1664525u+1013904223u;
    unsigned k=s_ripple_next;
    unsigned idx=(s_ripple_seed>>8)%80;
    s_ripples[k].center=idx;
    s_ripples[k].start=now;
    s_ripples[k].amp=(RIPPLE_TOP-base)*level/255;
    s_ripple_xy[k][0]=s_key_xy[idx][0];
    s_ripple_xy[k][1]=s_key_xy[idx][1];
    s_ripple_next=(s_ripple_next+1)%RIPPLE_MAX;
}

/* 区域涟漪：鼓点在随机键位炸开，按物理距离衰减，不沿灯带顺序。 */
static void ripple2d_pixels(unsigned h,unsigned s,unsigned level,unsigned base,int64_t now)
{
    if(base>RIPPLE_TOP) base=RIPPLE_TOP;
    unsigned radius=link_control_ripple_radius();
    unsigned r2=radius*radius;
    unsigned shifted=((h*360/256+link_control_ripple_hue_shift())%360)*256/360;
    s_level_avg=(s_level_avg*7+level)/8;
    if(level>40 && level*10>s_level_avg*12 && now-s_beat_at>80000) {
        s_beat_at=now;
        ripple2d_spawn(level,base,now);
    }
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
        unsigned value=base,added=0;
        if(i<80) {
            for(unsigned k=0;k<RIPPLE_MAX;k++) {
                ripple_t *r=&s_ripples[k];
                if(!r->amp) continue;
                int64_t age=now-r->start;
                if(age<0 || age>=RIPPLE_LIFE_US) { r->amp=0;continue; }
                long dx=(long)s_key_xy[i][0]-s_ripple_xy[k][0];
                long dy=(long)s_key_xy[i][1]-s_ripple_xy[k][1];
                long d2=dx*dx+dy*dy;
                if(d2>=(long)r2) continue;
                uint64_t add=(uint64_t)r->amp*(r2-d2)/r2;
                add=add*(RIPPLE_LIFE_US-age)/RIPPLE_LIFE_US;
                value+= (unsigned)add;added+= (unsigned)add;
            }
            if(value>RIPPLE_TOP) value=RIPPLE_TOP;
        }
        rgb(added>16?shifted:h,s,value,s_flow[i]);
    }
}


/* 8 段频谱（来自清秋）：横向按物理底行键位锚点归段，支持方向翻转，纵向以底边为基底向上生长。 */
static void spectrum_pixels(unsigned h,unsigned s,unsigned base,unsigned top,int flip)
{
    unsigned shifted=((h*360/256+link_control_ripple_hue_shift())%360)*256/360;
    for(unsigned i=0;i<BOARD_LED_COUNT;i++) {
        unsigned value=base,hue=h;
        if(i<80) {
            int x=s_key_xy[i][0],y=s_key_xy[i][1];
            static const int8_t anchors[8]={0,2,4,11,17,20,21,24};
            unsigned band=0;int best=999;
            for(unsigned k=0;k<8;k++) {
                int ax=anchors[k];int d=x>ax?x-ax:ax-x;
                if(d<best) { best=d;band=k; }
            }
            if(link_control_spectrum_dir()) band=7-band;
            unsigned level=link_control_band(band);
            /* y 从 0（顶排）到 10（底排）；电平越高，亮到的行越高。 */
            unsigned rows=level*11/255;
            bool lit=(unsigned)y>=11-rows && rows>0;
            if(flip) {
                if(lit && level>64) hue=shifted;
                value=base+(lit?level*(top-base)/255:0);
            } else {
                if(lit) hue=shifted;
                value=lit?level*top/255:0;
            }
            if(value>RIPPLE_TOP) value=RIPPLE_TOP;
        }
        rgb(hue,s,value,s_flow[i]);
    }
}

/* 磁吸小键盘吸附瞬间：沿主键区横向扫过一道 450ms 电磁吸附光波。 */
static void magnetic_snap_wave_pixels(unsigned base_h,unsigned base_s,unsigned base_val,int64_t age_us)
{
    const int64_t duration_us = 450000LL;
    /* 波前从右侧边缘 x=31 向左推进至 x=-3 */
    int front_x = 31 - (int)(age_us * 34LL / duration_us);
    unsigned wave_h = (base_h + 96) & 0xFF; /* 互补青/紫高光色相 */
    for (unsigned i = 0; i < BOARD_LED_COUNT; i++) {
        unsigned val = base_val / 3;
        unsigned hue = base_h;
        unsigned sat = base_s;
        if (i < 80) {
            int dx = s_key_xy[i][0] - front_x;
            if (dx < 0) dx = -dx;
            if (dx <= 6) {
                unsigned boost = (unsigned)((7 - dx) * RIPPLE_TOP / 7);
                if (val + boost > RIPPLE_TOP) val = RIPPLE_TOP;
                else val += boost;
                hue = dx <= 2 ? wave_h : ((base_h + wave_h) / 2);
                sat = dx <= 1 ? 180 : 255;
            }
        }
        rgb(hue, sat, val, s_flow[i]);
    }
}

static void controls_task(void *arg)
{
    (void)arg;int64_t dirty=0;uint8_t previous[3]={255,255,255};
    bool dark=false,standby=false,standby_lights_cut=false,off=false;
    uint32_t activation_rev=0;
    uint32_t touch_rev=0;
    uint32_t snap_epoch=keypad_link_attach_epoch();
    int64_t snap_wave_start=0;
    while(1) {
        command_t command;int64_t now=esp_timer_get_time();
        xSemaphoreTake(s_lock,portMAX_DELAY);
        while(xQueueReceive(s_commands,&command,0)==pdTRUE) {
            power_policy_activity();
            preferences_t before=s_p;
            if(command.type==0x20) { s_p.mode=0;s_p.h=command.p[1];s_p.s=command.p[2];s_p.v=command.p[3]; }
            else if(command.type==0x21) s_p.mode=command.p[0]==5?1:2;
            else { s_p.mute=command.p[0]==7;if(!power_policy_standby()) voice_audio_enable(!s_p.mute); }
            s_applied++;
            if(memcmp(&before,&s_p,sizeof(s_p))) dirty=now+500000;
            if(command.p[0]==9 && dirty) dirty=now;
        }
        if(dirty && now>=dirty) { save(&s_p,s_speed);dirty=0; }
        preferences_t p=s_p;uint8_t speed=s_speed;
        xSemaphoreGive(s_lock);
        /* 灯效参数变化时同步给磁吸小键盘（I2C 主→从，来自清秋）。 */
        if (!s_keypad_synced.valid || s_keypad_synced.mode != p.mode ||
            s_keypad_synced.h != p.h || s_keypad_synced.s != p.s ||
            s_keypad_synced.v != p.v || s_keypad_synced.speed != speed) {
            s_keypad_synced.mode = p.mode;
            s_keypad_synced.h = p.h;
            s_keypad_synced.s = p.s;
            s_keypad_synced.v = p.v;
            s_keypad_synced.speed = speed;
            s_keypad_synced.valid = true;
            keypad_link_sync_lighting(p.mode, p.h, p.s, p.v, speed);
        }
        power_policy_tick();
        uint32_t next_activation_rev=activation_ui_revision();
        uint32_t next_touch_rev=touch_bar_revision();
        bool next_standby=power_policy_standby();
        bool next_dark=power_policy_dark();
        if(next_standby!=standby) {
            standby=next_standby;
            keypad_link_set_standby(standby);
            if(standby) {
                standby_lights_cut=false;
                voice_audio_enable(false);
            } else {
                voice_audio_enable(!p.mute);
            }
        }
        uint8_t peak[3];rgb(p.h,p.s,p.v*128/255,peak);
        /* Rainbow can reach a two-channel peak regardless of its starting hue. */
        if(p.mode==4) { peak[0]=p.v*128/255;peak[1]=peak[0];peak[2]=peak[0]*(255-p.s)/255; }
        uint32_t setting=((uint32_t)p.mode<<24)|((uint32_t)p.h<<16)|((uint32_t)p.s<<8)|p.v;
        battery_led_tick(!next_dark && !power_policy_shutting_down(),setting,(unsigned)peak[0]+peak[1]+peak[2]);
        battery_led_display_save();
        battery_led_palette_save();
        board_side_led_tick();
        if(power_policy_shutting_down()) {
            if(!off) { if(board_lights_off()==ESP_OK)off=true;else s_errors++; }
            vTaskDelay(pdMS_TO_TICKS(20));continue;
        }
        if(next_standby) {
            /* 伪关机深度待机：拉高 GPIO5 彻底切断 96 颗 WS2812 灯带 5V 供电（消除 ~80mA 静态电流），
             * 并以长周期阻塞等待按键唤醒通知（按键触发时 <0.1ms 立即唤醒恢复灯光）。 */
            if(!standby_lights_cut) {
                if(board_lights_off()==ESP_OK) { standby_lights_cut=true;dark=true; }
                else s_errors++;
            }
            ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(dirty?40:250));
            continue;
        }
        if(standby_lights_cut) {
            standby_lights_cut=false;
            dark=false;
            memset(previous,255,sizeof(previous));
            s_last_audio=0;
        }
        if(next_dark) {
            if(!dark || battery_led_refresh_needed() || now-s_last_audio>=500000) {
                if(board_led_rgb(0,0,0,p.v*128/255)==ESP_OK)dark=true;else s_errors++;
                s_last_audio=now;
            }
            ulTaskNotifyTake(pdTRUE,pdMS_TO_TICKS(dirty?20:60));continue;
        }
        if(dark) { memset(previous,255,sizeof(previous));s_last_audio=0;dark=false; }
        uint32_t cur_snap_epoch=keypad_link_attach_epoch();
        if(cur_snap_epoch!=snap_epoch) {
            snap_epoch=cur_snap_epoch;
            snap_wave_start=now;
        }
        if(snap_wave_start && now>=snap_wave_start && now-snap_wave_start<450000LL) {
            unsigned wave_cap=p.v>48?(p.v*128/255):64;
            magnetic_snap_wave_pixels(p.h,p.s,p.v*128/255,now-snap_wave_start);
            if(board_led_pixels(s_flow,wave_cap)!=ESP_OK) s_errors++;
            memset(previous,255,sizeof(previous));
            s_flow_at=0;
            vTaskDelay(pdMS_TO_TICKS(20));
            continue;
        } else if(snap_wave_start) {
            snap_wave_start=0;
            memset(previous,255,sizeof(previous));
        }
        unsigned value=p.v*128/255,hue=p.h;
        unsigned period_ms=6000-speed*50;
        unsigned phase=(now/1000)%period_ms;
        if(p.mode==1) {
            unsigned factor=phase<period_ms/2?phase:period_ms-phase;
            value=value*factor/(period_ms/2);
        } else if(p.mode==2) {
            value=value*board_audio_level()/255;
        } else if(p.mode==3) {
            if(phase>=period_ms/2)value=0;
        } else if(p.mode==4) {
            hue=(p.h+phase*256/period_ms)%256;
        } else if(p.mode==5) {
            value=0;
        } else if(p.mode==9) {
            /* 电脑推送的音乐电平（0..255）。 */
            value=value*link_control_audio_level()/255;
        }
        uint8_t color[3];rgb(hue,p.s,value,color);
        /* Also restore the selected effect after a temporary LED diagnostic. */
        bool redraw=activation_rev!=next_activation_rev || touch_rev!=next_touch_rev || battery_led_refresh_needed() || memcmp(previous,color,3) || now-s_last_audio>=500000;
        if(p.mode>=6 && p.mode<=8) {
            /* 彩虹渐变逐像素刷新，按 25 fps 重绘，其余模式仍按颜色变化触发。 */
            if(redraw || now-s_flow_at>=40000) {
                unsigned long ms=(unsigned long)(now/1000);
                if(p.mode==6) rainbow_flow(&p,value,(unsigned)(ms%period_ms)*360/period_ms);
                else if(p.mode==7) rainbow_flow(&p,value,(unsigned)(ms%(period_ms*6))*360/(period_ms*6));
                else rainbow_wipe(&p,value,ms/period_ms,(unsigned)(ms%period_ms)*BOARD_LED_COUNT/period_ms);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) {
                    memcpy(previous,color,3);activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now;
                } else s_errors++;
                s_last_audio=now;
            }
        } else if(p.mode==10) {
            /* 音乐涟漪：底亮固定，鼓点随机位置向外扩散。 */
            if(redraw || now-s_flow_at>=40000) {
                ripple_pixels(p.h,p.s,link_control_audio_level(),link_control_ripple_base_pct()*RIPPLE_TOP/100,now,0,0);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) { activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now; }
                else s_errors++;
            }
        } else if(p.mode==11) {
            /* 彩虹涟漪：整条彩虹缓慢流动，鼓点再叠亮度。 */
            if(redraw || now-s_flow_at>=40000) {
                unsigned shift=(unsigned)((now/1000)%period_ms)*360/period_ms;
                ripple_pixels(p.h,p.s,link_control_audio_level(),link_control_ripple_base_pct()*RIPPLE_TOP/100,now,1,shift);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) { activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now; }
                else s_errors++;
            }
        } else if(p.mode==12) {
            /* 区域涟漪：按物理键位二维扩散。 */
            if(redraw || now-s_flow_at>=40000) {
                ripple2d_pixels(p.h,p.s,link_control_audio_level(),link_control_ripple_base_pct()*RIPPLE_TOP/100,now);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) { activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now; }
                else s_errors++;
            }
        } else if(p.mode==13) {
            /* 频谱·渐进：整条不亮，按段一个个亮起。 */
            if(redraw || now-s_flow_at>=40000) {
                spectrum_pixels(p.h,p.s,0,RIPPLE_TOP,0);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) { activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now; }
                else s_errors++;
            }
        } else if(p.mode==14) {
            /* 频谱·翻转：底亮常驻，激活段颜色翻转。 */
            if(redraw || now-s_flow_at>=40000) {
                spectrum_pixels(p.h,p.s,link_control_ripple_base_pct()*RIPPLE_TOP/100,RIPPLE_TOP,1);
                if(board_led_pixels(s_flow,p.v*128/255)==ESP_OK) { activation_rev=next_activation_rev;touch_rev=next_touch_rev;s_flow_at=now; }
                else s_errors++;
            }
        } else if(redraw) {
            if(board_led_rgb(color[0],color[1],color[2],p.v*128/255)==ESP_OK) { memcpy(previous,color,3);activation_rev=next_activation_rev;touch_rev=next_touch_rev; }
            else s_errors++;
            s_last_audio=now;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}
esp_err_t user_controls_start(void)
{
    nvs_handle_t h;
    if(nvs_open("lx_ui",NVS_READONLY,&h)==ESP_OK) {
        preferences_t p;size_t n=sizeof(p);
        if(nvs_get_blob(h,"prefs",&p,&n)==ESP_OK && n==sizeof(p) && p.mode<=15 && p.mute<=1) { s_p=p;if(s_p.mode>14) s_p.mode=12; }
        uint8_t speed=60;
        if(nvs_get_u8(h,"led_speed",&speed)==ESP_OK && speed>=1 && speed<=100)s_speed=speed;
        nvs_close(h);
    }
    voice_audio_enable(!s_p.mute);
    s_lock=xSemaphoreCreateMutex();if(!s_lock)return ESP_ERR_NO_MEM;
    s_commands=xQueueCreate(8,sizeof(command_t));if(!s_commands) return ESP_ERR_NO_MEM;
    if(xTaskCreatePinnedToCore(controls_task,"user_controls",3072,NULL,2,&s_controls_task,0)!=pdPASS)
        return ESP_ERR_NO_MEM;
    power_policy_set_wake_task(s_controls_task);
    return ESP_OK;
}
void user_controls_stats(void)
{
    printf("LX_CONTROLS mode=%u hsv=%u,%u,%u sound=%u applied=%lu saved=%lu errors=%lu\n",
        s_p.mode,s_p.h,s_p.s,s_p.v,!s_p.mute,(unsigned long)s_applied,(unsigned long)s_saved,(unsigned long)s_errors);
}
