# LX Keypad ESP32-C6 Co-Processor Firmware (`ESP-Hosted-MCU`)

本目录包含模块化磁吸小键盘板上 `ESP32-C6` 协处理器的 `ESP-Hosted-MCU` SDIO 从机固件（4MB Flash @ 80MHz）。

## 功能职责

- 通过 4-bit SDIO 向 `ESP32-P4` 主控提供 2.4 GHz Wi-Fi（AP + STA）与网络栈承载。
- 启用 `CONFIG_ESP_HOSTED_ENABLE_GPIO_EXPANDER=y`，由 `ESP32-P4` 远程控制 C6 侧背光 (`IO13`)、风扇 (`IO4`)、触摸复位/中断 (`IO15/IO14`) 与 NFC (`IO6/IO5`)。

## 构建说明（ESP-IDF 5.5.6）

在仓库根目录执行：

```bash
python scripts/build.py keypad_c6
```

首次拿到新板或升级 `esp_hosted` 主机版本时烧录一次即可；日常仅修改 `keypad/main/` 时无需重刷 C6。上游协议文档参见 <https://github.com/espressif/esp-hosted-mcu>。
