# LX Modular Magnetic Companion Keypad (`ESP32-P4` + `ESP32-C6`)

这是蓝星增强版键盘的新版模块化磁吸小键盘固件（主控 `ESP32-P4` + 无线协处理器 `ESP32-C6`），已统一合入仓库 `ESP-IDF 5.5.6` 开发环境。

## 硬件架构

- **双侧磁吸底座**：支持吸附于 80 键主键盘的**左侧**或**右侧**磁吸触点。
- **热更换顶部磁吸模块**：底座内置磁吸矩阵接口，支持免重启热更换两种顶部形态：
  1. **5.0" `480×854` IPS 触控副屏模块（`ILI9806` RGB + `GT911` I2C 电容触摸）**：显示时间天气、电脑硬件仪表盘（CPU / 内存 / GPU / 网速）、当前播放音乐、快捷宏面板、USB 设备列表、灯光控制与 AI 语音助手。
  2. **机械轴座矩阵模块（`74HC165D` 移位寄存器矩阵）**：作为独立或磁吸数字小键盘 / 宏键板，有线模式通过 TinyUSB HID 直发按键，无线模式通过 WebSocket 交由上位机低延迟注入。
- **音频与语音 AI**：`ES8311` DAC + `ES7210` 四麦阵列 ADC，支持麦克风实时频谱灯与 OpenAI / DeepSeek 兼容 STT -> LLM -> TTS 语音对话。
- **有线 HID / 无线 USB HUB 双模**：通过 `WS63` 控制 `RS2227` 模拟开关切换有线 USB HID 键盘模式或无线 `CH637X` USB HUB 模式（支持枚举下游 USB 设备并无线挂载 U 盘 `/usb` 文件传输）。
- **C6 协处理器 (`c6_slave/`)**：`ESP32-C6` 通过 4-bit SDIO 运行 `ESP-Hosted-MCU` 提供 Wi-Fi 与 GPIO 扩展（背光 PWM、风扇、触摸复位）。

## 构建说明（ESP-IDF 5.5.6）

仓库统一使用 `ESP-IDF 5.5.6` 构建：

```bash
# 构建 ESP32-P4 小键盘主控固件
python scripts/build.py keypad

# 构建 ESP32-C6 无线协处理器固件
python scripts/build.py keypad_c6
```

也可在激活 `ESP-IDF 5.5.6` 环境后直接进入 `keypad` 或 `keypad/c6_slave` 执行 `idf.py build`。

## 分区布局 (`keypad/partitions.csv`, 16MB Flash @ 80MHz)

| 名称 | 类型 | 偏移地址 | 大小 | 说明 |
| :--- | :--- | :--- | :--- | :--- |
| `nvs` | `data/nvs` | `0x9000` | `24 KB` | Wi-Fi、AI 密钥、吸附侧向与灯光配置 |
| `phy_init` | `data/phy` | `0xF000` | `4 KB` | 射频校准参数 |
| `factory` | `app/factory` | `0x10000` | `4 MB` | `lx_keypad` 主程序 |
| `storage` | `data/fat` | `0x410000` | `11 MB` | `/storage` FAT 分区（壁纸 `bg.raw`、宏 `macros.json`、键位 `keymap.json`） |

## 许可证

遵循 [LICENSE](LICENSE)（GPL-3.0-only）。
