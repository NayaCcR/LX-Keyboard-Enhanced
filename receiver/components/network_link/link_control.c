#include <string.h>
#include "link_control.h"
#include "network_link.h"
#include "bringup_usb.h"
#include "esp_mac.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"
#include "freertos/idf_additions.h"

typedef struct { unsigned route;uint8_t type;uint16_t length;uint32_t sequence,session;uint8_t data[32]; } message_t;
static QueueHandle_t s_rx;
static portMUX_TYPE s_lock=portMUX_INITIALIZER_UNLOCKED;
static bool s_receiver,s_out_valid,s_pending;
static uint8_t s_mode;
static message_t s_out,s_request;
static int64_t s_out_until,s_request_until;
static uint8_t s_audio_level;
static int64_t s_audio_at;
static unsigned s_ripple_base_pct=10;
static unsigned s_ripple_radius=10;
static unsigned s_ripple_hue_shift=30;
static unsigned s_spectrum_dir;
static uint8_t s_bands[8];
static int64_t s_bands_at;
static void (*s_stats_handler)(const uint8_t values[3]);
static void (*s_palette_set)(unsigned slot,const uint8_t rgb[3]);
static bool (*s_palette_get)(unsigned slot,uint8_t rgb[3]);
void link_control_set_stats_handler(void (*handler)(const uint8_t values[3])) { s_stats_handler=handler; }
void link_control_set_mode(uint8_t mode)
{
    portENTER_CRITICAL(&s_lock);s_mode=mode;portEXIT_CRITICAL(&s_lock);
}
void link_control_set_palette_handlers(void (*set)(unsigned slot,const uint8_t rgb[3]),
    bool (*get)(unsigned slot,uint8_t rgb[3])) { s_palette_set=set;s_palette_get=get; }
unsigned link_control_band(unsigned index)
{
    if(index>=8) return 0;
    int64_t now=esp_timer_get_time(),at;uint8_t value;
    portENTER_CRITICAL(&s_lock);value=s_bands[index];at=s_bands_at;portEXIT_CRITICAL(&s_lock);
    int64_t age=now-at;
    if(age<0 || age>200000) return 0;
    return (unsigned)value*(unsigned)(200000-age)/200000;
}
unsigned link_control_spectrum_dir(void)
{
    portENTER_CRITICAL(&s_lock);unsigned value=s_spectrum_dir;portEXIT_CRITICAL(&s_lock);return value;
}
unsigned link_control_ripple_hue_shift(void)
{
    portENTER_CRITICAL(&s_lock);unsigned value=s_ripple_hue_shift;portEXIT_CRITICAL(&s_lock);return value;
}
unsigned link_control_ripple_radius(void)
{
    portENTER_CRITICAL(&s_lock);unsigned value=s_ripple_radius;portEXIT_CRITICAL(&s_lock);return value;
}
unsigned link_control_ripple_base_pct(void)
{
    portENTER_CRITICAL(&s_lock);unsigned value=s_ripple_base_pct;portEXIT_CRITICAL(&s_lock);return value;
}
unsigned link_control_audio_level(void)
{
    int64_t now=esp_timer_get_time(),at;
    uint8_t level;
    portENTER_CRITICAL(&s_lock);level=s_audio_level;at=s_audio_at;portEXIT_CRITICAL(&s_lock);
    int64_t age=now-at;
    if(age<0 || age>300000) return 0;
    return (unsigned)level*(unsigned)(300000-age)/300000;
}

esp_err_t link_control_apply(const uint8_t *data,size_t length,uint8_t reply[10])
{
    esp_err_t result=ESP_OK;
    bool custom_reply=false;
    uint8_t mac[6];esp_read_mac(mac,ESP_MAC_WIFI_STA);
    if(s_receiver) result=ESP_ERR_NOT_SUPPORTED;
    else if(length && data[0]==33) {
        /* GPU may be 0xFF to mean "no sample"; CPU/RAM stay 0..100. */
        if(length!=10 || data[1]>100 || data[3]>100 || (data[2]>100 && data[2]!=0xFF)) result=ESP_ERR_INVALID_ARG;
        else if(memcmp(data+4,mac,6)) result=ESP_ERR_INVALID_STATE;
        else if(!s_stats_handler) result=ESP_ERR_NOT_SUPPORTED;
        else s_stats_handler(data+1); /* Latest-value queue; never block HID or BLE callbacks. */
    }
    else if(length>=2 && data[0]==34) {
        /* 电脑端音乐电平与律动/频谱参数（来自清秋）：仅更新动态电平与渲染参数，不写 NVS。 */
        portENTER_CRITICAL(&s_lock);
        s_audio_level=data[1];s_audio_at=esp_timer_get_time();
        if(length>=3 && data[2]<=40) s_ripple_base_pct=data[2];
        if(length>=4 && data[3]>=4 && data[3]<=20) s_ripple_radius=data[3];
        if(length>=5 && data[4]<=180) s_ripple_hue_shift=data[4];
        if(length>=6 && data[5]<=1) s_spectrum_dir=data[5];
        portEXIT_CRITICAL(&s_lock);
    }
    else if(length==5 && data[0]==36) {
        /* 电量条 7 色调色板单槽写入（来自清秋）：slot 0..6。 */
        if(!s_palette_set || data[1]>=7) result=ESP_ERR_INVALID_ARG;
        else s_palette_set(data[1],data+2);
    }
    else if(length==2 && data[0]==37) {
        /* 电量条 7 色调色板三槽读取（来自清秋）：返回 first + 3 槽 RGB 共 10 字节。 */
        if(!s_palette_get || data[1]>=7) result=ESP_ERR_INVALID_ARG;
        else {
            unsigned first=data[1];
            reply[0]=(uint8_t)first;
            custom_reply=true;
            for(unsigned k=0;k<3;k++) {
                uint8_t rgb[3]={0,0,0};
                if(first+k<7) s_palette_get(first+k,rgb);
                memcpy(reply+1+k*3,rgb,3);
            }
        }
    }
    else if(length==9 && data[0]==35) {
        /* 8 段频谱电平。 */
        portENTER_CRITICAL(&s_lock);
        memcpy(s_bands,data+1,8);s_bands_at=esp_timer_get_time();
        portEXIT_CRITICAL(&s_lock);
    }
    else if(length) result=network_apply_mode(data,length);
    if(!custom_reply) {
        memset(reply,0,10);reply[0]=result;reply[1]=result>>8;
        reply[2]=s_mode;reply[3]=network_target_pc();
        memcpy(reply+4,mac,6);
    }
    return result;
}
static void usb_error(const message_t *request,esp_err_t error)
{
    uint8_t status[2]={(uint8_t)error,(uint8_t)(error>>8)};
    bringup_usb_packet(LX_MSG_CONTROL_REPLY,request->sequence,status,2);
}
void link_control_receive(unsigned route,const lx_packet_t *packet)
{
    if(!s_rx || packet->length>32 ||
       (packet->type!=LX_MSG_CONTROL && packet->type!=LX_MSG_CONTROL_REPLY)) return;
    message_t item={.route=route,.type=packet->type,.sequence=packet->sequence,.session=packet->session,.length=packet->length};
    if(item.length) memcpy(item.data,packet->payload,item.length);
    xQueueSend(s_rx,&item,0); /* Never block USB, Wi-Fi, or the radio callback. */
}
void link_control_forward(unsigned route,const lx_packet_t *packet)
{
    message_t request={.route=route,.type=LX_MSG_CONTROL,.sequence=packet->sequence,.session=packet->session,.length=packet->length};
    if(!s_receiver || packet->length>32 || !route) { usb_error(&request,ESP_ERR_INVALID_STATE);return; }
    if(request.length) memcpy(request.data,packet->payload,request.length);
    portENTER_CRITICAL(&s_lock);
    bool accept=!s_pending && !s_out_valid;
    if(accept) {
        s_request=s_out=request;s_pending=s_out_valid=true;
        s_request_until=s_out_until=esp_timer_get_time()+1000000;
    }
    portEXIT_CRITICAL(&s_lock);
    if(!accept) usb_error(&request,ESP_ERR_INVALID_STATE);
}
size_t link_control_take(unsigned route,uint8_t bytes[LX_PACKET_MAX])
{
    message_t item;
    portENTER_CRITICAL(&s_lock);
    if(s_out_valid && esp_timer_get_time()>=s_out_until) s_out_valid=false;
    bool take=s_out_valid && s_out.route==route;
    if(take) { item=s_out;s_out_valid=false; }
    portEXIT_CRITICAL(&s_lock);
    return take?lx_packet_encode(bytes,LX_PACKET_MAX,item.type,item.sequence,item.session,item.data,item.length):0;
}
void link_control_drop(unsigned route)
{
    portENTER_CRITICAL(&s_lock);
    if(s_out_valid && s_out.route==route) s_out_valid=false;
    if(s_pending && s_request.route==route) s_request_until=0;
    portEXIT_CRITICAL(&s_lock);
}
static void control_task(void *arg)
{
    (void)arg;
    while(1) {
        message_t item;
        if(xQueueReceive(s_rx,&item,pdMS_TO_TICKS(10))==pdTRUE) {
            if(s_receiver && item.type==LX_MSG_CONTROL_REPLY) {
                portENTER_CRITICAL(&s_lock);
                bool match=s_pending && item.route==s_request.route && item.sequence==s_request.sequence && item.session==s_request.session;
                if(match) s_pending=false;
                portEXIT_CRITICAL(&s_lock);
                if(match) bringup_usb_packet(item.type,item.sequence,item.data,item.length);
            } else if(!s_receiver && item.type==LX_MSG_CONTROL) {
                bool route_ok=(item.route==LX_CONTROL_USB && (s_mode==0 || bringup_usb_cdc_active())) ||
                    (item.route==LX_CONTROL_RADIO && s_mode==3) || (item.route==LX_CONTROL_WIFI && s_mode==2);
                portENTER_CRITICAL(&s_lock);bool room=!s_out_valid;portEXIT_CRITICAL(&s_lock);
                if(route_ok && room) {
                    uint8_t reply[10];link_control_apply(item.data,item.length,reply);
                    if(item.route==LX_CONTROL_USB) bringup_usb_packet(LX_MSG_CONTROL_REPLY,item.sequence,reply,sizeof(reply));
                    else {
                        memcpy(item.data,reply,sizeof(reply));item.length=sizeof(reply);item.type=LX_MSG_CONTROL_REPLY;
                        portENTER_CRITICAL(&s_lock);s_out=item;s_out_valid=true;s_out_until=esp_timer_get_time()+1000000;portEXIT_CRITICAL(&s_lock);
                    }
                }
            }
        }
        portENTER_CRITICAL(&s_lock);
        bool timeout=s_pending && esp_timer_get_time()>=s_request_until;
        if(timeout) { item=s_request;s_pending=false;s_out_valid=false; }
        portEXIT_CRITICAL(&s_lock);
        if(timeout) usb_error(&item,ESP_ERR_TIMEOUT);
    }
}
esp_err_t link_control_start(bool receiver,uint8_t mode)
{
    s_receiver=receiver;s_mode=mode;s_rx=xQueueCreate(2,sizeof(message_t));
    if(!s_rx) return ESP_ERR_NO_MEM;
#if CONFIG_SPIRAM_FETCH_INSTRUCTIONS && CONFIG_SPIRAM_RODATA
    return xTaskCreatePinnedToCoreWithCaps(control_task,"link_control",3072,NULL,3,NULL,0,
        MALLOC_CAP_SPIRAM|MALLOC_CAP_8BIT)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
#else
    return xTaskCreatePinnedToCore(control_task,"link_control",3072,NULL,3,NULL,0)==pdPASS?ESP_OK:ESP_ERR_NO_MEM;
#endif
}
