#include <stdio.h>
#include <string.h>
#include "battery_led.h"
#include "battery_policy.h"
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
    uint16_t applied_load;
    bool frame_blocked,frame_idle;
    uint8_t level,brightness,percent,pixels[BATTERY_LED_COUNT][3];
    bool charging;
    esp_err_t output;
} s={.applied_generation=UINT32_MAX};
static unsigned level(uint16_t mv)
{
    return (mv>=3600)+(mv>=3750)+(mv>=3900)+(mv>=4050);
}
/* 电量灯颜色（魔改移植自旧版 app_led.c）：绿/黄/红 + 充电闪烁。 */
#define BATTERY_LED_GREEN       0x002900
#define BATTERY_LED_YELLOW      0x292900
#define BATTERY_LED_RED         0x290000
#define BATTERY_BLINK_PERIOD_MS 1500
static uint32_t battery_color(uint8_t percent)
{
    if(percent>50) return BATTERY_LED_GREEN;
    if(percent>20) return BATTERY_LED_YELLOW;
    return BATTERY_LED_RED;
}
bool battery_led_protection_enabled(void)
{
    portENTER_CRITICAL(&s_lock);bool enabled=!s_policy.disabled;portEXIT_CRITICAL(&s_lock);return enabled;
}
void battery_led_protection_set(bool enabled)
{
    portENTER_CRITICAL(&s_lock);battery_policy_set_enabled(&s_policy,enabled);portEXIT_CRITICAL(&s_lock);
}
static void overlay(uint8_t pixels[BOARD_LED_COUNT][3],bool valid,uint8_t percent,bool charging,bool blocked)
{
    if(blocked){memset(pixels,0,BOARD_LED_COUNT*3);return;}
    /* 环形电量条：电量百分比 -> 点亮的灯数（电量减少灯逐渐灭）。 */
    unsigned lit=valid?((unsigned)percent*BATTERY_LED_COUNT+50)/100:0;
    if(lit>BATTERY_LED_COUNT)lit=BATTERY_LED_COUNT;
    if(valid && percent>0 && lit==0)lit=1;
    bool blink_on=((unsigned)(esp_timer_get_time()/1000)%BATTERY_BLINK_PERIOD_MS) < BATTERY_BLINK_PERIOD_MS/2;
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++){
        uint32_t c=0;
        if(i<lit){
            if(charging && i==lit-1 && lit<BATTERY_LED_COUNT){
                /* 正在充的那一格：红色闪烁（电量增加时红灯右移）。 */
                c=blink_on?BATTERY_LED_RED:0;
            } else if(charging){
                /* 已充满：绿色常亮。 */
                c=BATTERY_LED_GREEN;
            } else {
                /* 放电：按电量分档颜色（>50 绿、>20 黄、否则红）。 */
                c=battery_color(percent);
            }
        }
        uint8_t *p=pixels[BATTERY_LED_FIRST+i];
        p[0]=(c>>16)&0xFF;p[1]=(c>>8)&0xFF;p[2]=c&0xFF;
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
    bool needed=s_policy.generation!=s.applied_generation || s.output!=ESP_OK;
    portEXIT_CRITICAL(&s_lock);return needed;
}
bool battery_led_blocked(void)
{
    portENTER_CRITICAL(&s_lock);
    bool blocked=s_policy.state==BAT_LIGHT_OFF;
    portEXIT_CRITICAL(&s_lock);return blocked;
}
void battery_led_overlay(uint8_t pixels[BOARD_LED_COUNT][3],uint8_t key_v,battery_led_frame_t *frame)
{
    (void)key_v;
    portENTER_CRITICAL(&s_lock);
    bool valid=s.valid && s.sampled_us && esp_timer_get_time()-s.sampled_us<=1500000;
    uint16_t mv=s.mv;uint8_t percent=s.percent;bool charging=s.charging;
    frame->generation=s_policy.generation;frame->blocked=s_policy.state==BAT_LIGHT_OFF;frame->idle=false;
    portEXIT_CRITICAL(&s_lock);
    overlay(pixels,valid,percent,charging,frame->blocked);
    unsigned other_lit=0;
    for(unsigned i=0;i<BOARD_LED_COUNT;i++)
        if((i<BATTERY_LED_FIRST || i>=BATTERY_LED_FIRST+BATTERY_LED_COUNT) &&
           (pixels[i][0] || pixels[i][1] || pixels[i][2])) other_lit++;
    uint8_t *bp=pixels[BATTERY_LED_FIRST];
    frame->brightness=bp[0]>bp[1]?bp[0]:bp[1];
    if((unsigned)frame->brightness<bp[2]) frame->brightness=bp[2];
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
        memcpy(s.pixels,frame->pixels,sizeof(s.pixels));
    } else s.frame_errors++;
    portEXIT_CRITICAL(&s_lock);
}
void battery_led_stats(void)
{
    portENTER_CRITICAL(&s_lock);__typeof__(s) copy=s;battery_policy_t policy=s_policy;portEXIT_CRITICAL(&s_lock);
    int64_t age=copy.sampled_us?(esp_timer_get_time()-copy.sampled_us)/1000:-1;
    printf("LX_BATTERY bus_mv=%u valid=%u age_ms=%lld level=%u brightness=%u index=84 percent=%u charging=%u samples=%u errors=%u renders=%u output=%s pixels=",
        copy.mv,copy.valid && age>=0 && age<=1500,(long long)age,copy.level,copy.brightness,
        copy.percent,copy.charging,copy.samples,copy.errors,copy.renders,esp_err_to_name(copy.output));
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++) printf("%s%02x%02x%02x",i?",":"",copy.pixels[i][0],copy.pixels[i][1],copy.pixels[i][2]);
    printf(" frame_mv=%u frame_valid=%u other_lit=%u raw_ma=%d display_ma=%d low_voltage_lighting=adaptive state=%u frame_low=%u generation=%lu applied_generation=%lu filtered_mv=%u sag_mv=%u retry_floor=%u trips=%u attempts=%u restores=%u frame_errors=%u restore_mv=%u sag_known=%u frame_idle=%u visual=not_measured low_voltage_shutdown=not_enabled protection_enabled=%u\n",
           copy.frame_mv,copy.frame_valid,copy.other_lit,copy.raw_ma,-(int)copy.raw_ma,
           policy.state,copy.frame_blocked,(unsigned long)policy.generation,(unsigned long)copy.applied_generation,
           policy.filtered,policy.sag_mv,policy.retry_floor,policy.trips,policy.attempts,policy.restores,copy.frame_errors,
           battery_policy_restore_mv(&policy),policy.sag_known,copy.frame_idle,!policy.disabled);
}
unsigned battery_led_selftest(void)
{
    unsigned errors=battery_policy_selftest();
    /* 颜色分档：>50 绿、>20 黄、否则红。 */
    const uint8_t pct[]={0,20,21,50,51,100};
    const uint32_t expected_color[]={BATTERY_LED_RED,BATTERY_LED_RED,BATTERY_LED_YELLOW,BATTERY_LED_YELLOW,BATTERY_LED_GREEN,BATTERY_LED_GREEN};
    for(unsigned i=0;i<sizeof(pct)/sizeof(pct[0]);i++)
        if(battery_color(pct[i])!=expected_color[i]) errors++;
    /* 非充电态 overlay：环形电量条前 lit 灯点亮，其余灯灭，区外像素不触碰。 */
    uint8_t pixels[BOARD_LED_COUNT][3];memset(pixels,17,sizeof(pixels));
    overlay(pixels,true,60,false,false);
    unsigned lit60=(60*BATTERY_LED_COUNT+50)/100;
    for(unsigned p=0;p<BOARD_LED_COUNT;p++) {
        bool in_bar=(p>=BATTERY_LED_FIRST && p<BATTERY_LED_FIRST+BATTERY_LED_COUNT);
        uint32_t expect=0x111111;
        if(in_bar) expect=((p-BATTERY_LED_FIRST)<lit60)?battery_color(60):0;
        if(pixels[p][0]!=((expect>>16)&0xFF) || pixels[p][1]!=((expect>>8)&0xFF) || pixels[p][2]!=(expect&0xFF)) errors++;
    }
    /* 充电态：已充满灯绿色常亮，正在充的那一格红色闪烁（红或灭），未充灯灭。 */
    memset(pixels,17,sizeof(pixels));overlay(pixels,true,60,true,false);
    unsigned litc=(60*BATTERY_LED_COUNT+50)/100;
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++){
        uint8_t *p=pixels[BATTERY_LED_FIRST+i];
        uint32_t c=((uint32_t)p[0]<<16)|((uint32_t)p[1]<<8)|p[2];
        if(i<litc-1){ if(c!=BATTERY_LED_GREEN) errors++; }
        else if(i==litc-1){ if(c!=BATTERY_LED_RED && c!=0) errors++; }
        else { if(c!=0) errors++; }
    }
    /* 无效采样：电量条熄灭。 */
    memset(pixels,17,sizeof(pixels));overlay(pixels,false,60,false,false);
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++)
        for(unsigned c=0;c<3;c++) if(pixels[BATTERY_LED_FIRST+i][c]) errors++;
    /* blocked（低电压关闭）：全部像素清零。 */
    memset(pixels,17,sizeof(pixels));overlay(pixels,true,80,false,true);
    for(unsigned p=0;p<BOARD_LED_COUNT;p++)
        for(unsigned c=0;c<3;c++) if(pixels[p][c]) errors++;
    return errors;
}
