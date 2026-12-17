#pragma once

/** 上电后立刻拉高 POWER_EN(GPIO9) 锁住总电源；否则松手就断电 */
void power_latch_on(void);

/** 软关机：关背光 -> 拉低 POWER_EN 断电（不会返回） */
void power_off(void) __attribute__((noreturn));

/** 启动电源键逻辑：SW1 只做硬件开机，运行期间不读取按键 */
void power_key_start(void);
