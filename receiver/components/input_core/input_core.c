#include <stdio.h>
#include <string.h>
#include "input_core.h"

/* Electrical scan order: U46..U55, each D7..D0, followed by the optional header.
 * Only the physical switch-to-keycap assignment is retained from the board map.
 * Values are USB HID Usage Page 7. Power/charging/status lines never become keys.
 * SW69 (bit 67) is PTT; bit 69 is the Fn/power switch; these emit no HID usage.
 */
static const uint8_t usage[LX_KEY_COUNT] = {
    0x29,0x3a,0x3b,0x3c,0x3d,0x3e,0x3f,0x40,
    0x41,0x42,0x43,0x44,0x45,0x2a,0x2e,0x2d,
    0x27,0x26,0x25,0x24,0x23,0x22,0x21,0x20,
    0x1f,0x1e,0x35,0x2b,0x14,0x1a,0x08,0x15,
    0x17,0x1c,0x18,0x0c,0x12,0x13,0x2f,0x30,
    0x31,0x28,0x34,0x33,0x0f,0x0e,0x0d,0x0b,
    0x0a,0x09,0x07,0x16,0x04,0x39,0xe1,0x1d,
    0x1b,0x06,0x19,0x05,0x11,0x10,0x36,0x37,
    0x38,0xe5,0xe4,0,0xe6,0,0x2c,0xe2,
    0xe3,0xe0,0,0,0,0,0,0,
    0,0,0x4c,0x52,0,0x50,0x51,0x4f,
};
uint8_t lx_key_usage(unsigned bit) { return bit<LX_KEY_COUNT?usage[bit]:0; }
bool lx_custom_key_valid(uint8_t action) { return action==LX_CUSTOM_POWER_PREVIEW || action==LX_CUSTOM_BATTERY_TOGGLE || action==LX_CUSTOM_TOUCH_MODE || (action>=0x46 && action<=0x4e); }
bool lx_input_set_custom(lx_input_t *s,const uint8_t actions[LX_CUSTOM_KEY_COUNT])
{
    if(!actions || !lx_custom_key_valid(actions[0]) || !lx_custom_key_valid(actions[1])) return false;
    memcpy(s->custom_keys,actions,LX_CUSTOM_KEY_COUNT);return true;
}
static bool down(const uint8_t *data,unsigned bit) { return !(data[bit/8] & (0x80u>>(bit%8))); }
static void set(uint8_t *data,unsigned bit,bool pressed)
{
    uint8_t mask=0x80u>>(bit%8);
    if(pressed) data[bit/8]&=~mask; else data[bit/8]|=mask;
}
void lx_input_init(lx_input_t *s,bool extra_keys)
{
    memset(s,0,sizeof(*s));
    memset(s->candidate,0xff,sizeof(s->candidate));
    memset(s->stable,0xff,sizeof(s->stable));
    memset(s->prev_stable,0xff,sizeof(s->prev_stable));
    s->extra_keys=extra_keys;
    s->custom_keys[0]=0x4c;s->custom_keys[1]=LX_CUSTOM_POWER_PREVIEW;
    s->mode_request=0xFF;
    s->ble_slot_request=0xFF;
    s->macro_request=0xFF;
}
void lx_input_set_v1_top_row(lx_input_t *s,bool v1) { s->v1_top_row=v1; }
void lx_input_set_eager_press(lx_input_t *s,bool eager_press) { if(s) s->eager_press=eager_press; }
void lx_input_set_remap(lx_input_t *s, lx_keymap_lookup_fn_t fn, void *arg) { if(s) { s->remap_fn=fn; s->remap_arg=arg; } }
bool lx_input_scan(lx_input_t *s,const uint8_t raw[LX_SCAN_BYTES],uint32_t now)
{
    bool was_down[]={down(s->stable,82),down(s->stable,84)};
    memcpy(s->prev_stable,s->stable,sizeof(s->prev_stable));
    memset(s->pressed_edges,0,sizeof(s->pressed_edges));
    for(unsigned bit=0;bit<LX_KEY_COUNT;bit++) {
        bool value=down(raw,bit);
        bool cur_stable=down(s->stable,bit);
        if(s->eager_press) {
            if(value && !cur_stable) {
                if(!s->lockout[bit] || (uint32_t)(now-s->changed_at[bit])>=LX_DEBOUNCE_US) {
                    set(s->stable,bit,true);
                    set(s->candidate,bit,true);
                    s->changed_at[bit]=now;
                    s->lockout[bit]=1;
                }
            } else if(!value && cur_stable) {
                if(down(s->candidate,bit)) {
                    set(s->candidate,bit,false);
                    s->changed_at[bit]=now;
                } else if((uint32_t)(now-s->changed_at[bit])>=LX_DEBOUNCE_US) {
                    set(s->stable,bit,false);
                    s->changed_at[bit]=now;
                    s->lockout[bit]=1;
                }
            } else {
                set(s->candidate,bit,value);
                if(s->lockout[bit] && (uint32_t)(now-s->changed_at[bit])>=LX_DEBOUNCE_US)
                    s->lockout[bit]=0;
            }
        } else {
            if(value!=down(s->candidate,bit)) {
                set(s->candidate,bit,value);
                s->changed_at[bit]=now;
            }
            if(value!=cur_stable && (uint32_t)(now-s->changed_at[bit])>=LX_DEBOUNCE_US)
                set(s->stable,bit,value);
        }
    }
    /* 两段采样判定上电常闭：20ms 记候选，200ms 仍按着才屏蔽。
     * 上电毛刺和操作者刚按下的键都不会被误判，松开一次后立即恢复。 */
    s->boot_scans++;
    if(!s->boot_candidate_ready && s->boot_scans>=40) {
        for(unsigned bit=0;bit<LX_KEY_COUNT;bit++)
            if(down(s->stable,bit)) s->boot_candidate[bit/8]|=0x80u>>(bit%8);
        s->boot_candidate_ready=true;
    }
    if(!s->boot_latched && s->boot_scans>=400) {
        for(unsigned bit=0;bit<LX_KEY_COUNT;bit++)
            if(down(s->stable,bit)) s->boot_held[bit/8]|=s->boot_candidate[bit/8]&(0x80u>>(bit%8));
        s->boot_latched=true;
    }
    for(unsigned bit=0;bit<LX_KEY_COUNT;bit++) {
        if(!down(s->stable,bit)) s->boot_held[bit/8]&=~(0x80u>>(bit%8));
        if(down(s->stable,bit) && !down(s->prev_stable,bit) &&
           !(s->boot_held[bit/8]&(0x80u>>(bit%8)))) {
            s->pressed_edges[bit/8]|=0x80u>>(bit%8);
        }
    }
    s->ptt=down(s->stable,67);
    s->fn=down(s->stable,69);
    /* FN+数字行 1..5 = 切换连接模式（1=USB 2=BLE 3=Wi-Fi 4=ESP-NOW 5=SLE）；
     * FN+Q/W/E = 硬件级 KVM 一键直达 BLE 槽位 #1/#2/#3。
     * 组合里的键不再作为 HID 上报，松开后才解除屏蔽。 */
    uint8_t digits=0, slots=0;
    for(unsigned bit=0;bit<74;bit++) {
        if(!down(s->stable,bit) || (s->boot_held[bit/8]&(0x80u>>(bit%8)))) continue;
        uint8_t u=usage[bit];
        if(u>=0x1e && u<=0x22) digits|=1u<<(u-0x1e);
        else if(u==0x14) slots|=1u<<0; /* Q -> BLE slot 0 */
        else if(u==0x1a) slots|=1u<<1; /* W -> BLE slot 1 */
        else if(u==0x08) slots|=1u<<2; /* E -> BLE slot 2 */
    }
    s->mode_latched&=digits;
    s->mode_request=0xFF;
    if(s->fn) {
        uint8_t fresh=digits&~s->mode_combo;
        if(fresh) {
            unsigned index=0;while(!(fresh&(1u<<index))) index++;
            s->mode_latched|=1u<<index;
            s->mode_request=(uint8_t)index;
        }
    }
    s->mode_combo=digits;
    s->slot_latched&=slots;
    s->ble_slot_request=0xFF;
    if(s->fn) {
        uint8_t fresh_slot=slots&~s->slot_combo;
        if(fresh_slot) {
            unsigned index=0;while(!(fresh_slot&(1u<<index))) index++;
            s->slot_latched|=1u<<index;
            s->ble_slot_request=(uint8_t)index;
        }
    }
    s->slot_combo=slots;
    s->power_preview=false;
    s->battery_toggle=false;
    s->touch_mode_delta=0;
    for(unsigned i=0;i<LX_CUSTOM_KEY_COUNT;i++) {
        bool pressed=s->extra_keys && down(s->stable,82+i*2);
        /* Saving while held only affects the next press: always release the
         * original HID usage or power-preview action, never switch mid-hold. */
        if(pressed && !was_down[i]) s->held_custom_keys[i]=s->custom_keys[i];
        if(pressed && s->held_custom_keys[i]==LX_CUSTOM_POWER_PREVIEW) s->power_preview=true;
        /* 电量显示开关 / 触摸条模式切换只在按下沿触发一次，长按不会反复切换。 */
        if(pressed && !was_down[i] && s->held_custom_keys[i]==LX_CUSTOM_BATTERY_TOGGLE) s->battery_toggle=true;
        if(pressed && !was_down[i] && s->held_custom_keys[i]==LX_CUSTOM_TOUCH_MODE) s->touch_mode_delta=1;
    }
    lx_key_report_t next={0};
    lx_nkro_report_t next_nkro={0};
    unsigned count=0;
    s->macro_request=0xFF;
    uint16_t consumer_now=0;
    for(unsigned bit=0;bit<(s->extra_keys?LX_KEY_COUNT:74);bit++) {
        uint8_t key=usage[bit];
        if(s->v1_top_row && bit>=8 && bit<=11) key=usage[19-bit];
        if(bit==82 || bit==84) {
            key=s->held_custom_keys[(bit-82)/2];
            if(key==LX_CUSTOM_BATTERY_TOGGLE || key==LX_CUSTOM_TOUCH_MODE) continue; /* 虚拟动作不产生 HID 按键。 */
        }
        /* boot_held 用 1 表示屏蔽，与矩阵的 0=按下 相反，不能套 down()。 */
        if(s->boot_held[bit/8]&(0x80u>>(bit%8))) continue;
        /* FN+1..5 或 FN+Q/W/E 组合键不漏出 HID。 */
        if(key>=0x1e && key<=0x22 && (s->fn || (s->mode_latched&(1u<<(key-0x1e))))) continue;
        if((key==0x14 && (s->fn || (s->slot_latched&1u))) ||
           (key==0x1a && (s->fn || (s->slot_latched&2u))) ||
           (key==0x08 && (s->fn || (s->slot_latched&4u)))) continue;
        if(!down(s->stable,bit)) continue;
        uint8_t extra_mods=0;
        if(s->remap_fn) {
            uint16_t kc=s->remap_fn((uint8_t)bit, s->fn, s->remap_arg);
            if(kc!=0xFFFFu) {
                if(kc==0u || kc==1u) continue; /* KC_NO / transparent fallthrough handled in hook */
                if(kc>=0x7700u && kc<=0x770Fu) {
                    /* VIA Macro 0..15: fire on rising press edge */
                    if(s->pressed_edges[bit/8]&(0x80u>>(bit%8))) s->macro_request=(uint8_t)(kc-0x7700u);
                    continue;
                }
                if(kc==LX_KC_TOUCH_MODE_NEXT || kc==LX_KC_TOUCH_MODE_PREV) {
                    if(s->pressed_edges[bit/8]&(0x80u>>(bit%8)))
                        s->touch_mode_delta=(kc==LX_KC_TOUCH_MODE_NEXT)?1:-1;
                    continue;
                }
                if(kc>=0x00A5u && kc<=0x00BDu) {
                    /* QMK media/consumer keycodes */
                    static const uint16_t kMediaMap[] = {
                        0x00E2,0x00E9,0x00EA,0x00B5,0x00B6,0x00B7,0x00CD,
                    };
                    if(kc==0x00A8u) consumer_now=kMediaMap[0]; /* MUTE */
                    else if(kc==0x00A9u) consumer_now=kMediaMap[1]; /* VOLU */
                    else if(kc==0x00AAu) consumer_now=kMediaMap[2]; /* VOLD */
                    else if(kc==0x00ABu) consumer_now=kMediaMap[3]; /* MNXT */
                    else if(kc==0x00ACu) consumer_now=kMediaMap[4]; /* MPRV */
                    else if(kc==0x00ADu) consumer_now=kMediaMap[5]; /* MSTP */
                    else if(kc==0x00AEu) consumer_now=kMediaMap[6]; /* MPLY */
                    continue;
                }
                if(kc>=0x0100u && kc<=0x1FFFu) {
                    /* QMK modded basic keycode (LCTL/LSFT/LALT/LGUI combos) */
                    uint8_t m=(uint8_t)((kc>>8)&0x1Fu);
                    if(m&0x10u) extra_mods=(uint8_t)((m&0x0Fu)<<4);
                    else extra_mods=(uint8_t)(m&0x0Fu);
                    key=(uint8_t)(kc&0xFFu);
                } else if(kc<=0xFFu) {
                    key=(uint8_t)kc;
                } else {
                    continue; /* Layer/system control keys handled inside remap_fn */
                }
            }
        }
        if(!key) continue;
        next.modifiers|=extra_mods;
        next_nkro.modifiers|=extra_mods;
        if(key>=0xe0 && key<=0xe7) {
            next.modifiers|=1u<<(key-0xe0);
            next_nkro.modifiers|=1u<<(key-0xe0);
        } else {
            if(key<(LX_NKRO_BITS_BYTES*8u)) next_nkro.bits[key/8u]|=(uint8_t)(1u<<(key%8u));
            bool duplicate=false;
            for(unsigned i=0;i<count && i<6;i++) if(next.keys[i]==key) duplicate=true;
            if(duplicate) continue;
            if(count<6) next.keys[count]=key;
            count++;
        }
    }
    s->consumer_request=consumer_now;
    /* HID ErrorRollOver preserves modifiers until enough ordinary keys release. */
    if(count>6) memset(next.keys,1,sizeof(next.keys));
    bool changed=memcmp(&next,&s->report,sizeof(next))!=0 ||
                 memcmp(&next_nkro,&s->nkro_report,sizeof(next_nkro))!=0;
    if(!changed) return false;
    s->report=next;
    s->nkro_report=next_nkro;
    return true;
}

unsigned lx_input_selftest(void)
{
    unsigned failures=0;
    lx_input_t s; uint8_t raw[LX_SCAN_BYTES];
#define CHECK(value) do { if(!(value)) failures++; } while(0)
    lx_input_init(&s,false); memset(raw,0xff,sizeof(raw));
    CHECK(!lx_input_scan(&s,raw,0));
    set(raw,52,true); CHECK(!lx_input_scan(&s,raw,1000));
    set(raw,52,false); CHECK(!lx_input_scan(&s,raw,2000));
    set(raw,52,true); CHECK(!lx_input_scan(&s,raw,3000));
    CHECK(!lx_input_scan(&s,raw,7999));
    CHECK(lx_input_scan(&s,raw,8000) && s.report.keys[0]==4);
    CHECK(!lx_input_scan(&s,raw,900000)); /* long hold does not emit repeats */
    set(raw,73,true); lx_input_scan(&s,raw,901000);
    CHECK(lx_input_scan(&s,raw,906000) && s.report.modifiers==1 && s.report.keys[0]==4);
    set(raw,52,false); lx_input_scan(&s,raw,907000);
    CHECK(lx_input_scan(&s,raw,912000) && s.report.modifiers==1 && s.report.keys[0]==0);
    set(raw,73,false); lx_input_scan(&s,raw,913000);
    CHECK(lx_input_scan(&s,raw,918000) && s.report.modifiers==0);
    memset(raw,0, sizeof(raw)); lx_input_scan(&s,raw,919000); lx_input_scan(&s,raw,924000);
    CHECK(s.report.keys[0]==1 && s.report.keys[5]==1 && s.report.modifiers==0x7f);
    memset(raw,0xff,sizeof(raw)); lx_input_scan(&s,raw,925000); lx_input_scan(&s,raw,930000);
    CHECK(s.report.keys[0]==0 && s.report.modifiers==0);
    /* Status bits and absent expansion must not create phantom modifiers/keys. */
    for(unsigned bit=74;bit<88;bit++) set(raw,bit,true);
    set(raw,69,true); set(raw,67,true);
    lx_input_scan(&s,raw,931000);
    CHECK(!lx_input_scan(&s,raw,936000) && s.fn && s.ptt);
    lx_input_init(&s,false); memset(raw,0xff,sizeof(raw)); set(raw,52,true);
    lx_input_scan(&s,raw,UINT32_MAX-2000);
    CHECK(lx_input_scan(&s,raw,3000) && s.report.keys[0]==4); /* timer wrap */
    /* FPC9/U1 D5..D0: Delete, Up, power preview, Left, Down, Right.
     * D7/D6 (raw 80/81) are unconnected and must never create keys. */
    const uint8_t extra_usages[]={0x4c,0x52,0,0x50,0x51,0x4f};
    for(unsigned i=0;i<6;i++) {
        lx_input_init(&s,true);memset(raw,0xff,sizeof(raw));
        set(raw,80,true);set(raw,81,true);set(raw,82+i,true);
        CHECK(!lx_input_scan(&s,raw,1000));
        CHECK(!lx_input_scan(&s,raw,5999) && !s.power_preview);
        lx_input_scan(&s,raw,6000);
        CHECK(s.report.keys[0]==extra_usages[i] && s.report.keys[1]==0);
        CHECK(s.power_preview==(i==2) && s.report.modifiers==0);
        set(raw,82+i,false);lx_input_scan(&s,raw,7000);
        lx_input_scan(&s,raw,12000);
        CHECK(s.report.keys[0]==0 && !s.power_preview);
    }
    lx_input_init(&s,true);memset(raw,0xff,sizeof(raw));
    set(raw,52,true);set(raw,73,true); /* Ctrl+A alongside all six switches. */
    for(unsigned bit=82;bit<88;bit++) set(raw,bit,true);
    lx_input_scan(&s,raw,1000);lx_input_scan(&s,raw,6000);
    const uint8_t combined[]={4,0x4c,0x52,0x50,0x51,0x4f};
    CHECK(s.report.modifiers==1 && !memcmp(s.report.keys,combined,6) && s.power_preview);
    /* Every offered action on either physical custom key, modifier chords,
     * release, same-function overlap and remapping while held. */
    const uint8_t actions[]={0,0x46,0x47,0x48,0x49,0x4a,0x4b,0x4c,0x4d,0x4e};
    for(unsigned slot=0;slot<2;slot++) for(unsigned i=0;i<sizeof(actions);i++) {
        lx_input_init(&s,true);memset(raw,0xff,sizeof(raw));
        uint8_t map[]={0x4c,0};map[slot]=actions[i];CHECK(lx_input_set_custom(&s,map));
        set(raw,82+2*slot,true);set(raw,73,true);
        lx_input_scan(&s,raw,1000);lx_input_scan(&s,raw,6000);
        CHECK(s.report.keys[0]==actions[i] && s.report.modifiers==1 && s.power_preview==(actions[i]==0));
        map[slot]=actions[i]==0x4a?0x4d:0x4a;CHECK(lx_input_set_custom(&s,map));
        CHECK(!lx_input_scan(&s,raw,7000) && s.report.keys[0]==actions[i] && s.power_preview==(actions[i]==0));
        set(raw,82+2*slot,false);lx_input_scan(&s,raw,8000);lx_input_scan(&s,raw,13000);
        CHECK(s.report.keys[0]==0 && !s.power_preview && s.report.modifiers==1);
        set(raw,82+2*slot,true);lx_input_scan(&s,raw,14000);lx_input_scan(&s,raw,19000);
        CHECK(s.report.keys[0]==map[slot] && !s.power_preview);
    }
    lx_input_init(&s,true);memset(raw,0xff,sizeof(raw));
    uint8_t same[]={0x4a,0x4a};CHECK(lx_input_set_custom(&s,same));
    set(raw,82,true);set(raw,84,true);lx_input_scan(&s,raw,1000);lx_input_scan(&s,raw,6000);
    CHECK(s.report.keys[0]==0x4a && s.report.keys[1]==0);
    set(raw,82,false);lx_input_scan(&s,raw,7000);lx_input_scan(&s,raw,12000);
    CHECK(s.report.keys[0]==0x4a && s.report.keys[1]==0);
    set(raw,84,false);lx_input_scan(&s,raw,13000);lx_input_scan(&s,raw,18000);
    CHECK(s.report.keys[0]==0);
    uint8_t invalid[]={0xe0,0x4c};CHECK(!lx_input_set_custom(&s,invalid) && s.custom_keys[0]==0x4a);
    CHECK(!lx_custom_key_valid(0x45) && !lx_custom_key_valid(0x4f));
    /* 电量显示开关：虚拟动作只置标志，不产生 HID 输入；松开后标志清零。 */
    lx_input_init(&s,true);memset(raw,0xff,sizeof(raw));
    uint8_t toggle_map[]={LX_CUSTOM_BATTERY_TOGGLE,0x4c};
    CHECK(lx_input_set_custom(&s,toggle_map));
    set(raw,82,true);lx_input_scan(&s,raw,1000);
    CHECK(!lx_input_scan(&s,raw,6000) && s.battery_toggle && s.report.keys[0]==0 && s.report.modifiers==0);
    CHECK(!lx_input_scan(&s,raw,7000) && !s.battery_toggle);
    set(raw,82,false);lx_input_scan(&s,raw,8000);lx_input_scan(&s,raw,13000);
    CHECK(!s.battery_toggle && s.report.keys[0]==0);
    CHECK(!lx_custom_key_valid(0x03) && lx_custom_key_valid(LX_CUSTOM_TOUCH_MODE) && lx_custom_key_valid(LX_CUSTOM_BATTERY_TOGGLE));
    /* FN+1：只请求切模式，不产生数字键；松开后请求清空。 */
    lx_input_init(&s,false);memset(raw,0xff,sizeof(raw));
    set(raw,69,true);set(raw,25,true); /* bit69=Fn，bit25=HID 0x1e（数字 1） */
    lx_input_scan(&s,raw,1000);
    CHECK(!lx_input_scan(&s,raw,6000) && s.fn && s.mode_request==0 && s.report.keys[0]==0);
    CHECK(!lx_input_scan(&s,raw,7000) && s.mode_request==0xFF);
    set(raw,25,false);lx_input_scan(&s,raw,8000);lx_input_scan(&s,raw,13000);
    CHECK(s.mode_request==0xFF && s.report.keys[0]==0);
    /* V1 魔改硬件将 F8..F11 在移位寄存器上的连接顺序反转。 */
    const uint8_t v1_top[]={0x44,0x43,0x42,0x41}; /* bits 8..11 -> F11,F10,F9,F8 */
    for(unsigned i=0;i<4;i++) {
        lx_input_init(&s,false);lx_input_set_v1_top_row(&s,true);
        memset(raw,0xff,sizeof(raw));set(raw,8+i,true);
        lx_input_scan(&s,raw,1000);lx_input_scan(&s,raw,6000);
        CHECK(s.report.keys[0]==v1_top[i] && s.report.keys[1]==0);
    }
    /* Asymmetric eager-press + defer-release debounce and 10-key NKRO bitmap check. */
    lx_input_init(&s,false); lx_input_set_eager_press(&s,true); memset(raw,0xff,sizeof(raw));
    set(raw,52,true);
    CHECK(lx_input_scan(&s,raw,1000) && s.report.keys[0]==4 && (s.nkro_report.bits[0]&(1u<<4)));
    set(raw,52,false); CHECK(!lx_input_scan(&s,raw,2000)); /* bounce during press suppressed */
    CHECK(!lx_input_scan(&s,raw,6999)); /* defer release not yet 5ms */
    CHECK(lx_input_scan(&s,raw,7000) && s.report.keys[0]==0 && !(s.nkro_report.bits[0]&(1u<<4)));
    set(raw,52,true); CHECK(!lx_input_scan(&s,raw,9000)); /* release bounce locked out <5ms */
    CHECK(lx_input_scan(&s,raw,12000) && s.report.keys[0]==4); /* after lockout, eager press fires */
    /* 8 simultaneous ordinary keys: 6KRO enters ErrorRollOver while NKRO bitmap preserves all 8. */
    lx_input_init(&s,false); lx_input_set_eager_press(&s,true); memset(raw,0xff,sizeof(raw));
    for(unsigned bit=28;bit<36;bit++) set(raw,bit,true);
    CHECK(lx_input_scan(&s,raw,1000) && s.report.keys[0]==1);
    for(unsigned bit=28;bit<36;bit++) {
        uint8_t u=usage[bit];
        CHECK((s.nkro_report.bits[u/8u]&(1u<<(u%8u)))!=0);
    }
    /* FN+Q/W/E KVM direct BLE slot request without leaking Q/W/E. */
    lx_input_init(&s,false); lx_input_set_eager_press(&s,true); memset(raw,0xff,sizeof(raw));
    set(raw,69,true); set(raw,28,true); /* Fn + Q */
    CHECK(!lx_input_scan(&s,raw,1000) && s.ble_slot_request==0 && s.report.keys[0]==0);
#undef CHECK
    return failures;
}
