#pragma once
#include "esp_err.h"
#include "lx_protocol.h"
enum { LX_CONTROL_USB=1,LX_CONTROL_RADIO=2,LX_CONTROL_WIFI=3 };
esp_err_t link_control_start(bool receiver,uint8_t mode);
void link_control_set_mode(uint8_t mode);
/* Empty reads identity; 32 changes mode; 33 submits CPU/GPU/RAM + target MAC. */
void link_control_set_stats_handler(void (*handler)(const uint8_t values[3]));
esp_err_t link_control_apply(const uint8_t *data,size_t length,uint8_t reply[10]);
/* 电脑推送的音乐电平（0..255），超过 300ms 无数据自动衰减到 0。 */
unsigned link_control_audio_level(void);
/* 音乐涟漪的底色亮度百分比（0..40），由上位机随电平一起下发。 */
unsigned link_control_ripple_base_pct(void);
/* 区域涟漪半径（半键单位，4..20），由上位机下发。 */
unsigned link_control_ripple_radius(void);
/* 区域涟漪相对选定颜色的色相偏移（度，0..180）。 */
unsigned link_control_ripple_hue_shift(void);
/* 频谱方向（来自清秋）：0=默认左到右/镜像，1=反向翻转。 */
unsigned link_control_spectrum_dir(void);
/* 电量条 7 色调色板（来自清秋）：op 36 写单槽，op 37 读连续三槽。 */
void link_control_set_palette_handlers(void (*set)(unsigned slot,const uint8_t rgb[3]),
    bool (*get)(unsigned slot,uint8_t rgb[3]));
/* 8 段频谱电平（0..255），超过 200ms 无数据自动衰减。 */
unsigned link_control_band(unsigned index);
void link_control_receive(unsigned route,const lx_packet_t *packet);
void link_control_forward(unsigned route,const lx_packet_t *packet);
size_t link_control_take(unsigned route,uint8_t bytes[LX_PACKET_MAX]);
void link_control_drop(unsigned route);
