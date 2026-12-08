#include <stdio.h>
#include <string.h>
#include "battery_led.h"
#include "battery_policy.h"
#include "board.h"
#include "lx_protocol.h"
#include "nvs.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static battery_policy_t s_policy;
static struct {
    bool valid,frame_valid;
    uint16_t mv,frame_mv;
    int16_t raw_ma;
    int64_t sampled_us;
    unsigned samples,errors,renders,other_lit;
    unsigned frame_errors;
    uint32_t applied_generation;
    uint32_t display_serial,applied_display;
    uint32_t low_serial,applied_low;
    uint8_t low_percent;
    bool percent_blocked;
    uint16_t applied_load;
    bool frame_blocked,frame_idle;
    bool display,display_dirty;
    uint8_t level,brightness,percent,pixels[BATTERY_LED_COUNT][3];
    bool charging;
    esp_err_t output;
} s={.applied_generation=UINT32_MAX,.display_serial=1,.display=true};
static unsigned level(uint16_t mv)
{
    return (mv>=3600)+(mv>=3750)+(mv>=3900)+(mv>=4050);
}
/* 电量灯颜色（魔改移植自旧版 app_led.c）：绿/黄/红 + 充电闪烁。 */
#define BATTERY_LED_GREEN       0x002900
#define BATTERY_LED_YELLOW      0x292900
#define BATTERY_LED_BLUE        0x000029
#define BATTERY_LED_RED         0x290000
#define BATTERY_BLINK_PERIOD_MS 1500
/* 电量分档：>80 绿、(50,80] 黄、(20,50] 蓝、(10,20] 红、<=10 全灭。 */
static uint32_t battery_color(uint8_t percent)
{
    if(percent>80) return BATTERY_LED_GREEN;
    if(percent>50) return BATTERY_LED_YELLOW;
    if(percent>20) return BATTERY_LED_BLUE;
    if(percent>10) return BATTERY_LED_RED;
    return 0;
}
bool battery_led_protection_enabled(void)
{
    portENTER_CRITICAL(&s_lock);bool enabled=!s_policy.disabled;portEXIT_CRITICAL(&s_lock);return enabled;
}
void battery_led_protection_set(bool enabled)
{
    portENTER_CRITICAL(&s_lock);battery_policy_set_enabled(&s_policy,enabled);portEXIT_CRITICAL(&s_lock);
}
static bool display_store(bool enabled)
{
    nvs_handle_t h;
    if(nvs_open("lx_dev",NVS_READWRITE,&h)!=ESP_OK) return false;
    bool ok=nvs_set_u8(h,"batt_show",enabled?1:0)==ESP_OK && nvs_commit(h)==ESP_OK;
    nvs_close(h);return ok;
}
void battery_led_display_init(void)
{
    bool enabled=true;nvs_handle_t h;
    if(nvs_open("lx_dev",NVS_READONLY,&h)==ESP_OK) {
        uint8_t value=1;
        if(nvs_get_u8(h,"batt_show",&value)==ESP_OK && value<=1) enabled=value;
        nvs_close(h);
    }
    portENTER_CRITICAL(&s_lock);s.display=enabled;portEXIT_CRITICAL(&s_lock);
}
bool battery_led_display_enabled(void)
{
    portENTER_CRITICAL(&s_lock);bool enabled=s.display;portEXIT_CRITICAL(&s_lock);return enabled;
}
void battery_led_display_set(bool enabled)
{
    portENTER_CRITICAL(&s_lock);
    bool changed=s.display!=enabled;
    if(changed) { s.display=enabled;s.display_serial++;s.display_dirty=true; }
    portEXIT_CRITICAL(&s_lock);
}
void battery_led_display_toggle(void) { battery_led_display_set(!battery_led_display_enabled()); }
void battery_led_low_percent_set(uint8_t percent)
{
    portENTER_CRITICAL(&s_lock);
    s.low_percent=percent>100?100:percent;
    if(!s.low_percent) s.percent_blocked=false;
    portEXIT_CRITICAL(&s_lock);
}
uint8_t battery_led_low_percent(void)
{
    portENTER_CRITICAL(&s_lock);uint8_t percent=s.low_percent;portEXIT_CRITICAL(&s_lock);return percent;
}
bool battery_led_display_dirty(void)
{
    portENTER_CRITICAL(&s_lock);bool dirty=s.display_dirty;portEXIT_CRITICAL(&s_lock);return dirty;
}
void battery_led_display_save(void)
{
    portENTER_CRITICAL(&s_lock);
    bool dirty=s.display_dirty;bool enabled=s.display;s.display_dirty=false;
    portEXIT_CRITICAL(&s_lock);
    if(dirty && !display_store(enabled)) { portENTER_CRITICAL(&s_lock);s.display_dirty=true;portEXIT_CRITICAL(&s_lock); }
}
static void overlay(uint8_t pixels[BOARD_LED_COUNT][3],bool valid,uint8_t percent,bool charging,bool blocked)
{
    (void)charging; /* 充电中也不闪烁，颜色只跟电量档位走。 */
    if(blocked){memset(pixels,0,BOARD_LED_COUNT*3);return;}
    /* 10 颗电量灯，每颗代表 10%；<=10% 全灭；从 94 往 85 方向点亮。 */
    unsigned lit=valid?((unsigned)percent+5)/10:0;
    if(lit>BATTERY_LED_COUNT)lit=BATTERY_LED_COUNT;
    if(percent<=10)lit=0;
    uint32_t c=battery_color(percent);
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++){
        uint32_t value=i<lit?c:0;
        uint8_t *p=pixels[BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-i];
        p[0]=(value>>16)&0xFF;p[1]=(value>>8)&0xFF;p[2]=value&0xFF;
    }
}
void battery_led_sample(bool valid,uint16_t mv,int16_t raw_ma,uint8_t percent,bool charging)
{
    portENTER_CRITICAL(&s_lock);
    s.valid=valid;s.mv=mv;s.sampled_us=esp_timer_get_time();s.samples++;
    s.raw_ma=raw_ma;s.percent=percent;s.charging=charging;
    if(!valid) s.errors++;
    portEXIT_CRITICAL(&s_lock);
}
void battery_led_tick(bool awake,uint32_t setting,uint16_t peak_load)
{
    int64_t now=esp_timer_get_time();
    portENTER_CRITICAL(&s_lock);
    unsigned old=s_policy.state;
    battery_policy_step(&s_policy,(uint32_t)(now/1000),s.samples,
        s.valid && s.sampled_us && now-s.sampled_us<=1500000,s.mv,
        awake,setting,peak_load,s.applied_load,s.applied_generation);
    unsigned state=s_policy.state,gen=s_policy.generation,mv=s_policy.filtered,sag=s_policy.sag_mv;
    portEXIT_CRITICAL(&s_lock);
    if(old!=state)printf("LX_BATTERY_POLICY state=%u generation=%u filtered_mv=%u sag_mv=%u\n",state,gen,mv,sag);
}
bool battery_led_refresh_needed(void)
{
    portENTER_CRITICAL(&s_lock);
    bool needed=s_policy.generation!=s.applied_generation || s.output!=ESP_OK || s.display_serial!=s.applied_display || s.low_serial!=s.applied_low;
    portEXIT_CRITICAL(&s_lock);return needed;
}
bool battery_led_blocked(void)
{
    portENTER_CRITICAL(&s_lock);
    bool blocked=s_policy.state==BAT_LIGHT_OFF || s.percent_blocked;
    portEXIT_CRITICAL(&s_lock);return blocked;
}
void battery_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3],uint8_t key_v,battery_led_frame_t *frame)
{
    (void)key_v;
    portENTER_CRITICAL(&s_lock);
    bool valid=s.valid && s.sampled_us && esp_timer_get_time()-s.sampled_us<=1500000;
    uint16_t mv=s.mv;uint8_t percent=s.percent;bool charging=s.charging;bool display=s.display;
    /* 低电量阈值带 2% 回差，避免在门限附近反复开关灯。 */
    bool percent_block=false;
    if(s.low_percent && valid) {
        percent_block=s.percent_blocked?percent<=s.low_percent+2:percent<=s.low_percent;
        if(percent_block!=s.percent_blocked) { s.percent_blocked=percent_block;s.low_serial++; }
    } else if(!s.low_percent) s.percent_blocked=false;
    frame->generation=s_policy.generation;
    frame->blocked=s_policy.state==BAT_LIGHT_OFF || percent_block;frame->idle=false;
    portEXIT_CRITICAL(&s_lock);
    /* 关闭电量显示只熄灭 84-95；低电压保护仍然整条熄灭。 */
    if(frame->blocked) memset(pixels,0,BOARD_LED_COUNT*3);
    else if(display) overlay(pixels,valid,percent,charging,false);
    else memset(pixels[BATTERY_LED_FIRST],0,BATTERY_LED_COUNT*3);
    unsigned other_lit=0;
    for(unsigned i=0;i<BOARD_LED_COUNT;i++)
        if((i<BATTERY_LED_FIRST || i>=BATTERY_LED_FIRST+BATTERY_LED_COUNT) &&
           (pixels[i][0] || pixels[i][1] || pixels[i][2])) other_lit++;
    uint8_t *bp=pixels[BATTERY_LED_FIRST];
    frame->brightness=display?(bp[0]>bp[1]?bp[0]:bp[1]):0;
    if(display && (unsigned)frame->brightness<bp[2]) frame->brightness=bp[2];
    frame->mv=mv;frame->valid=valid;frame->other_lit=other_lit;
    frame->load=(unsigned)pixels[0][0]+pixels[0][1]+pixels[0][2];
    memcpy(frame->pixels,bp,sizeof(frame->pixels));
}
void battery_led_result(esp_err_t result,const battery_led_frame_t *frame)
{
    portENTER_CRITICAL(&s_lock);s.output=result;s.renders++;
    if(result==ESP_OK && frame) {
        s.level=frame->valid?level(frame->mv):0;s.brightness=frame->brightness;
        s.frame_mv=frame->mv;s.frame_valid=frame->valid;s.frame_blocked=frame->blocked;
        s.frame_idle=frame->idle;
        s.other_lit=frame->other_lit;s.applied_load=frame->load;s.applied_generation=frame->generation;
        s.applied_display=s.display_serial;
        s.applied_low=s.low_serial;
        memcpy(s.pixels,frame->pixels,sizeof(s.pixels));
    } else s.frame_errors++;
    portEXIT_CRITICAL(&s_lock);
}
void battery_led_snapshot(battery_snapshot_t *out)
{
    if (!out) return;
    portENTER_CRITICAL(&s_lock);
    bool valid = s.valid;
    uint16_t mv = s.mv;
    int16_t raw_ma = s.raw_ma;
    int64_t sampled_us = s.sampled_us;
    uint8_t percent = s.percent;
    bool charging = s.charging;
    bool low_v = s_policy.state == BAT_LIGHT_OFF;
    bool low_p = s.percent_blocked;
    portEXIT_CRITICAL(&s_lock);

    int64_t age_us = sampled_us ? (esp_timer_get_time() - sampled_us) : -1;
    bool fresh = valid && age_us >= 0 && age_us <= 3000000 && mv >= 2500 && mv <= 4500;
    board_hw_version_t hw = board_hw_version();

    memset(out, 0, sizeof(*out));
    out->valid = fresh;
    out->low_voltage_blocked = low_v;
    out->low_percent_blocked = low_p;
    out->source = (hw == BOARD_HW_V1_SW6224) ? LX_V3_BATT_SRC_SW6224 : LX_V3_BATT_SRC_INA219;
    out->estimated = (hw != BOARD_HW_V1_SW6224);
    out->age_ms = (age_us >= 0) ? (uint32_t)(age_us / 1000) : LX_V3_UNKNOWN_U32;
    if (fresh) {
        out->percent = percent > 100 ? 100 : percent;
        out->charging_known = (hw == BOARD_HW_V1_SW6224);
        out->charging = out->charging_known ? charging : false;
        out->mv = mv;
        /* Unified sign convention: positive = discharge, negative = charge. */
        out->ma = (hw == BOARD_HW_V1_SW6224) ? raw_ma : (int16_t)(-(int)raw_ma);
    } else {
        out->percent = LX_V3_UNKNOWN_U8;
        out->charging_known = false;
        out->charging = false;
        out->mv = 0;
        out->ma = 0;
    }
}
void battery_led_stats(void)
{
    portENTER_CRITICAL(&s_lock);__typeof__(s) copy=s;battery_policy_t policy=s_policy;portEXIT_CRITICAL(&s_lock);
    int64_t age=copy.sampled_us?(esp_timer_get_time()-copy.sampled_us)/1000:-1;
    printf("LX_BATTERY bus_mv=%u valid=%u age_ms=%lld level=%u brightness=%u index=84 percent=%u charging=%u samples=%u errors=%u renders=%u output=%s pixels=",
        copy.mv,copy.valid && age>=0 && age<=1500,(long long)age,copy.level,copy.brightness,
        copy.percent,copy.charging,copy.samples,copy.errors,copy.renders,esp_err_to_name(copy.output));
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++) printf("%s%02x%02x%02x",i?",":"",copy.pixels[i][0],copy.pixels[i][1],copy.pixels[i][2]);
    printf(" frame_mv=%u frame_valid=%u other_lit=%u raw_ma=%d display_ma=%d low_voltage_lighting=adaptive state=%u frame_low=%u generation=%lu applied_generation=%lu filtered_mv=%u sag_mv=%u retry_floor=%u trips=%u attempts=%u restores=%u frame_errors=%u restore_mv=%u sag_known=%u frame_idle=%u visual=not_measured low_voltage_shutdown=not_enabled protection_enabled=%u display=%u\n",
           copy.frame_mv,copy.frame_valid,copy.other_lit,copy.raw_ma,-(int)copy.raw_ma,
           policy.state,copy.frame_blocked,(unsigned long)policy.generation,(unsigned long)copy.applied_generation,
           policy.filtered,policy.sag_mv,policy.retry_floor,policy.trips,policy.attempts,policy.restores,copy.frame_errors,
           battery_policy_restore_mv(&policy),policy.sag_known,copy.frame_idle,!policy.disabled,
           battery_led_display_enabled());
}
unsigned battery_led_selftest(void)
{
    unsigned errors=battery_policy_selftest();
    /* 颜色分档：>80 绿、(50,80] 黄、(20,50] 蓝、(10,20] 红、<=10 全灭。 */
    const uint8_t pct[]={0,10,11,20,21,50,51,80,81,100};
    const uint32_t expected_color[]={0,0,BATTERY_LED_RED,BATTERY_LED_RED,BATTERY_LED_BLUE,
        BATTERY_LED_BLUE,BATTERY_LED_YELLOW,BATTERY_LED_YELLOW,BATTERY_LED_GREEN,BATTERY_LED_GREEN};
    for(unsigned i=0;i<sizeof(pct)/sizeof(pct[0]);i++)
        if(battery_color(pct[i])!=expected_color[i]) errors++;
    /* 非充电态：从 94 往 85 方向点亮 lit 颗，区外像素（84、95）不触碰。 */
    uint8_t pixels[BOARD_LED_COUNT][3];memset(pixels,17,sizeof(pixels));
    overlay(pixels,true,60,false,false);
    unsigned lit60=(60+5)/10;
    for(unsigned p=0;p<BOARD_LED_COUNT;p++) {
        bool in_bar=(p>=BATTERY_LED_FIRST && p<BATTERY_LED_FIRST+BATTERY_LED_COUNT);
        uint32_t expect=0x111111;
        if(in_bar) {
            unsigned rank=BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-p;
            expect=(rank<lit60)?battery_color(60):0;
        }
        if(pixels[p][0]!=((expect>>16)&0xFF) || pixels[p][1]!=((expect>>8)&0xFF) || pixels[p][2]!=(expect&0xFF)) errors++;
    }
    /* 充电不改变任何像素：与放电完全一致，不闪烁。 */
    uint8_t charged[BOARD_LED_COUNT][3];memset(charged,17,sizeof(charged));
    overlay(charged,true,60,true,false);
    if(memcmp(charged,pixels,sizeof(pixels))) errors++;
    /* 无效采样与 <=10%：电量条熄灭。 */
    memset(pixels,17,sizeof(pixels));overlay(pixels,false,60,false,false);
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++)
        for(unsigned c=0;c<3;c++) if(pixels[BATTERY_LED_FIRST+i][c]) errors++;
    memset(pixels,17,sizeof(pixels));overlay(pixels,true,10,false,false);
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++)
        for(unsigned c=0;c<3;c++) if(pixels[BATTERY_LED_FIRST+i][c]) errors++;
    /* blocked（低电压关闭）：全部像素清零。 */
    memset(pixels,17,sizeof(pixels));overlay(pixels,true,80,false,true);
    for(unsigned p=0;p<BOARD_LED_COUNT;p++)
        for(unsigned c=0;c<3;c++) if(pixels[p][c]) errors++;
    return errors;
}
