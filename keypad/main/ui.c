#include "ui.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "audio_codec.h"
#include "board_pins.h"
#include "c6_ctrl.h"
#include "esp_app_desc.h"
#include "esp_cache.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lcd_panel_rgb.h"
#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "lcd_ili9806.h"
#include "macro.h"
#include "pc_stats.h"
#include "power.h"
#include "settings.h"
#include "spectrum.h"
#include "storage.h"
#include "touch_gt911.h"
#include "ui_font_cn.h"
#include "usb_hid.h"
#include "usb_monitor.h"
#include "usb_msc.h"
#include "usb_role.h"
#include "voice_ai.h"
#include "weather.h"
#include "web_server.h"
#include "wifi_manager.h"

static const char *TAG = "ui";

/* ------------------------------ 颜色 ------------------------------ */
#define C_BG       0x0841
#define C_BG2      0x10A2
#define C_PANEL    0x18E3
#define C_PANEL2   0x2145
#define C_LINE     0x3186
#define C_TEXT     0xFFFF
#define C_DIM      0x8410
#define C_ACCENT   0x05FF
#define C_GREEN    0x07E0
#define C_RED      0xF800
#define C_YELLOW   0xFFE0
#define C_BLUE     0x04FF
#define C_ORANGE   0xFD20

typedef enum {
    SC_HOME = 0,
    SC_AI,
    SC_LIGHT,
    SC_PC,
    SC_SETTINGS,
    SC_HUB,
    SC_KEYPAD,
    SC_MUSIC,
    SC_COUNT,
} ui_screen_t;

typedef struct { int x, y, w, h; } rct_t;

static esp_lcd_panel_handle_t s_panel;
static uint16_t *s_fbs[2];       /* 双帧缓冲：一个是屏幕正在扫描的，一个是后台绘制缓冲 */
static uint16_t *s_fb;           /* 当前后台绘制缓冲 */
static int s_draw_fb;            /* 后台缓冲索引 */
static volatile bool s_dirty;    /* 有触摸/交互，需要立即刷新 */
static uint16_t *s_bg;
static volatile bool s_bg_reload;
static void ui_bg_load(void);
static ui_screen_t s_screen = SC_HOME;
static bool s_touch_down;
static int s_drag;   /* 0=无, 1=亮度, 2=色相, 3=灵敏度, 4=背光, 5=音量 */
static TickType_t s_power_confirm_until;

/* 语音文本由语音任务更新，渲染前先复制到这几个 UI 专用缓冲区 */
static char s_v_state[64];
static char s_v_user[320];
static char s_v_reply[1024];

static inline uint16_t rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return (uint16_t)(((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3));
}

static inline bool in_rct(rct_t r, int x, int y)
{
    return x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h;
}

/* ------------------------------ 绘图 ------------------------------ */
static void fill_rect(int x, int y, int w, int h, uint16_t color)
{
    if (s_fb == NULL) {
        return;
    }
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > LCD_H_RES) { w = LCD_H_RES - x; }
    if (y + h > LCD_V_RES) { h = LCD_V_RES - y; }
    if (w <= 0 || h <= 0) {
        return;
    }
    for (int row = 0; row < h; row++) {
        uint16_t *dst = s_fb + (size_t)(y + row) * LCD_H_RES + x;
        for (int col = 0; col < w; col++) {
            dst[col] = color;
        }
    }
}

static void draw_frame(rct_t r, uint16_t color, int thickness)
{
    fill_rect(r.x, r.y, r.w, thickness, color);
    fill_rect(r.x, r.y + r.h - thickness, r.w, thickness, color);
    fill_rect(r.x, r.y, thickness, r.h, color);
    fill_rect(r.x + r.w - thickness, r.y, thickness, r.h, color);
}

static void fill_circle(int cx, int cy, int radius, uint16_t color)
{
    for (int dy = -radius; dy <= radius; dy++) {
        int dx = (int)sqrtf((float)(radius * radius - dy * dy));
        fill_rect(cx - dx, cy + dy, dx * 2 + 1, 1, color);
    }
}

static const char *utf8_next(const char *s, uint32_t *cp)
{
    const uint8_t *p = (const uint8_t *)s;
    if (p[0] < 0x80) {
        *cp = p[0];
        return s + 1;
    }
    if ((p[0] & 0xE0) == 0xC0 && p[1]) {
        *cp = ((p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        return s + 2;
    }
    if ((p[0] & 0xF0) == 0xE0 && p[1] && p[2]) {
        *cp = ((p[0] & 0x0F) << 12) | ((p[1] & 0x3F) << 6) | (p[2] & 0x3F);
        return s + 3;
    }
    if ((p[0] & 0xF8) == 0xF0 && p[1] && p[2] && p[3]) {
        *cp = ((p[0] & 0x07) << 18) | ((p[1] & 0x3F) << 12) |
              ((p[2] & 0x3F) << 6) | (p[3] & 0x3F);
        return s + 4;
    }
    *cp = '?';
    return s + 1;
}

static void draw_glyph(int x, int y, uint32_t cp, uint16_t color, int scale)
{
    const uint8_t *bmp = NULL;
    int w = 0, h = 0;
    if (!ui_font_get(cp, &bmp, &w, &h)) {
        if (cp == ' ') {
            return;
        }
        cp = '?';
        if (!ui_font_get(cp, &bmp, &w, &h)) {
            return;
        }
    }

    int stride = (w + 7) / 8;
    for (int row = 0; row < h; row++) {
        const uint8_t *line = bmp + row * stride;
        int col = 0;
        while (col < w) {
            while (col < w && !(line[col / 8] & (0x80 >> (col % 8)))) {
                col++;
            }
            int start = col;
            while (col < w && (line[col / 8] & (0x80 >> (col % 8)))) {
                col++;
            }
            if (col > start) {
                fill_rect(x + start * scale, y + row * scale,
                          (col - start) * scale, scale, color);
            }
        }
    }
}

static int text_width(const char *s, int scale)
{
    int w = 0;
    uint32_t cp;
    while (*s) {
        s = utf8_next(s, &cp);
        w += (cp < 0x80 ? 8 : 16) * scale;
    }
    return w;
}

static int draw_text(int x, int y, const char *s, uint16_t color, int scale)
{
    uint32_t cp;
    while (*s) {
        s = utf8_next(s, &cp);
        if (cp == '\n') {
            continue;
        }
        draw_glyph(x, y, cp, color, scale);
        x += (cp < 0x80 ? 8 : 16) * scale;
        if (x > LCD_H_RES) {
            break;
        }
    }
    return x;
}

static void draw_text_center(int cx, int y, const char *s, uint16_t color, int scale)
{
    draw_text(cx - text_width(s, scale) / 2, y, s, color, scale);
}

static void draw_text_wrap(int x, int y, int max_w, const char *s, uint16_t color,
                           int scale, int max_lines)
{
    int cx = x;
    int line = 0;
    uint32_t cp;
    while (*s && line < max_lines) {
        const char *next = utf8_next(s, &cp);
        if (cp == '\n') {
            cx = x;
            y += 18 * scale;
            line++;
            s = next;
            continue;
        }
        int gw = (cp < 0x80 ? 8 : 16) * scale;
        if (cx + gw > x + max_w) {
            cx = x;
            y += 18 * scale;
            line++;
            if (line >= max_lines) {
                break;
            }
        }
        draw_glyph(cx, y, cp, color, scale);
        cx += gw;
        s = next;
    }
}

/* ------------------------------ 控件 ------------------------------ */
static void draw_button(rct_t r, const char *label, bool active, uint16_t accent)
{
    fill_rect(r.x, r.y, r.w, r.h, active ? accent : C_PANEL);
    draw_frame(r, active ? accent : C_LINE, 2);
    int scale = 1;
    if (text_width(label, 1) > r.w - 12) {
        scale = 1;
    }
    draw_text_center(r.x + r.w / 2, r.y + (r.h - 16) / 2, label,
                     active ? 0x0000 : C_TEXT, scale);
}

static void draw_slider(rct_t r, const char *label, int value, const char *value_text,
                        uint16_t color)
{
    draw_text(r.x, r.y - 22, label, C_DIM, 1);
    if (value_text) {
        draw_text(r.x + r.w - text_width(value_text, 1), r.y - 22, value_text, C_DIM, 1);
    }
    fill_rect(r.x, r.y + r.h / 2 - 3, r.w, 6, C_PANEL2);
    int w = r.w * value / 100;
    if (w < 6) w = 6;
    fill_rect(r.x, r.y + r.h / 2 - 3, w, 6, color);
    fill_circle(r.x + w, r.y + r.h / 2, 10, color);
}

static void draw_bar(int x, int y, int w, int h, int percent, const char *label,
                     const char *value, uint16_t color)
{
    draw_text(x, y, label, C_DIM, 1);
    if (value) {
        draw_text(x + w - text_width(value, 1), y, value, C_DIM, 1);
    }
    fill_rect(x, y + 20, w, h, C_PANEL2);
    int vw = w * percent / 100;
    if (vw < 2) vw = 2;
    if (vw > w) vw = w;
    fill_rect(x, y + 20, vw, h, color);
}

/* ------------------------------ 图标 ------------------------------ */
static void draw_wifi(int cx, int cy, bool ok)
{
    uint16_t c = ok ? C_GREEN : C_DIM;
    for (int r = 4; r <= 16; r += 6) {
        for (int deg = 220; deg <= 320; deg += 3) {
            float a = (float)deg * 3.14159f / 180.0f;
            int x = cx + (int)(r * cosf(a));
            int y = cy + (int)(r * sinf(a));
            fill_rect(x - 1, y - 1, 2, 2, c);
        }
    }
    fill_rect(cx - 2, cy + 12, 4, 4, c);
}

static void draw_battery(int x, int y, int pct)
{
    draw_frame((rct_t){x, y, 34, 16}, C_DIM, 2);
    fill_rect(x + 34, y + 5, 3, 6, C_DIM);
    if (pct < 0) {
        draw_text(x + 5, y - 1, "-", C_DIM, 1);
        return;
    }
    int w = 30 * (pct > 100 ? 100 : pct) / 100;
    uint16_t c = pct > 30 ? C_GREEN : C_RED;
    fill_rect(x + 2, y + 2, w, 12, c);
}

static void draw_mic(int cx, int cy, uint16_t c)
{
    fill_rect(cx - 7, cy - 18, 14, 22, c);
    fill_circle(cx, cy + 4, 7, c);
    fill_rect(cx - 24, cy + 2, 4, 10, c);
    fill_rect(cx + 20, cy + 2, 4, 10, c);
    fill_rect(cx - 24, cy + 10, 48, 4, c);
}

/* ------------------------------ 状态栏 ------------------------------ */
static void draw_status_bar(void)
{
    fill_rect(0, 0, LCD_H_RES, 28, C_PANEL);

    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char tbuf[16] = "--:--";
    if (tm.tm_year > 120) {
        strftime(tbuf, sizeof(tbuf), "%H:%M", &tm);
    }
    draw_text(12, 6, tbuf, C_TEXT, 1);

    if (tm.tm_year > 120) {
        char dbuf[32];
        strftime(dbuf, sizeof(dbuf), "%m-%d", &tm);
        draw_text(70, 6, dbuf, C_DIM, 1);
    }

    bool wifi = wifi_manager_connected();
    draw_wifi(392, 12, wifi);
    if (wifi) {
        char rssi[16];
        snprintf(rssi, sizeof(rssi), "%d", wifi_manager_rssi());
        draw_text(414, 6, rssi, C_DIM, 1);
    }

    draw_battery(438, 7, c6_ctrl_battery_percent());
}

/* ------------------------------ 底部导航 ------------------------------ */
static rct_t nav_rect(int i)
{
    return (rct_t){ i * (LCD_H_RES / 5), LCD_V_RES - 64, LCD_H_RES / 5, 64 };
}

static void draw_nav(void)
{
    static const char *labels[5] = {"主页", "语音", "灯光", "电脑", "设置"};
    fill_rect(0, LCD_V_RES - 64, LCD_H_RES, 64, C_PANEL);
    fill_rect(0, LCD_V_RES - 64, LCD_H_RES, 2, C_LINE);
    for (int i = 0; i < 5; i++) {
        rct_t r = nav_rect(i);
        bool active = ((int)s_screen == i) ||
                      (i == 0 && s_screen == SC_HUB) ||
                      (i == 3 && s_screen == SC_MUSIC) ||
                      (i == 1 && s_screen == SC_KEYPAD);
        uint16_t c = active ? C_ACCENT : C_DIM;
        if (active) {
            fill_rect(r.x + 20, r.y + 4, r.w - 40, 3, C_ACCENT);
        }
        draw_text_center(r.x + r.w / 2, r.y + 20, labels[i], c, 1);
    }
}

/* ------------------------------ 页面：主页 ------------------------------ */
static rct_t home_quick_rect(int i)
{
    return (rct_t){ 12 + i * 116, 684, 108, 90 };
}

static void draw_home(void)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    char buf[64];

    if (tm.tm_year > 120) {
        strftime(buf, sizeof(buf), "%H:%M", &tm);
    } else {
        strlcpy(buf, "--:--", sizeof(buf));
    }
    draw_text_center(LCD_H_RES / 2, 44, buf, C_TEXT, 4);

    if (tm.tm_year > 120) {
        static const char *week[] = {"日", "一", "二", "三", "四", "五", "六"};
        snprintf(buf, sizeof(buf), "%d年%d月%d日 星期%s", tm.tm_year + 1900,
                 tm.tm_mon + 1, tm.tm_mday, week[tm.tm_wday]);
        draw_text_center(LCD_H_RES / 2, 116, buf, C_DIM, 1);
    }

    /* 天气卡片 */
    rct_t wc = {12, 150, 456, 108};
    fill_rect(wc.x, wc.y, wc.w, wc.h, C_PANEL);
    draw_frame(wc, C_LINE, 2);
    weather_info_t wi;
    weather_get(&wi);
    draw_text(wc.x + 16, wc.y + 12, "天气", C_DIM, 1);
    if (wi.valid) {
        snprintf(buf, sizeof(buf), "%.0f°C", wi.temperature);
        draw_text(wc.x + 16, wc.y + 34, buf, C_TEXT, 3);
        draw_text(wc.x + 150, wc.y + 34, wi.desc, C_ACCENT, 2);
        draw_text(wc.x + 150, wc.y + 68, wi.city, C_DIM, 1);
        snprintf(buf, sizeof(buf), "湿度 %.0f%%  风速 %.0fkm/h", wi.humidity, wi.wind_kmh);
        draw_text(wc.x + 260, wc.y + 70, buf, C_DIM, 1);
    } else {
        draw_text(wc.x + 16, wc.y + 50, wifi_manager_connected() ? "正在获取天气..." : "未连接网络", C_DIM, 2);
    }

    /* PC 负载卡片 */
    rct_t pc = {12, 270, 456, 108};
    fill_rect(pc.x, pc.y, pc.w, pc.h, C_PANEL);
    draw_frame(pc, C_LINE, 2);
    draw_text(pc.x + 16, pc.y + 10, "电脑负载", C_DIM, 1);
    pc_stats_t st;
    pc_stats_get(&st);
    snprintf(buf, sizeof(buf), "CPU %d%%", (int)st.cpu_usage);
    draw_bar(pc.x + 16, pc.y + 34, 200, 10, (int)st.cpu_usage, buf, NULL, C_GREEN);
    snprintf(buf, sizeof(buf), "内存 %d%%", (int)st.mem_usage);
    draw_bar(pc.x + 240, pc.y + 34, 200, 10, (int)st.mem_usage, buf, NULL, C_BLUE);
    snprintf(buf, sizeof(buf), "GPU %d%%", (int)st.gpu_usage);
    draw_bar(pc.x + 16, pc.y + 74, 200, 10, (int)st.gpu_usage, buf, NULL, C_ORANGE);
    snprintf(buf, sizeof(buf), "CPU %d°C  GPU %d°C", st.cpu_temp, st.gpu_temp);
    draw_text(pc.x + 240, pc.y + 78, buf, C_DIM, 1);

    /* 语音卡片 */
    rct_t ai = {12, 390, 456, 150};
    fill_rect(ai.x, ai.y, ai.w, ai.h, C_PANEL);
    draw_frame(ai, C_LINE, 2);
    draw_text(ai.x + 16, ai.y + 10, "语音助手", C_DIM, 1);
    voice_copy_state_text(s_v_state, sizeof(s_v_state));
    voice_copy_last_reply(s_v_reply, sizeof(s_v_reply));
    draw_text(ai.x + 120, ai.y + 10, s_v_state, C_ACCENT, 1);
    const char *reply = s_v_reply;
    if (reply[0]) {
        draw_text_wrap(ai.x + 16, ai.y + 36, ai.w - 32, reply, C_TEXT, 1, 6);
    } else {
        draw_text(ai.x + 16, ai.y + 50, "点击底部「语音」开始对话", C_DIM, 1);
    }

    /* USB 卡片 */
    rct_t usb = {12, 552, 456, 110};
    fill_rect(usb.x, usb.y, usb.w, usb.h, C_PANEL);
    draw_frame(usb, C_LINE, 2);
    draw_text(usb.x + 16, usb.y + 10, "无线 HUB", C_DIM, 1);
    snprintf(buf, sizeof(buf), "USB 设备 %d 个", usb_monitor_device_count());
    draw_text(usb.x + 16, usb.y + 38, buf, C_TEXT, 2);
    if (usb_msc_mounted()) {
        snprintf(buf, sizeof(buf), "%s  %.1fGB", usb_msc_name(),
                 (double)usb_msc_total_bytes() / (1024.0 * 1024.0 * 1024.0));
        draw_text(usb.x + 16, usb.y + 78, buf, C_GREEN, 1);
    } else {
        draw_text(usb.x + 16, usb.y + 78, wifi_manager_connected() ? "U 盘未挂载" : "未连接网络", C_DIM, 1);
    }

    /* 快捷按钮 */
    static const char *quick[4] = {"HUB 设备", "小键盘", "音乐", "语音"};
    for (int i = 0; i < 4; i++) {
        draw_button(home_quick_rect(i), quick[i], false, C_ACCENT);
    }
}

/* ------------------------------ 页面：语音 ------------------------------ */
static rct_t ai_mic_rect(void)
{
    return (rct_t){ LCD_H_RES / 2 - 70, 620, 140, 140 };
}

static void draw_ai(void)
{
    fill_rect(0, 28, LCD_H_RES, 30, C_BG);
    draw_text(20, 36, "语音助手", C_TEXT, 2);
    voice_copy_state_text(s_v_state, sizeof(s_v_state));
    voice_copy_last_user(s_v_user, sizeof(s_v_user));
    voice_copy_last_reply(s_v_reply, sizeof(s_v_reply));
    draw_text(440 - text_width(s_v_state, 1), 40, s_v_state, C_ACCENT, 1);

    rct_t u = {12, 80, 456, 100};
    fill_rect(u.x, u.y, u.w, u.h, C_PANEL);
    draw_text(u.x + 12, u.y + 8, "你说", C_DIM, 1);
    const char *user = s_v_user;
    draw_text_wrap(u.x + 12, u.y + 32, u.w - 24, user[0] ? user : "（还没有说话）", C_TEXT, 1, 4);

    rct_t a = {12, 196, 456, 380};
    fill_rect(a.x, a.y, a.w, a.h, C_PANEL);
    draw_text(a.x + 12, a.y + 8, "助手", C_DIM, 1);
    const char *reply = s_v_reply;
    draw_text_wrap(a.x + 12, a.y + 32, a.w - 24, reply[0] ? reply : "按住下方麦克风开始说话", C_TEXT, 1, 18);

    voice_state_t st = voice_get_state();
    uint16_t c = (st == VOICE_LISTENING) ? C_RED : (st == VOICE_SPEAKING ? C_GREEN : C_ACCENT);
    rct_t m = ai_mic_rect();
    fill_circle(m.x + m.w / 2, m.y + m.h / 2, 66, c);
    draw_mic(m.x + m.w / 2, m.y + m.h / 2 - 4, 0x0000);
    const char *hint = (st == VOICE_LISTENING) ? "点击结束" : "点击说话";
    draw_text_center(LCD_H_RES / 2, m.y + m.h + 10, hint, C_DIM, 1);

    draw_text(20, 610, "提示：也可以在网页/上位机输入文字对话", C_DIM, 1);
}

/* ------------------------------ 页面：灯光 ------------------------------ */
static rct_t light_mode_rect(int i)
{
    int col = i % 3, row = i / 3;
    return (rct_t){ 12 + col * 156, 56 + row * 82, 148, 68 };
}

static rct_t light_slider_rect(int i)
{
    return (rct_t){ 24, 280 + i * 96, 432, 40 };
}

static void draw_light(void)
{
    draw_text(20, 32, "键盘灯光", C_TEXT, 2);
    static const char *modes[6] = {"关闭", "常亮", "呼吸", "彩虹", "频谱", "波浪"};
    const app_config_t *cfg = settings_get();
    for (int i = 0; i < 6; i++) {
        draw_button(light_mode_rect(i), modes[i], cfg->led_mode == i, C_ACCENT);
    }

    char val[16];
    snprintf(val, sizeof(val), "%d%%", cfg->led_brightness);
    draw_slider(light_slider_rect(0), "亮度", cfg->led_brightness, val, C_YELLOW);
    snprintf(val, sizeof(val), "%d", cfg->led_hue);
    draw_slider(light_slider_rect(1), "色相", cfg->led_hue, val, rgb(0, 200, 255));
    snprintf(val, sizeof(val), "%d%%", cfg->led_sensitivity);
    draw_slider(light_slider_rect(2), "拾音灵敏度", cfg->led_sensitivity, val, C_GREEN);

    draw_text(24, 566, "频谱预览", C_DIM, 1);
    float bands[SPECTRUM_BANDS];
    spectrum_get_bands(bands);
    for (int i = 0; i < SPECTRUM_BANDS; i++) {
        int x = 24 + i * 27;
        int h = (int)(bands[i] * 100);
        fill_rect(x, 690 - h, 20, h, rgb(0, 180, 255));
    }
    fill_rect(24, 690, 432, 2, C_LINE);

    char info[64];
    snprintf(info, sizeof(info), "灯珠数量 %u（可在网页修改）", cfg->led_count);
    draw_text(24, 706, info, C_DIM, 1);
}

/* ------------------------------ 页面：电脑 ------------------------------ */
static rct_t pc_media_rect(int i)
{
    return (rct_t){ 24 + i * 148, 610, 132, 74 };
}

static void draw_pc(void)
{
    draw_text(20, 32, "电脑状态", C_TEXT, 2);
    pc_stats_t st;
    pc_stats_get(&st);
    char buf[64];

    snprintf(buf, sizeof(buf), "%d%%", (int)st.cpu_usage);
    draw_bar(24, 80, 432, 14, (int)st.cpu_usage, "CPU 占用", buf, C_GREEN);
    snprintf(buf, sizeof(buf), "%d%%  %d/%dMB", (int)st.mem_usage, st.mem_used_mb, st.mem_total_mb);
    draw_bar(24, 150, 432, 14, (int)st.mem_usage, "内存", buf, C_BLUE);
    snprintf(buf, sizeof(buf), "%d%%", (int)st.gpu_usage);
    draw_bar(24, 220, 432, 14, (int)st.gpu_usage, "GPU 占用", buf, C_ORANGE);

    fill_rect(24, 300, 432, 100, C_PANEL);
    snprintf(buf, sizeof(buf), "CPU 温度  %d°C", st.cpu_temp);
    draw_text(40, 318, buf, C_TEXT, 2);
    snprintf(buf, sizeof(buf), "GPU 温度  %d°C", st.gpu_temp);
    draw_text(40, 356, buf, C_TEXT, 2);

    fill_rect(24, 416, 432, 90, C_PANEL);
    snprintf(buf, sizeof(buf), "上传 %.0f kbps   下载 %.0f kbps", st.net_up_kbps, st.net_down_kbps);
    draw_text(40, 434, "网络", C_DIM, 1);
    draw_text(40, 460, buf, C_TEXT, 1);

    fill_rect(24, 520, 432, 76, C_PANEL);
    draw_text(40, 532, st.playing ? "正在播放" : "已暂停", C_DIM, 1);
    draw_text(40, 556, st.media_title[0] ? st.media_title : "未获取到媒体信息", C_TEXT, 1);
    draw_text(40, 574, st.media_artist, C_DIM, 1);

    static const char *labels[3] = {"上一首", "播放/暂停", "下一首"};
    for (int i = 0; i < 3; i++) {
        draw_button(pc_media_rect(i), labels[i], false, C_ACCENT);
    }
    draw_text(24, 700, st.valid ? "数据由上位机推送" : "请在上位机打开并连接设备", C_DIM, 1);
}

/* ------------------------------ 页面：设置 ------------------------------ */
static rct_t set_btn_rect(int i)
{
    return (rct_t){ 24 + (i % 2) * 220, 560 + (i / 2) * 90, 200, 72 };
}

static void draw_settings(void)
{
    draw_text(20, 32, "设置", C_TEXT, 2);
    const app_config_t *cfg = settings_get();
    char buf[96];

    fill_rect(20, 72, 440, 150, C_PANEL);
    draw_text(36, 86, "网络", C_DIM, 1);
    if (wifi_manager_connected()) {
        snprintf(buf, sizeof(buf), "已连接  %s", wifi_manager_ip());
        draw_text(36, 112, buf, C_GREEN, 1);
    } else {
        draw_text(36, 112, "未连接路由器", C_YELLOW, 1);
    }
    snprintf(buf, sizeof(buf), "热点 %s / hub12345", wifi_manager_ap_ssid());
    draw_text(36, 140, buf, C_TEXT, 1);
    snprintf(buf, sizeof(buf), "配置地址 http://%s/", wifi_manager_connected() ? wifi_manager_ip() : "192.168.4.1");
    draw_text(36, 168, buf, C_ACCENT, 1);
    draw_text(36, 194, "用手机/电脑打开上面地址填写 WiFi 与大模型 API", C_DIM, 1);

    fill_rect(20, 236, 440, 100, C_PANEL);
    draw_text(36, 250, "键盘连接方式", C_DIM, 1);
    bool wired = usb_role_get() == USB_ROLE_WIRED;
    draw_text(36, 276, wired ? "有线 USB HID 键盘" : "无线 USB HOST / HUB", C_TEXT, 1);
    draw_text(36, 302, "点击右侧按钮切换（设备会重启）", C_DIM, 1);
    draw_button((rct_t){340, 260, 100, 56}, "切换", false, C_ACCENT);

    snprintf(buf, sizeof(buf), "%d%%", cfg->brightness);
    draw_slider((rct_t){24, 390, 432, 40}, "屏幕背光", cfg->brightness, buf, C_YELLOW);
    snprintf(buf, sizeof(buf), "%d%%", cfg->volume);
    draw_slider((rct_t){24, 486, 432, 40}, "音量", cfg->volume, buf, C_ACCENT);

    draw_button(set_btn_rect(0), "恢复默认", false, C_RED);
    draw_button(set_btn_rect(1), "重启设备", false, C_ACCENT);
    draw_button(set_btn_rect(2), "灯光设置", false, C_ACCENT);

    bool confirm = ((int32_t)(xTaskGetTickCount() - s_power_confirm_until) < 0);
    draw_button(set_btn_rect(3), confirm ? "确认关机" : "关机", true, C_RED);

    char fw_footer[80];
    snprintf(fw_footer, sizeof(fw_footer), "固件 %s  ESP32-P4 + C6",
             esp_app_get_description()->version);
    draw_text(24, 760, confirm ? "3 秒内再次点击红色按钮确认关机" : fw_footer,
              confirm ? C_RED : C_DIM, 1);
}

/* ------------------------------ 页面：HUB ------------------------------ */
static void draw_hub(void)
{
    draw_text(20, 32, "无线 HUB 设备", C_TEXT, 2);
    usb_mon_info_t list[8];
    int n = usb_monitor_get_devices(list, 8);

    if (n == 0) {
        draw_text(24, 100, "没有检测到 USB 设备", C_DIM, 1);
    }
    for (int i = 0; i < n; i++) {
        int y = 90 + i * 72;
        fill_rect(20, y, 440, 62, C_PANEL);
        char line[64];
        snprintf(line, sizeof(line), "%s", list[i].product[0] ? list[i].product : "USB 设备");
        draw_text(34, y + 10, line, C_TEXT, 1);
        snprintf(line, sizeof(line), "VID:%04X PID:%04X  %s  class:%02X",
                 list[i].vid, list[i].pid, list[i].speed == 2 ? "HS" : "FS", list[i].dev_class);
        draw_text(34, y + 36, line, C_DIM, 1);
    }

    if (usb_msc_mounted()) {
        draw_text(24, 720, "U 盘已挂载到 /usb，可在网页或上位机浏览读写", C_GREEN, 1);
    } else {
        draw_text(24, 720, "接入 U 盘后自动挂载，可在上位机中浏览文件", C_DIM, 1);
    }
}

/* ------------------------------ 页面：小键盘 ------------------------------ */
static rct_t key_rect(int i)
{
    int col = i % 4, row = i / 4;
    return (rct_t){ 12 + col * 116, 80 + row * 90, 108, 80 };
}

static const char *KEY_LABELS[16] = {
    "1", "2", "3", "+",
    "4", "5", "6", "-",
    "7", "8", "9", "*",
    "0", ".", "<", "/",
};

static const uint8_t KEY_CODES[16] = {
    30, 31, 32, 46,
    33, 34, 35, 45,
    36, 37, 38, 42,
    39, 55, 42, 56,
};

static void draw_keypad(void)
{
    draw_text(20, 32, "小键盘", C_TEXT, 2);
    for (int i = 0; i < 16; i++) {
        draw_button(key_rect(i), KEY_LABELS[i], false, C_ACCENT);
    }
    draw_button((rct_t){12, 460, 224, 80}, "回车", false, C_GREEN);
    draw_button((rct_t){248, 460, 220, 80}, "退格", false, C_YELLOW);
    draw_button((rct_t){12, 560, 220, 80}, "上一首", false, C_ACCENT);
    draw_button((rct_t){248, 560, 220, 80}, "下一首", false, C_ACCENT);
}

/* ------------------------------ 页面：音乐 ------------------------------ */
static void draw_music(void)
{
    draw_text(20, 32, "音乐控制", C_TEXT, 2);
    pc_stats_t st;
    pc_stats_get(&st);
    fill_rect(20, 90, 440, 160, C_PANEL);
    draw_text(40, 110, st.media_title[0] ? st.media_title : "未获取到媒体信息", C_TEXT, 2);
    draw_text(40, 160, st.media_artist, C_DIM, 1);
    draw_text(40, 200, st.playing ? "正在播放" : "已暂停", C_ACCENT, 1);

    fill_circle(LCD_H_RES / 2, 380, 70, C_ACCENT);
    if (st.playing) {
        fill_rect(LCD_H_RES / 2 - 18, 350, 12, 60, 0x0000);
        fill_rect(LCD_H_RES / 2 + 6, 350, 12, 60, 0x0000);
    } else {
        fill_rect(LCD_H_RES / 2 - 12, 345, 8, 70, 0x0000);
        fill_rect(LCD_H_RES / 2 - 4, 345, 8, 70, 0x0000);
        fill_rect(LCD_H_RES / 2 + 4, 345, 8, 70, 0x0000);
    }

    draw_button((rct_t){40, 500, 160, 80}, "上一首", false, C_ACCENT);
    draw_button((rct_t){280, 500, 160, 80}, "下一首", false, C_ACCENT);
    draw_button((rct_t){40, 610, 160, 80}, "音量 -", false, C_ACCENT);
    draw_button((rct_t){280, 610, 160, 80}, "音量 +", false, C_ACCENT);
}

/* ------------------------------ 背景/刷新 ------------------------------ */
static void draw_background(void)
{
    if (s_bg) {
        memcpy(s_fb, s_bg, (size_t)LCD_H_RES * LCD_V_RES * sizeof(uint16_t));
        return;
    }
    fill_rect(0, 0, LCD_H_RES, LCD_V_RES, C_BG);
    for (int y = 28; y < LCD_V_RES - 64; y += 4) {
        uint8_t v = (uint8_t)(y * 20 / LCD_V_RES);
        fill_rect(0, y, LCD_H_RES, 4, rgb(v / 2, v / 2, v / 2 + 8));
    }
}

static void render(void)
{
    if (s_fb == NULL) {
        return;
    }
    draw_background();
    draw_status_bar();
    switch (s_screen) {
    case SC_HOME: draw_home(); break;
    case SC_AI: draw_ai(); break;
    case SC_LIGHT: draw_light(); break;
    case SC_PC: draw_pc(); break;
    case SC_SETTINGS: draw_settings(); break;
    case SC_HUB: draw_hub(); break;
    case SC_KEYPAD: draw_keypad(); break;
    case SC_MUSIC: draw_music(); break;
    default: break;
    }
    draw_nav();

    /* 把画好的后台缓冲交给 LCD 驱动，驱动会做 cache 同步并在帧边界切换扫描地址 */
    if (s_panel) {
        esp_lcd_panel_draw_bitmap(s_panel, 0, 0, LCD_H_RES, LCD_V_RES, s_fb);
    }
    s_draw_fb ^= 1;
    s_fb = s_fbs[s_draw_fb];
}

/* ------------------------------ 触摸/交互 ------------------------------ */
static void send_key(uint8_t key, uint8_t mod)
{
    if (usb_role_get() == USB_ROLE_WIRED) {
        usb_hid_send_key(mod, key);
    } else {
        web_server_send_key(mod, key);
    }
}

static void update_slider(int x)
{
    app_config_t cfg = *settings_get();
    int pct;
    switch (s_drag) {
    case 1:
        pct = (x - light_slider_rect(0).x) * 100 / light_slider_rect(0).w;
        cfg.led_brightness = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        spectrum_set_brightness(cfg.led_brightness);
        break;
    case 2:
        pct = (x - light_slider_rect(1).x) * 255 / light_slider_rect(1).w;
        cfg.led_hue = pct < 0 ? 0 : (pct > 255 ? 255 : pct);
        spectrum_set_hue(cfg.led_hue);
        break;
    case 3:
        pct = (x - light_slider_rect(2).x) * 100 / light_slider_rect(2).w;
        cfg.led_sensitivity = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        spectrum_set_sensitivity(cfg.led_sensitivity);
        break;
    case 4:
        pct = (x - 24) * 100 / 432;
        cfg.brightness = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        lcd_backlight_set(cfg.brightness);
        break;
    case 5:
        pct = (x - 24) * 100 / 432;
        cfg.volume = pct < 0 ? 0 : (pct > 100 ? 100 : pct);
        audio_set_volume(cfg.volume);
        break;
    default:
        return;
    }
    settings_apply(&cfg, false);
}

static bool handle_down(int x, int y)
{
    for (int i = 0; i < 5; i++) {
        if (in_rct(nav_rect(i), x, y)) {
            s_screen = (ui_screen_t)i;
            return true;
        }
    }

    if (s_screen == SC_HOME) {
        for (int i = 0; i < 4; i++) {
            if (in_rct(home_quick_rect(i), x, y)) {
                s_screen = (i == 0) ? SC_HUB : (i == 1) ? SC_KEYPAD :
                           (i == 2) ? SC_MUSIC : SC_AI;
                return true;
            }
        }
    } else if (s_screen == SC_AI) {
        if (in_rct(ai_mic_rect(), x, y)) {
            if (voice_get_state() == VOICE_LISTENING) {
                voice_stop_listen();
            } else {
                voice_start_listen();
            }
            return true;
        }
    } else if (s_screen == SC_LIGHT) {
        for (int i = 0; i < 6; i++) {
            if (in_rct(light_mode_rect(i), x, y)) {
                app_config_t cfg = *settings_get();
                cfg.led_mode = i;
                settings_apply(&cfg, true);
                spectrum_set_mode(i);
                return true;
            }
        }
        for (int i = 0; i < 3; i++) {
            if (in_rct(light_slider_rect(i), x, y)) {
                s_drag = i + 1;
                update_slider(x);
                return true;
            }
        }
    } else if (s_screen == SC_PC) {
        for (int i = 0; i < 3; i++) {
            if (in_rct(pc_media_rect(i), x, y)) {
                web_server_send_media(i == 0 ? "prev" : i == 1 ? "play" : "next");
                return true;
            }
        }
    } else if (s_screen == SC_SETTINGS) {
        if (in_rct((rct_t){340, 260, 100, 56}, x, y)) {
            usb_role_switch(usb_role_get() == USB_ROLE_WIRED ? USB_ROLE_WIRELESS : USB_ROLE_WIRED);
            return true;
        }
        if (in_rct((rct_t){24, 370, 432, 60}, x, y)) {
            s_drag = 4;
            update_slider(x);
            return true;
        }
        if (in_rct((rct_t){24, 466, 432, 60}, x, y)) {
            s_drag = 5;
            update_slider(x);
            return true;
        }
        if (in_rct(set_btn_rect(0), x, y)) {
            settings_factory_reset();
            esp_restart();
        } else if (in_rct(set_btn_rect(1), x, y)) {
            esp_restart();
        } else if (in_rct(set_btn_rect(2), x, y)) {
            s_screen = SC_LIGHT;
        } else if (in_rct(set_btn_rect(3), x, y)) {
            TickType_t now = xTaskGetTickCount();
            if ((int32_t)(now - s_power_confirm_until) < 0) {
                ESP_LOGW("ui", "software power off confirmed");
                power_off();
            } else {
                s_power_confirm_until = now + pdMS_TO_TICKS(3000);
            }
        }
    } else if (s_screen == SC_KEYPAD) {
        for (int i = 0; i < 16; i++) {
            if (in_rct(key_rect(i), x, y)) {
                send_key(KEY_CODES[i], 0);
                return true;
            }
        }
        if (in_rct((rct_t){12, 460, 224, 80}, x, y)) {
            send_key(40, 0);
        } else if (in_rct((rct_t){248, 460, 220, 80}, x, y)) {
            send_key(42, 0);
        } else if (in_rct((rct_t){12, 560, 220, 80}, x, y)) {
            web_server_send_media("prev");
        } else if (in_rct((rct_t){248, 560, 220, 80}, x, y)) {
            web_server_send_media("next");
        }
    } else if (s_screen == SC_MUSIC) {
        if (in_rct((rct_t){40, 500, 160, 80}, x, y)) {
            web_server_send_media("prev");
        } else if (in_rct((rct_t){280, 500, 160, 80}, x, y)) {
            web_server_send_media("next");
        } else if (in_rct((rct_t){40, 610, 160, 80}, x, y)) {
            web_server_send_media("voldown");
        } else if (in_rct((rct_t){280, 610, 160, 80}, x, y)) {
            web_server_send_media("volup");
        } else if (x > 170 && x < 310 && y > 310 && y < 450) {
            web_server_send_media("play");
        }
    }
    return false;
}

/* ------------------------------ 主循环 ------------------------------ */
static void ui_task(void *arg)
{
    (void)arg;
    touch_point_t pts[5];
    TickType_t last_render = 0;

    for (;;) {
        int n = gt911_read_points(pts, 5);
        if (n > 0) {
            int x = pts[0].x, y = pts[0].y;
            if (!s_touch_down) {
                s_touch_down = true;
                handle_down(x, y);
                s_dirty = true;
            } else if (s_drag) {
                /* 拖动时靠页面的刷新周期节流，避免每 20ms 全屏重绘 */
                update_slider(x);
            }
        } else if (s_touch_down) {
            s_touch_down = false;
            if (s_drag) {
                app_config_t cfg = *settings_get();
                settings_apply(&cfg, true);
                s_drag = 0;
            }
            s_dirty = true;
        }

        TickType_t now = xTaskGetTickCount();
        if (s_bg_reload) {
            s_bg_reload = false;
            ui_bg_load();
            s_dirty = true;
        }

        /* 动态页面刷新快一些，静态页面降到 1s，降低 PSRAM 带宽和功耗 */
        TickType_t period;
        if (s_drag) {
            period = pdMS_TO_TICKS(100);   /* 拖动滑块时保持流畅 */
        } else if (s_screen == SC_LIGHT || s_screen == SC_HOME || s_screen == SC_AI) {
            period = pdMS_TO_TICKS(150);
        } else if (s_screen == SC_PC) {
            period = pdMS_TO_TICKS(500);
        } else {
            period = pdMS_TO_TICKS(1000);
        }
        if (s_dirty || now - last_render >= period) {
            s_dirty = false;
            render();
            last_render = now;
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

void ui_init(esp_lcd_panel_handle_t panel)
{
    s_panel = panel;
    void *fb0 = NULL;
    void *fb1 = NULL;
    if (esp_lcd_rgb_panel_get_frame_buffer(panel, 2, &fb0, &fb1) != ESP_OK ||
        fb0 == NULL || fb1 == NULL) {
        ESP_LOGE(TAG, "get frame buffer failed");
        return;
    }
    s_fbs[0] = (uint16_t *)fb0;
    s_fbs[1] = (uint16_t *)fb1;
    /* 初始扫描显示 fb0，先画到 fb1，第一帧再切过去 */
    s_draw_fb = 1;
    s_fb = s_fbs[s_draw_fb];
    ui_bg_load();

    const app_config_t *cfg = settings_get();
    lcd_backlight_set(cfg->brightness);
    audio_set_volume(cfg->volume);

    render();
    xTaskCreatePinnedToCore(ui_task, "ui", 6144, NULL, 3, NULL, 1);
    ESP_LOGI(TAG, "UI started");
}

void ui_reload_background(void)
{
    /* 由 HTTP/WS 任务调用，不能直接释放 UI 正在使用的背景缓冲 */
    s_bg_reload = true;
}

static void ui_bg_load(void)
{
    if (s_bg) {
        heap_caps_free(s_bg);
        s_bg = NULL;
    }
    const app_config_t *cfg = settings_get();
    if (!storage_ready() || cfg->bg_path[0] == 0) {
        return;
    }
    FILE *f = fopen(cfg->bg_path, "rb");
    if (f == NULL) {
        return;
    }
    size_t need = (size_t)LCD_H_RES * LCD_V_RES * sizeof(uint16_t);
    uint16_t *buf = heap_caps_malloc(need, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (buf && fread(buf, 1, need, f) == need) {
        s_bg = buf;
        ESP_LOGI(TAG, "background loaded: %s", cfg->bg_path);
    } else {
        heap_caps_free(buf);
    }
    fclose(f);
}
