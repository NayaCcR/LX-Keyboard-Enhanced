#pragma once

#include <stdbool.h>
#include <stdint.h>

/** 初始化 SPI2（GPIO30=SCK / GPIO29=MOSI），用于给 WS63 发控制命令 */
void ws63_link_init(void);

/**
 * 通知 WS63 切换 USB 通路：有线 = RS2227 选 Type-C，无线 = RS2227 选 P4。
 * 帧格式见 ws63_link.c，WS63 侧对应 samples/peripheral/p4_mode（GPIO 软解码）。
 * 单向发送，每 500ms 自动重发当前模式。
 * @return true = 本次发送成功（无法确认 WS63 是否收到）
 */
bool ws63_link_set_wired(bool wired);
