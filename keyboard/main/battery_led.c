#include <stdio.h>
#include <string.h>
#include "battery_led.h"
#include "battery_policy.h"
#include "board.h"
#include "bringup_usb.h"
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
    uint32_t palette_serial,applied_palette;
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
/* 电量条 7 色可定制调色板（来自清秋）：
 * slot 0..4 = >=80% / >=60% / >=40% / >=20% / >=10% 档位色；
 * slot 5    = 已跌破阈值的没电色；
 * slot 6    = USB 挂载或充电中的统一颜色。 */
#define BATTERY_PALETTE_SLOTS 7
static uint8_t s_palette[BATTERY_PALETTE_SLOTS][3]={
    {0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},
    {0x29,0x00,0x00},{0x00,0x29,0x00}
};
static bool s_palette_dirty;
void battery_led_palette_init(void)
{
    nvs_handle_t h;uint8_t saved[BATTERY_PALETTE_SLOTS*3];
    if(nvs_open("lx_dev",NVS_READONLY,&h)==ESP_OK) {
        size_t size=sizeof(saved);
        if(nvs_get_blob(h,"batt_pal",saved,&size)==ESP_OK && size==sizeof(saved)) {
            portENTER_CRITICAL(&s_lock);
            memcpy(s_palette,saved,sizeof(saved));
            s.palette_serial++;
            portEXIT_CRITICAL(&s_lock);
        }
        nvs_close(h);
    }
}
/* 控制任务栈较小，仅更新内存并标记脏与刷新序号，交由灯光任务统一写 NVS。 */
void battery_led_palette_set(unsigned slot,const uint8_t rgb[3])
{
    if(slot>=BATTERY_PALETTE_SLOTS || !rgb) return;
    portENTER_CRITICAL(&s_lock);
    if(memcmp(s_palette[slot],rgb,3)) {
        memcpy(s_palette[slot],rgb,3);
        s_palette_dirty=true;
        s.palette_serial++;
    }
    portEXIT_CRITICAL(&s_lock);
}
bool battery_led_palette_dirty(void)
{
    portENTER_CRITICAL(&s_lock);bool dirty=s_palette_dirty;portEXIT_CRITICAL(&s_lock);return dirty;
}
void battery_led_palette_save(void)
{
    uint8_t saved[BATTERY_PALETTE_SLOTS*3];
    portENTER_CRITICAL(&s_lock);
    if(!s_palette_dirty) { portEXIT_CRITICAL(&s_lock);return; }
    memcpy(saved,s_palette,sizeof(saved));
    s_palette_dirty=false;
    portEXIT_CRITICAL(&s_lock);
    nvs_handle_t h;
    if(nvs_open("lx_dev",NVS_READWRITE,&h)!=ESP_OK) {
        portENTER_CRITICAL(&s_lock);s_palette_dirty=true;portEXIT_CRITICAL(&s_lock);
        return;
    }
    bool ok=nvs_set_blob(h,"batt_pal",saved,sizeof(saved))==ESP_OK && nvs_commit(h)==ESP_OK;
    nvs_close(h);
    if(!ok) { portENTER_CRITICAL(&s_lock);s_palette_dirty=true;portEXIT_CRITICAL(&s_lock); }
}
bool battery_led_palette_get(unsigned slot,uint8_t rgb[3])
{
    if(slot>=BATTERY_PALETTE_SLOTS || !rgb) return false;
    portENTER_CRITICAL(&s_lock);memcpy(rgb,s_palette[slot],3);portEXIT_CRITICAL(&s_lock);
    return true;
}
esp_err_t battery_led_palette_reset_defaults(void)
{
    static const uint8_t def[BATTERY_PALETTE_SLOTS][3]={
        {0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},{0x00,0x29,0x00},
        {0x29,0x00,0x00},{0x00,0x29,0x00}
    };
    portENTER_CRITICAL(&s_lock);
    memcpy(s_palette,def,sizeof(s_palette));
    s_palette_dirty=false;
    s.palette_serial++;
    portEXIT_CRITICAL(&s_lock);
    nvs_handle_t h;
    esp_err_t rc=nvs_open("lx_dev",NVS_READWRITE,&h);
    if(rc==ESP_OK) {
        rc=nvs_set_blob(h,"batt_pal",def,sizeof(def));
        if(rc==ESP_OK) rc=nvs_commit(h);
        nvs_close(h);
    }
    return rc;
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
/* <=10% 且未连接 USB / 未充电时进入低电量截止模式，熄灭整机所有灯光（来自清秋）。 */
bool battery_led_low_cutoff(void)
{
    portENTER_CRITICAL(&s_lock);
    bool cutoff=s.valid && s.percent<=10 && !s.charging && !bringup_usb_mounted();
    portEXIT_CRITICAL(&s_lock);
    return cutoff;
}
static void overlay(uint8_t pixels[BOARD_LED_COUNT][3],bool valid,uint8_t percent,bool charging,bool blocked)
{
    bool usb=charging || bringup_usb_mounted();
    if(blocked || (valid && percent<=10 && !usb)){memset(pixels,0,BOARD_LED_COUNT*3);return;}
    /* 采样无效时熄灭电量条，避免误报没电色。 */
    if(!valid){memset(pixels[BATTERY_LED_FIRST],0,BATTERY_LED_COUNT*3);return;}
    uint8_t pal[BATTERY_PALETTE_SLOTS][3];
    portENTER_CRITICAL(&s_lock);memcpy(pal,s_palette,sizeof(pal));portEXIT_CRITICAL(&s_lock);
    if(usb){
        for(unsigned i=0;i<BATTERY_LED_COUNT;i++){
            uint8_t *p=pixels[BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-i];
            p[0]=pal[6][0];p[1]=pal[6][1];p[2]=pal[6][2];
        }
        return;
    }
    unsigned band=0;
    if(percent>=80) band=0;
    else if(percent>=60) band=1;
    else if(percent>=40) band=2;
    else if(percent>=20) band=3;
    else band=4;
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++){
        unsigned threshold=100-(unsigned)i*10;
        const uint8_t *c=(percent>=threshold)?pal[band]:pal[5];
        uint8_t *p=pixels[BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-i];
        p[0]=c[0];p[1]=c[1];p[2]=c[2];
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
    bool needed=s_policy.generation!=s.applied_generation || s.output!=ESP_OK ||
        s.display_serial!=s.applied_display || s.low_serial!=s.applied_low ||
        s.palette_serial!=s.applied_palette;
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
        s.applied_palette=s.palette_serial;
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
    uint8_t probe_rgb[3]={0};
    if(!battery_led_palette_get(0,probe_rgb) || battery_led_palette_get(BATTERY_PALETTE_SLOTS,probe_rgb)) errors++;
    uint8_t pal[BATTERY_PALETTE_SLOTS][3];
    portENTER_CRITICAL(&s_lock);memcpy(pal,s_palette,sizeof(pal));portEXIT_CRITICAL(&s_lock);
    /* 非充电态 60%：band=1，未跌破阈值显示 pal[1]，已跌破显示 pal[5]，区外像素（84、95）不触碰。 */
    uint8_t pixels[BOARD_LED_COUNT][3];memset(pixels,17,sizeof(pixels));
    if(!bringup_usb_mounted()) {
        overlay(pixels,true,60,false,false);
        for(unsigned i=0;i<BATTERY_LED_COUNT;i++) {
            unsigned threshold=100-(unsigned)i*10;
            const uint8_t *c=(60>=threshold)?pal[1]:pal[5];
            const uint8_t *p=pixels[BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-i];
            if(p[0]!=c[0] || p[1]!=c[1] || p[2]!=c[2]) errors++;
        }
        if(pixels[BATTERY_LED_FIRST-1][0]!=17 || pixels[BATTERY_LED_FIRST+BATTERY_LED_COUNT][0]!=17) errors++;
        /* <=10% 非 USB/非充电：整条熄灭。 */
        memset(pixels,17,sizeof(pixels));overlay(pixels,true,10,false,false);
        for(unsigned p=0;p<BOARD_LED_COUNT;p++)
            for(unsigned c=0;c<3;c++) if(pixels[p][c]) errors++;
    }
    /* 充电中：10 颗统一显示充电中颜色（slot 6）。 */
    uint8_t charged[BOARD_LED_COUNT][3];memset(charged,17,sizeof(charged));
    overlay(charged,true,60,true,false);
    for(unsigned i=0;i<BATTERY_LED_COUNT;i++) {
        const uint8_t *p=charged[BATTERY_LED_FIRST+BATTERY_LED_COUNT-1-i];
        if(p[0]!=pal[6][0] || p[1]!=pal[6][1] || p[2]!=pal[6][2]) errors++;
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
