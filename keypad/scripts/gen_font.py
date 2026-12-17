import argparse
import os
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont

ROOT = Path(__file__).resolve().parents[1]
PARSER = argparse.ArgumentParser(description="Generate 16x16 SimHei bitmap font tables for keypad UI")
PARSER.add_argument("--font", required=True, help="Path to TrueType/OpenType font file (e.g. simhei.ttf)")
ARGS = PARSER.parse_args()

FONT = ARGS.font
OUT_C = str(ROOT / "main" / "ui_font_cn.c")
OUT_H = str(ROOT / "main" / "ui_font_cn.h")

EXTRA = (
    "主页时间天气温度湿度风速网络电池电量未连接已配置设置亮度颜色模式呼吸彩虹音乐频谱关闭常亮"
    "语音助手按住说话正在识别思考播放回答电脑负载内存显卡风扇上传下载键盘按键宏媒体上一首下一首"
    "暂停音量无线有线切换设备管理文件盘检测到屏幕背景主题深色浅色语言中文英文保存成功失败重试"
    "重启关机取消确定是否版本地址密钥模型接口服务合成对话输入发送清空记录今天明天周星期度级分秒"
    "小时分钟年月日北京上海深圳广州杭州成都香港台北最高最低晴多云阴雨雪雷雾空气质优良轻度污染中"
    "重严重桌面键盘灯跑马流光渐变律动拾音灵敏度麦克风扬声器静音测试固件升级恢复出厂关于帮助"
    "网络设置并扫描密码名称隐藏显示子网关信号强度连接中请稍候未请先使用手机或访问热点页面欢迎"
    "智能中枢随时待命听处理完成错误服务器密钥选择自定义图片上传预览删除确认文件名大小修改打开"
    "返回上一级文件夹空只读系统隐藏排序类型刷新编辑新建重命名复制移动粘贴全部应用重置默认高级"
    "调试日志导出导入备份设备长按双击单击组合键快捷键录制停止回放循环延迟毫秒按下松开文本剪切"
    "撤销重做加载宏分配层功能灯效速度方向左右上下前后红绿蓝青紫黄白黑橙粉自定义饱和度明度预设"
    "波浪流星涟漪火焰极光星空矩阵开启关闭打开当前房间客厅卧室书房厨房空调灯光窗帘场景回家离家"
    "温度湿度一氧化碳甲醛空气质量指数良好中等差非常今日明日现在未来小时降雨概率风向风力紫外线"
    "紫外线指数日出日落月相潮汐农历节气春节元宵清明端午中秋国庆元旦快乐早上中午晚上晚安"
    "欢迎使用智能键盘中枢语音助手正在聆听识别中请说话网络错误服务器错误请求超时未知指令"
    "按键层灯光效果光谱节奏动感柔和梦幻电竞游戏办公电影"
)

def render_glyph(ch, w=16, h=16, size=16):
    font = ImageFont.truetype(FONT, size)
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    d.text((w / 2, h / 2 + 0.5), ch, font=font, fill=255, anchor="mm")
    return img

def pack_glyph(img, w=16, h=16):
    data = bytearray()
    for y in range(h):
        row = 0
        for x in range(w):
            if img.getpixel((x, y)) > 80:
                row |= (1 << (w - 1 - x))
        if w == 16:
            data.append((row >> 8) & 0xFF)
            data.append(row & 0xFF)
        else:
            data.append(row & 0xFF)
    return bytes(data)

# ASCII 8x16
ascii_data = []
for cp in range(0x20, 0x7F):
    img = render_glyph(chr(cp), 8, 16, 16)
    ascii_data.append(pack_glyph(img, 8, 16))

# 汉字 + 常用符号
cps = set()
for hi in range(0xB0, 0xD8):
    for lo in range(0xA1, 0xFF):
        try:
            ch = bytes([hi, lo]).decode("gb2312")
        except Exception:
            continue
        cps.add(ord(ch))
for hi in range(0xA1, 0xAA):
    for lo in range(0xA1, 0xFF):
        try:
            ch = bytes([hi, lo]).decode("gb2312")
        except Exception:
            continue
        cps.add(ord(ch))
for ch in EXTRA:
    if ord(ch) > 0x7F:
        cps.add(ord(ch))

glyphs = []
for cp in sorted(cps):
    ch = chr(cp)
    img = render_glyph(ch)
    glyphs.append((cp, pack_glyph(img)))

lines = []
lines.append('#include "ui_font_cn.h"')
lines.append("")
lines.append("/* 由 tools/gen_font.py 自动生成：SimHei 16px，GB2312 一级字库 + 常用符号 */")
lines.append("")
lines.append("static const uint8_t s_ascii[95][16] = {")
for i, data in enumerate(ascii_data):
    lines.append("    {" + ",".join("0x%02X" % b for b in data) + "},")
lines.append("};")
lines.append("")
lines.append("typedef struct { uint32_t cp; uint8_t bmp[32]; } cjk_glyph_t;")
lines.append("")
lines.append("static const cjk_glyph_t s_cjk[] = {")
for cp, data in glyphs:
    lines.append("    {0x%04X, {%s}}," % (cp, ",".join("0x%02X" % b for b in data)))
lines.append("};")
lines.append("")
lines.append("#define CJK_COUNT (sizeof(s_cjk) / sizeof(s_cjk[0]))")
lines.append("")
lines.append("bool ui_font_get(uint32_t cp, const uint8_t **bmp, int *w, int *h)")
lines.append("{")
lines.append("    if (cp >= 0x20 && cp < 0x7F) {")
lines.append("        *bmp = s_ascii[cp - 0x20];")
lines.append("        *w = 8;")
lines.append("        *h = 16;")
lines.append("        return true;")
lines.append("    }")
lines.append("    int lo = 0, hi = (int)CJK_COUNT - 1;")
lines.append("    while (lo <= hi) {")
lines.append("        int mid = (lo + hi) / 2;")
lines.append("        if (s_cjk[mid].cp == cp) {")
lines.append("            *bmp = s_cjk[mid].bmp;")
lines.append("            *w = 16;")
lines.append("            *h = 16;")
lines.append("            return true;")
lines.append("        }")
lines.append("        if (s_cjk[mid].cp < cp) lo = mid + 1; else hi = mid - 1;")
lines.append("    }")
lines.append("    return false;")
lines.append("}")
lines.append("")

with open(OUT_C, "w", encoding="utf-8", newline="\n") as f:
    f.write("\n".join(lines))

with open(OUT_H, "w", encoding="utf-8", newline="\n") as f:
    f.write("""#pragma once
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** 取一个字符的点阵；ASCII 为 8x16，中文为 16x16。找不到返回 false */
bool ui_font_get(uint32_t cp, const uint8_t **bmp, int *w, int *h);

#ifdef __cplusplus
}
#endif
""")

print("glyphs", len(glyphs), "cjk size", os.path.getsize(OUT_C))
