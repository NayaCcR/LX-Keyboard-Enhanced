# 协议与配置边界

[返回工程](../README.md)

## 两套协议

| 协议 | 链路 | 实现 |
| --- | --- | --- |
| LX v1 | 键盘 ↔ 旋钮 UART，115200 8N1 | [旋钮协议文档](https://github.com/LX-DMT/LX-Keyboard/blob/main/knob/docs/host_link/proto.md) |
| LX v2 | 产品 CDC、键盘/接收器无线、配置和控制 | [头文件](../components/protocol/include/lx_protocol.h)、[C/Python 实现](../components/protocol/) |

LX v2 最大帧 250 字节，字段为 `4C 58` 帧头、版本 2、类型、uint16 载荷长度、uint32 序列号、uint32 启动会话、载荷、CRC16。多字节整数小端；载荷最大 234 字节，CRC16-CCITT 初值 `FFFF`、多项式 `1021`，覆盖 CRC 前全部字节。

| 类型 | 编号 |
| --- | --- |
| KEYBOARD / ACK / KEEPALIVE | 1 / 2 / 3 |
| LED_STATE（预留） / MOUSE / CONSUMER | 4 / 5 / 6 |
| HELLO / RELEASE / HOST_STATS | 7 / 8 / 9 |
| TEXT / CONFIG（含保留字段） | 10 / 11 |
| CONTROL / CONTROL_REPLY | 12 / 13 |
| SETUP / SETUP_REPLY | 14 / 15 |
| ACTIVATION / ACTIVATION_REPLY | 16 / 17 |
| CUSTOM_KEYS / CUSTOM_KEYS_REPLY | 18 / 19 |
| LIGHTING / LIGHTING_REPLY | 20 / 21 |
| POWER / POWER_REPLY | 22 / 23 |

`CONTROL` 扩展操作码（其中 `op 34..37` 与磁吸小键盘链路贡献：**来自清秋**）：

- `op 32`：切换输入模式；`op 33`：提交电脑 `CPU / GPU / RAM` 负载与目标 MAC。
- `op 34`：电脑音乐电平与律动/频谱参数（`34,level[,base[,radius[,hue[,dir]]]]`，`level` 0..255，`base` 涟漪底色百分比 0..40，`radius` 区域涟漪半键半径 4..20，`hue` 色相偏移 0..180°，`dir` 频谱方向 0 默认 / 1 翻转；300 ms 无数据自动衰减到 0，不写 NVS）。
- `op 35`：8 段对数频谱电平（`35,b0..b7`，每段 0..255，200 ms 无数据自动衰减）。
- `op 36`：电量条 7 色调色板单槽写入（`36,slot,r,g,b`，`slot` 0..4 对应 `≥80% / ≥60% / ≥40% / ≥20% / ≥10%` 档位色，`5` 为跌破阈值没电色，`6` 为 USB/充电中统一颜色；内存标脏后由灯光任务统一写入 NVS `lx_dev/batt_pal`）。
- `op 37`：电量条 7 色调色板读取（`37,first`，返回 10 字节：`first` + 连续 3 个槽位的 RGB，越界槽位补 0）。

`POWER` / `POWER_REPLY`（22 / 23）支持双子版本并存：

- `ver = 1`（兼容旧版 `pc_app`）：读取 `[1, 0]`，写入 `[1, 1, lights_u32, shutdown_u32, low_batt_u8]`（11 字节），应答固定 13 字节 `[1, op, rc_u16, lights_u32, shutdown_u32, low_batt_u8]`。
- `ver = 2`（三级电源阶梯，含伪关机深度待机）：读取 `[2, 0]`，写入 `[2, 1, lights_u32, standby_u32, shutdown_u32, low_batt_u8]`（15 字节），应答固定 17 字节 `[2, op, rc_u16, lights_u32, standby_u32, shutdown_u32, low_batt_u8]`（NVS 键 `lx_dev/low_stby_s`，任意大于 0 的级别须满足 `lights <= standby <= shutdown`，`0` 表示关闭该级别）。

此外，产品 USB CDC 与 BLE GATT（`7db8c003-...`）同时支持独立线版本 `version = 3` 的轻量控制协议，详见 [LX_V3.md](../components/protocol/LX_V3.md)。磁吸小键盘通过电源 I2C0（`0x50`，100 kHz）轮询 8 字节 HID 报文并接收 7 字节 `[0x01, enable, mode, h, s, v, speed]` 灯效同步帧。

协议枚举中的保留编号不代表启用相应功能；本版不提供 Wi-Fi 直连电脑输入和上位机代打。接入时以当前处理函数的参数校验与返回值为准。

## 首次配置事务

[device_setup.c](../components/network_link/device_setup.c) 实现产品 USB 配置事务：读取身份 → 开始会话 → 暂存网络和对端身份/密钥 → 验证 → 提交 → 封存。中途失败可回滚，未封存事务在重启时恢复原配置。每台设备保存的是对端身份和共享密钥，双方均需配置。

`SETUP` op1 查询；op2 用 16 字节非零随机会话 token 开始；其余会话请求携带同一 token。op3 暂存 Wi-Fi；op4 暂存对端 6 字节 MAC 与 16 字节配对密钥；op6 验证；op7 状态；op8 提交；op9 回滚；op10 封存；op11/12 扫描/读取 AP。op5 PC 配对在本版拒绝。

这是一份阅读源码的索引，不是可直接执行的配置脚本。客户端需处理双设备失败回滚、会话超时和确认，不能只发送提交就视为成功。状态读取不回显网络密码和绑定密钥。发布副本未配置时返回无对端，不回退到开发板地址。

## 数据链路说明

接收器模式由键盘选择。Wi-Fi 输入使用 TCP；ESP-NOW 保持报文边界，USB/TCP 按长度及 CRC 解析。状态心跳用于修复释放状态，断线后不会重放所有离线短按。接收器 ACK 表示接收端处理，并不等于目标应用已收到文字。

电脑负载信息可通过控制回传到键盘，再编码为旋钮 LX v1 帧；USB、BLE 与接收器控制路径的可用性不同于实体输入模式。USB 配网、自定义按键、灯光配置目前不能据此推断为全通道配置。

小智服务使用自己的 WebSocket / 音频协议，与 LX 帧协议独立。
