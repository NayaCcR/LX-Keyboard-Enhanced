# LX v3 轻量键盘控制协议规格（v3.0）

LX v3 是面向蓝星键盘的轻量级管理控制协议，采用独立线版本 `version = 3`，与既有 LX v2（`version = 2`）在同一管理串口（USB CDC）与 BLE 管理特征上并存，不影响现有 HID 输入链路、旋钮 LX v1 UART 协议或旧版 LX v2 配置接口。

## 1. 通用帧格式（小端序）

| 偏移 | 长度 | 字段 | 说明 |
| ---: | ---: | --- | --- |
| 0 | 2 | `magic` | 固定 ASCII `"LX"`（`0x4C 0x58`） |
| 2 | 1 | `version` | `3` 表示 LX v3（`2` 表示既有 LX v2） |
| 3 | 1 | `type` | 独立 v3 消息类型编号（见第 3 节） |
| 4 | 2 | `length` | 载荷字节数 `uint16 LE`（`0..234`） |
| 6 | 4 | `sequence` | 请求/响应关联序列号 `uint32 LE` |
| 10 | 4 | `session` | 会话号 `uint32 LE`（管理通道填 `0`） |
| 14 | N | `payload` | 载荷数据（最大 234 字节） |
| 14+N | 2 | `crc16` | CRC-16/CCITT-FALSE（初值 `0xFFFF`，多项式 `0x1021`，覆盖前 `14+N` 字节，小端） |

- 整帧长度 `16..250` 字节。
- 旧固件只接受 `version == 2`；客户端连接旧固件时若 `0x40 INFO_GET` 超时，应明确判定为旧固件（仅 v2）并降级，不得持续发送 v3 写入命令。
- 无线按键输入通道（Wi-Fi TCP / ESP-NOW）继续保持严格 v2，不混入 v3。

## 2. 统一状态码（每条 v3 响应的 `payload[0]`）

| 值 | 名称 | 含义 |
| ---: | --- | --- |
| `0` | `OK` | 查询或设置成功（若目标值未变化则不写 NVS、不重启） |
| `1` | `ACCEPTED_REBOOT` | 配置已持久化，设备将在释放输入后重启生效；客户端应等待重连后再查状态 |
| `2` | `ERR_INVALID_ARG` | 长度不符、参数越界或非法模式/USB 策略组合 |
| `3` | `ERR_UNSUPPORTED` | 当前硬件、编译变体或运行模式不支持该命令/功能 |
| `4` | `ERR_BUSY` | 设备正在配网、模式切换或关机中，或 BLE 栈未在当前模式启动 |
| `5` | `ERR_FAILED` | NVS、BLE 协议栈或内部执行失败 |

## 3. 消息表（`version = 3`）

| 请求 `type` | 响应 `type` | 功能 | 支持通道 | 持久化 / 重启 |
| :---: | :---: | --- | --- | --- |
| `0x40` | `0x41` | `INFO_GET`：设备身份、硬件/分支、固件版本、能力位 | USB CDC、BLE v3 | 否 |
| `0x42` | `0x43` | `STATUS_GET`：当前与已保存输入模式、USB 角色/策略、链路在线状态 | USB CDC、BLE v3 | 否 |
| `0x44` | `0x45` | `BATTERY_GET`：缓存实时电量、充电状态、电压、电流、采样年龄 | USB CDC、BLE v3 | 否 |
| `0x46` | `0x47` | `MODE_SET`：设置输入模式与 USB 策略 | USB CDC、BLE v3 | 变更时写 NVS 并重启 |
| `0x48` | `0x49` | `BLE_STATUS_GET`：BLE 连接/广播/加密状态、活动槽位与 3 槽绑定信息 | USB CDC、BLE v3 | 否 |
| `0x4A` | `0x4B` | `BLE_ACTION`：重新配对广播、切换槽位、清单个/全部绑定、断开、功率档位、名称 | USB CDC、BLE v3 | 视操作而定（不强制整机重启） |
| `0x4C` | `0x4D` | `KNOB_GET`：读取智能电机旋钮 4 组自定义按键预设、当前预设与触觉阻尼配置 | USB CDC、BLE v3 | 否 |
| `0x4E` | `0x4D` | `KNOB_SET`：原子保存智能电机旋钮 4 组自定义按键预设并同步给旋钮 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x50` | `0x51` | `KNOB_ACTION`：上位机驱动 FOC 电机步进/角度旋转、触觉脉冲、虚拟按压、预设切换与应变片按压阈值/防抖/去皮调参 | USB CDC、BLE v3 | 预设切换与应变片 `save_nvs=1` 写 NVS |
| `0x52` | `0x53` | `KNOB_TELEM_GET`：读取旋钮实时 `0.1°` 磁编码器轴角、档位计数、在线状态与应变片实时压力遥测 | USB CDC、BLE v3 | 否 |
| `0x54` | `0x55` | `SCAN_DIAG_GET`：读取 14 字节原始扫描寄存器（含 6 格触摸条） | USB CDC、BLE v3 | 否 |
| `0x56` | `0x57` | `DIAG_LOG_GET`：分页读取 PSRAM 环形诊断日志、电量放电历史与清空 | USB CDC、BLE v3 | 否 |
| `0x58` | `0x59` | `TYPING_STATS_GET`：读取实时 WPM、峰值 WPM、敲击总数与 88 键打字热力图计数 | USB CDC、BLE v3 | 否（支持清零） |
| `0x5A` / `0x5C` | `0x5B` | `INPUT_CFG_GET/SET`：读写非对称防抖（Eager-Press）与 USB 真 NKRO 开关 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x5E` | `0x5F` | `KEYMAP_OP`：4 层 80 键动态改键与 16 组板载文字宏 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x60` / `0x62` | `0x61` | `TOUCH_CFG_GET/SET`：读写前缘 6 格电容触摸条横滑模式与灵敏度 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x64` | `0x65` | `RESET_MODULE`：分模块恢复出厂配置（保留配对与校准） | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x66` / `0x67` | `0x68` | `WIFI_GET/SET`：读取 Wi-Fi 状态（IP/SSID/信道/RSSI/端口）与在线配网/重连/断开 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x69` / `0x6A` | `0x6B` | `NOTIFY_CFG_GET/SET`：读写局域网 Web 控制台与 MQTT 配置、触发光波+旋钮震动通知 | USB CDC、BLE v3 | 写 NVS 立即生效 |
| `0x6C` | `0x6D` | `OTA_CTRL`：统一无线 OTA 状态查询、开始、分块写入（最大 224B）、校验完成并重启、取消 | USB CDC、BLE v3 | 写 `ota_1`/`ota_0` 并安全重启（支持回滚） |
| 任意未知 | `0x7F` | `ERROR_REPLY`：`[status=3(UNSUPPORTED), orig_type]` | USB CDC、BLE v3 | 否 |

既有 v2 接口继续保留：配网（`14/15`）、小智激活（`16/17`）、自定义键（`18/19`）、灯光（`20/21`）、电源策略（`22/23`）、电脑负载/音乐/频谱（`9`、`12/13` op33/34/35）。

## 4. 各命令字段定义

### 4.1 `0x40 INFO_GET` -> `0x41 INFO_REPLY`

- 请求：0 字节。
- 响应（`19 + fw_ver_len` 字节）：
  - `[0]` `status`（`0`）
  - `[1]` `device_role`：`0=keyboard`、`1=knob`、`2=receiver`
  - `[2]` `hw_variant`：`0=V0_INA219`（原版电源路径）、`1=V1_SW6224`（魔改电源路径）
  - `[3]` `fw_flavor`：`0=original`、`1=modded`
  - `[4]` `v3_major`（`3`）、`[5]` `v3_minor`（`0`）
  - `[6..9]` `capabilities`（`uint32 LE`）：
    - `bit0 (0x0001)`：`CAP_BATTERY` 实时电量查询
    - `bit1 (0x0002)`：`CAP_BATTERY_EXACT` 精确 SOC 与充电状态（SW6224=1，INA219 电压估算=0）
    - `bit2 (0x0004)`：`CAP_SLE` 外部 SLE（仅 V1 魔改硬件置 1）
    - `bit3 (0x0008)`：`CAP_USB_CDC_ONLY` 支持无线输入 + USB 仅 CDC 管理
    - `bit4 (0x0010)`：`CAP_BLE_MGMT` 支持 BLE 管理与 3 主机槽位
    - `bit5 (0x0020)`：`CAP_BLE_BAS` 支持标准 BLE Battery Service (`0x180F`/`0x2A19`)
    - `bit6 (0x0040)`：`CAP_VOICE` 本固件是否包含语音/提示音（`no-voice` 编译变体为 `0`）
    - `bit7 (0x0080)`：`CAP_LIGHTING` 支持 v2 LIGHTING 20/21
    - `bit8 (0x0100)`：`CAP_POWER_POLICY` 支持 v2 POWER 22/23
    - `bit9 (0x0200)`：`CAP_CUSTOM_KEYS` 支持 v2 CUSTOM_KEYS 18/19
    - `bit10 (0x0400)`：`CAP_KNOB_CTRL` 支持 v3 智能电机旋钮远程旋转与自定义按键映射（`0x4C..0x51`）
    - `bit11 (0x0800)`：`CAP_HOT_SWITCH` 支持 `Pure` 发行版常驻 `TinyUSB Device` 与五模零重启热切换（`MODE_SET` 直接返回 `OK`）
    - `bit12 (0x1000)`：`CAP_DIAG_LOG` 支持 PSRAM 环形诊断日志与电量历史查询（`0x56/0x57`）
    - `bit13 (0x2000)`：`CAP_NKRO_EAGER` 支持非对称极速防抖（Eager-Press + Defer-Release）与 USB 真 NKRO（`0x5A..0x5C`）
    - `bit14 (0x4000)`：`CAP_VIA_RAW` 支持内置 VIA Raw HID 接口（`0xFF60:0x61`）与 4 层动态键位映射/板载宏
    - `bit15 (0x8000)`：`CAP_TYPING_HUD` 支持 88 键打字热力图、实时 WPM 统计（`0x58/0x59`）与旋钮圆屏实时手速/KVM HUD（`0x88`）
    - `bit16 (0x10000)`：`CAP_TOUCH_BAR` 支持 V1 前缘 6 格电容触摸条手势配置（`0x60..0x62`）
    - `bit17 (0x20000)`：`CAP_KEYMAP_V3` 支持原生 4 层改键与 16 组宏桥接（`0x5E/0x5F`）
    - `bit18 (0x40000)`：`CAP_WIFI_NET` 支持 Wi-Fi 在线配网/状态查询、内置 HTTP+WS 轻网页控制台、mDNS（`lx-keyboard.local`）与 MQTT 通知联动（`0x66..0x6B`）
    - `bit19 (0x80000)`：`CAP_OTA_WIRELESS` 支持统一无线 OTA（Wi-Fi `POST /api/ota` 秒刷 + BLE/CDC `0x6C/0x6D` 分块兜底，SHA-256 校验与异常自动回滚）
  - `[10..15]` `device_mac`（6 字节 Wi-Fi STA MAC）
  - `[16..17]` `max_payload`（`uint16 LE`，`234`）
  - `[18]` `fw_ver_len`（UTF-8 版本字符串字节数）
  - `[19..]` `fw_ver`（例如 `1.0.4-modded` 或 `1.0.4-modded-novoice`）

### 4.2 `0x42 STATUS_GET` -> `0x43 STATUS_REPLY`

- 请求：0 字节。
- 响应（16 字节）：
  - `[0]` `status`
  - `[1]` `active_input`：`0=USB`、`1=BLE`、`2=Wi-Fi`、`3=ESP-NOW`、`4=SLE`
  - `[2]` `saved_input`：NVS 已保存输入模式
  - `[3]` `active_usb_policy`：`0=HID+CDC`、`1=CDC_ONLY`、`2=HOST`、`3=AUTO`（无线默认自动检测：插电脑保留 CDC 且 H1 鼠标走内置 Hub 直连电脑；未插电脑时关闭 CDC 并切到 H1 鼠标无线转发）
  - `[4]` `saved_usb_policy`：NVS 已保存 USB 策略
  - `[5]` `usb_role`：`0=DEVICE`、`1=HOST`
  - `[6]` `usb_flags`：`bit0=usb_mounted`、`bit1=usb_hid_enabled`、`bit2=usb_cdc_active`、`bit3=usb_host_mouse_connected`
  - `[7]` `link_flags`：`bit0=ble_connected`、`bit1=ble_encrypted`、`bit2=ble_advertising`、`bit3=wifi_receiver_online`、`bit4=espnow_receiver_online`、`bit5=sle_active`、`bit6=switching_or_rebooting`、`bit7=keypad_attached`
  - `[8]` `ble_active_slot`（`0..2`）
  - `[9]` `ble_bond_count`（`0..3`）
  - `[10..13]` `uptime_ms`（`uint32 LE`）
  - `[14]` `voice_flags`：`bit0=voice_compiled_in`、`bit1=voice_active`
  - `[15]` `power_flags`：`bit0=lights_off_dark`、`bit1=pseudo_off_standby`

### 4.3 `0x44 BATTERY_GET` -> `0x45 BATTERY_REPLY`

- 请求：0 字节。读取后台周期采样的缓存，不在协议回调内阻塞 I2C。
- 响应（15 字节）：
  - `[0]` `status`
  - `[1]` `valid`：`1=有效且未过期（<=3000ms）`、`0=无效`
  - `[2]` `percent`：`0..100`；无效时固定 `0xFF`（不伪造 0%）
  - `[3]` `charging`：`0=未充电`、`1=充电中`、`0xFF=未知`（INA219 路径或无效采样固定返回 `0xFF`）
  - `[4]` `flags`：`bit0=estimated`（INA219 电压估算为 `1`，SW6224 SOC 为 `0`）、`bit1=low_voltage_light_blocked`、`bit2=low_percent_light_blocked`
  - `[5]` `source`：`0=unknown`、`1=INA219`、`2=SW6224`
  - `[6..7]` `voltage_mv`（`uint16 LE`，mV；无效时为 `0`）
  - `[8..9]` `current_ma`（`int16 LE`，mA；**统一符号约定：正值表示电池放电输出，负值表示电池充电输入，`0` 表示无电流或未知**）
  - `[10..13]` `sample_age_ms`（`uint32 LE`，距上次有效采样的毫秒数；从未采样为 `0xFFFFFFFF`）
  - `[14]` `reserved`（`0`）

### 4.4 `0x46 MODE_SET` -> `0x47 MODE_REPLY`

- 请求（2 字节）：`[input_transport, usb_policy]`，任一字段可填 `0xFF` 表示保持当前策略。
- 合法组合约束：
  - `input_transport == 0 (USB)` 时，`usb_policy` 必须为 `0 (HID+CDC)`（传 `0xFF` 自动选 `0`；显式传 `1..3` 返回 `ERR_INVALID_ARG`）。
  - `input_transport` 为无线模式 `1..4` 时，`usb_policy` 支持 `3 (AUTO，默认)`、`1 (CDC_ONLY，强制保留 CDC)` 或 `2 (HOST，强制 H1 鼠标无线转发)`（显式传 `0 (HID+CDC)` 返回 `ERR_INVALID_ARG`；从 USB 切无线且传 `0xFF` 时默认选用 `3 (AUTO)`）。
  - `input_transport == 4 (SLE)` 仅在 `V1_SW6224` 硬件上允许，原版硬件返回 `ERR_UNSUPPORTED`。
  - `AUTO` 与 `CDC_ONLY` 在连接电脑时保持统一复合描述符且不启动 `usb_keys`（避免 Windows `usbccgp.sys` 缓存冲突与 Code 43），物理按键、自动文本、鼠标、消费类和诊断发送均不会输出到 USB HID；未检测到电脑枚举时 `AUTO` 自动卸载 TinyUSB 并切换到 `HOST` 转发 `H1` 外接鼠标。
- 响应（5 字节）：`[status, target_input, target_usb_policy, active_input, active_usb_policy]`。

### 4.5 `0x48 BLE_STATUS_GET` -> `0x49 BLE_STATUS_REPLY`

- 请求：0 字节（USB 模式和 BLE 模式均可查询；USB 模式下 `ble_running=0`，仍返回已保存的槽位配置和名称）。
- 响应（`9 + name_len + slot_count * 9` 字节）：
  - `[0]` `status`
  - `[1]` `flags`：`bit0=ble_running`、`bit1=connected`、`bit2=encrypted`、`bit3=advertising`、`bit4=pairing_open`、`bit5=bas_subscribed`、`bit6=mgmt_subscribed`
  - `[2]` `active_slot`（`0..2`）
  - `[3]` `slot_count`（固定 `3`）
  - `[4]` `bond_count`（`0..3`）
  - `[5]` `rssi`（`int8`，不可用时为 `127`）
  - `[6]` `tx_power_mode`（`0=auto`、`1=high(20dBm)`、`2=low(9dBm)`）
  - `[7]` `current_tx_dbm`（当前发射功率 dBm，未运行为 `0`）
  - `[8]` `name_len`（`0..24`）
  - `[9..9+name_len-1]` `device_name`（UTF-8）
  - 紧接 3 条 9 字节槽位记录：`[slot_index, slot_flags(bit0=bonded, bit1=active, bit2=connected), peer_addr_type(0=public, 1=random, 0xFF=none), peer_addr[6]]`。

### 4.6 `0x4A BLE_ACTION` -> `0x4B BLE_ACTION_REPLY`

- 请求：`[op, ...args]`
  - `op=1` `PAIRING_START`：`[1]` 或 `[1, slot]`（需 BLE 运行中；断开当前主机、切到目标槽位并进入广播等待新配对）
  - `op=2` `SELECT_SLOT`：`[2, slot]`（`slot` 为 `0..2`；BLE 运行中时先释放输入、断开旧连接、切换静态随机地址并重启广播；非 BLE 模式保存 NVS 供下次生效）
  - `op=3` `CLEAR_SLOT`：`[3, slot]`（清除指定槽位绑定；非 BLE 模式记录延迟清除标志于下次 BLE 启动时删除对应 NimBLE bond）
  - `op=4` `CLEAR_ALL`：`[4]`（清空全部 3 个槽位及 NimBLE bond 库）
  - `op=5` `DISCONNECT`：`[5]`（需 BLE 运行中；释放输入并断开当前主机，随后恢复广播）
  - `op=6` `SET_POWER_MODE`：`[6, mode]`（`0=auto`、`1=high`、`2=low`；写 NVS，BLE 运行中立即生效）
  - `op=7` `SET_NAME`：`[7, name_bytes...]`（1..24 字节无 NUL UTF-8；写 NVS，BLE 运行中更新 GAP 名称与广播）
- 响应（4 字节）：`[status, op, active_slot, bond_count]`。

### 4.7 `0x50 KNOB_ACTION` -> `0x51 KNOB_ACTION_REPLY` 与 `0x52 KNOB_TELEM_GET` -> `0x53 KNOB_TELEM_REPLY`

- `0x50 KNOB_ACTION` 请求：`[op, a0, a1, a2]`
  - `op=1` 步进旋转（`a0=int8 -32..32`, `a1=bit0:trigger_action`）
  - `op=2` 角度旋转（`a0..a1=int16 LE -720..720`, `a2=bit0:trigger_action`）
  - `op=3` 触觉脉冲（`a0=1..3`）
  - `op=4` 虚拟按压（`a0=1` 短按、`2` 长按返回）
  - `op=5` 切换预设与自定义模式（`a0=0..3/0xFF`, `a1=0/1/0xFF`）
  - `op=6` 实时阻尼手感预览（`a0=0..10`）
  - `op=7` 应变片灵敏度与空载去皮调参（`a0=press_pct` `0` 保持或 `15..160`%，`a1=debounce_ms` `0` 保持或 `40..240` ms，`a2=bit0:save_nvs | bit1:tare_zero`）
  - `op=8` 1:1 实时绝对角度伺服跟随（`a0..a1=uint16 LE decideg 0..3599` 即 `0.0°..359.9°`，`a2=bit0:emit_detents | bit1:release`）
  - `op=9` 设置旋钮离座电池保持策略（`a0=0..3`：`0=仅蓝牙拨盘`、`1=常开10分`、`2=随键盘关`、`3=拨盘+离座无线键`）
- `0x53 KNOB_TELEM_REPLY` 响应（15 字节，前 10 字节向下兼容）：
  - `[0]` `status`、`[1]` `link_flags`（`bit0=UART 在线`，`bit1=反向 ESP-NOW 离座无线活跃`）、`[2]` `knob_mode`、`[3]` `pressed`、`[4]` `active_preset`、`[5]` `custom_enabled`、`[6..7]` `angle_decideg` (`int16 LE`)、`[8..9]` `position` (`int16 LE`)
  - `[10]` `strain_press_pct` (`15..160`, 旧固件为 `0`)、`[11]` `strain_debounce_ms` (`40..240`)、`[12]` `strain_live_load_pct` (`0..250`)、`[13..14]` `strain_span_div16` (`uint16 LE`, 原始 HX711 跨度 `/ 16`)

### 4.8 `0x5E KEYMAP_OP` -> `0x5F KEYMAP_REPLY`（原生 4 层改键与 16 组宏桥接，`CAP_KEYMAP_V3 = bit17`）

- 直接读写底层 `via_keymap.c` NVS 键表与宏，USB CDC 与 BLE v3 双通道通用并与 `usevia.app` 实时同步：
  - `op=0` `GET_LAYER`：`[0, layer(0..3)]` -> `[status, 0, layer, rows(6), cols(16), customized(0/1), 96*u16LE]`
  - `op=1` `SET_KEY`：`[1, layer, row, col, kc_lo, kc_hi]` -> `[status, 1, layer, row, col, kc_lo, kc_hi]`
  - `op=2` `SET_LAYER_BATCH`：`[2, layer, 96*u16LE]` -> `[status, 2, layer]`
  - `op=3` `GET_MACRO`：`[3, macro_id(0..15)]` -> `[status, 3, macro_id, used_u16LE, cap_u16LE(512), text_len, text...]`
  - `op=4` `SET_MACRO`：`[4, macro_id(0..15), text_len(<=128), ascii_bytes...]` -> `[status, 4, macro_id, used_u16LE, cap_u16LE, text_len]`
  - `op=5` `RESET_KEYMAP`：`[5, reset_macros(0/1)]` -> `[status, 5, reset_macros]`

### 4.9 `0x60 TOUCH_CFG_GET` / `0x62 TOUCH_CFG_SET` -> `0x61 TOUCH_CFG_REPLY`（`CAP_TOUCH_BAR = bit16`）

- `GET` 空载荷；`SET` 载荷 3 字节：`[mode(0..3), flags(bit0=反转方向, bit1=1..6数字键联动灯效), sensitivity(1..5)]`。
- 响应 6 字节：`[status, hw_supported(0/1), mode, flags, sensitivity, live_pad_mask]`。
  - `mode`：`0=关闭`、`1=水平滚轮(Mouse Pan)`、`2=系统音量(Vol-/Vol+)`、`3=背光亮度(HSV-V)`。

### 4.10 `0x64 RESET_MODULE` -> `0x65 RESET_MODULE_REPLY`（分模块恢复出厂）

- 请求 1 字节：`[module_id]`（`1=灯光与电量条`、`2=改键与宏+自定义双键`、`3=旋钮预设`、`4=电源策略`、`5=触摸条`、`6=输入性能`、`0xFF=全部用户配置`；绝不擦除 Wi-Fi 密码、BLE 绑定与电机校准）。
- 响应 2 字节：`[status, module_id]`。

### 4.11 `0x66 WIFI_GET` / `0x67 WIFI_SET` -> `0x68 WIFI_REPLY`（`CAP_WIFI_NET = bit18`）

- `WIFI_GET`（空载荷）直接返回当前 Wi-Fi 与局域网服务状态；`WIFI_SET` 请求：`[op, ...]`：
  - `op=0` 重连路由器；`op=1` 断开路由器连接并暂停自动重连；
  - `op=2` 保存新凭据并立即热连：`[2, ssid_len(1..32), ssid..., pass_len(0|8..63), pass...]`；
  - `op=3` 设置 Wi-Fi 接收器 IP：`[3, ip0, ip1, ip2, ip3]`。
- `WIFI_REPLY` 响应：`[status, flags(b0=started,b1=ready,b2=connecting,b3=power_save,b4=profile_present,b5=web_running,b6=mqtt_connected,b7=mqtt_enabled), channel, rssi_i8(127=未知), ip[4], disconnect_reason_u16LE, peer_ip[4], http_port_u16LE, ssid_len, ssid..., host_len, host...]`（密码绝不回传）。

### 4.12 `0x69 NOTIFY_CFG_GET` / `0x6A NOTIFY_CFG_SET` -> `0x6B NOTIFY_CFG_REPLY`（`CAP_WIFI_NET = bit18`）

- `NOTIFY_CFG_GET`（空载荷）读取配置；`NOTIFY_CFG_SET`：
  - `op=0` 保存 Web/MQTT 配置：`[0, cfg_flags(b0=web_en,b1=mqtt_en,b2=ha_discovery,b3=knob_haptic), port_u16LE, uri_len(<=96), uri, topic_len(<=40), topic, user_len(<=32), user, pass_len(0xFF=保留原密码|0..48), pass]`；
  - `op=1` 立即触发键盘 RGB 通知光效叠加层 + 旋钮 FOC 触觉脉冲测试：`[1, effect(0=wave,1=breath,2=top,3=split), r, g, b, duration_ds(2..100, 单位0.1s), knob_pulse(0..3)]`。
- `NOTIFY_CFG_REPLY` 响应：`[status, op, cfg_flags, rt_flags(b0=web_running,b1=mqtt_connected,b2=has_password,b3=storage_ready,b4=coredump_present), port_u16LE, uri_len, uri, topic_len, topic, user_len, user]`（密码永不回传）。

### 4.13 `0x6C OTA_CTRL` -> `0x6D OTA_REPLY`（统一无线 OTA，`CAP_OTA_WIRELESS = bit19`）

- 与 Wi-Fi `POST /api/ota` 共用底层 `ota_mgr`（SHA-256 整包校验 + `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE` 自动回滚）：
  - `op=0` `STATUS`：`[0]` -> 查询当前活动槽位与目标 OTA 分区可用性；
  - `op=1` `BEGIN`：`[1, total_size_u32LE, sha256[32]]`（37 字节；若无 SHA 可 5 字节）-> 打开下一 OTA 分区；
  - `op=2` `DATA`：`[2, offset_u32LE, chunk(1..224B)]` -> 顺序写入分块（重传已写偏移幂等返回 `OK`）；
  - `op=3` `FINISH`：`[3]` -> 核对 SHA-256 与 ESP32 镜像头、切换启动槽位，返回 `ACCEPTED_REBOOT (1)` 后延时 650 ms 自动重启；
  - `op=4` `ABORT`：`[4]` -> 取消本次升级并释放句柄。
- `OTA_REPLY` 响应（18 字节）：`[status, op, running_slot(0|1), ota_supported(0|1), state(0..3), max_chunk(224), part_size_u32LE, received_u32LE, total_size_u32LE]`。

## 5. BLE GATT 扩展

1. **标准 Battery Service (`0x180F`)**
   - `Battery Level (0x2A19)`：`READ | NOTIFY | READ_ENC`，1 字节 `0..100`；电池采样无效时读取返回 `BLE_ATT_ERR_UNLIKELY`，不主动推送伪造的 `0%`。
2. **自定义控制服务 (`7db8c001-4863-4e45-a612-7c8b2aa10001`)**
   - 既有特征 `7db8c002-4863-4e45-a612-7c8b2aa10001`：保持原样（负载同步与电脑音乐/频谱流）。
   - 新增 LX v3 管理特征 `7db8c003-4863-4e45-a612-7c8b2aa10001`：`WRITE | WRITE_ENC | NOTIFY | READ_ENC`。
   - **小 MTU 分片规则**：客户端将完整 LX v3 帧按 `ATT_MTU - 3`（最小 20 字节）切分写入该特征，固件经 `lx_stream_feed_any` 重组并仅处理 `version == 3` 帧；固件响应同样编码为完整 LX v3 帧并按 `max(20, ATT_MTU - 3)` 分片 Notify 返回。
3. **3 个主机槽位地址映射**
   - 槽 0 使用与旧固件完全一致的静态随机地址（`reverse(BT_MAC) | 0xC0`），保证既有 Windows 配对无需重配；槽 1、槽 2 在低字节分别 `+1`、`+2`，使多台主机将其识别为独立蓝牙设备，避免抢连。

## 6. 收发示例与测试向量

- **请求 `INFO_GET`（`seq=0x01020304`, `session=0`, 空载荷）**：
  - 帧头：`4C 58 03 40 00 00 04 03 02 01 00 00 00 00` + 2 字节 CRC16 LE。
- **读取实时电量**：发送 `version=3, type=0x44, payload=[]`，收到 `type=0x45`，检查 `payload[0]==0 && payload[1]==1` 后再展示 `payload[2]` 百分比；若 `payload[3]==0xFF` 显示“充电状态未知”，若 `payload[4]&1` 标注“电压估算”。
- **切到蓝牙 + USB 仅管理（无 USB HID）**：发送 `version=3, type=0x46, payload=[0x01, 0x01]`，收到 `type=0x47, payload[0]==1 (ACCEPTED_REBOOT)` 后提示切换中，待设备重启并重连后发送 `0x42 STATUS_GET` 校验 `active_input==1 && active_usb_policy==1`。

## 7. 兼容矩阵

| 组合 | 行为 |
| --- | --- |
| 新上位机 + 新固件（USB/BLE） | `0x40 INFO_GET` 成功，按 `capabilities` 渲染可用功能 |
| 新上位机 + 旧固件（仅 v2） | `0x40 INFO_GET` 超时，保留 v2 `HELLO`/灯光/按键/电源/配网 |
| 旧上位机 + 新固件 | 所有 v2 帧在 USB CDC 与 BLE `7db8c002` 上保持原样兼容 |
| 原版 V0 (INA219) + 新固件 | `CAP_BATTERY_EXACT=0`、`CAP_SLE=0`，电量标注估算且 `charging=0xFF` |
| 魔改 V1 (SW6224) + 新固件 | `CAP_BATTERY_EXACT=1`、`CAP_SLE=1`，提供 SW6224 SOC 与充电状态 |
| `no-voice` 编译变体 | `CAP_VOICE=0`，v2 语音配置（CONFIG 8..11）与小智激活（16/17）返回不支持，其余管理与输入正常 |
