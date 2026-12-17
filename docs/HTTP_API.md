# 上位机本地 HTTP 控制与自动化 API 文档

[返回首页](../README.md) · [协议与配置边界](PROTOCOLS.md) · [LX v3 轻量控制协议](../keyboard/components/protocol/LX_V3.md)

桌面端上位机（`lx-keyboard-desktop`）内置了一个面向本地自动化脚本（Stream Deck、AutoHotkey、Raycast、Python / PowerShell 脚本）与无硬件联调的轻量级 HTTP JSON 接口服务。

---

## 1. 安全边界与启用方式（必读）

1. **严格仅限本机回环访问**：服务固定绑定在 `http://127.0.0.1:3233`，绝不监听 `0.0.0.0` 或局域网网卡，外部设备无法访问。
2. **「开发者选项」门控开关**：
   - 出厂默认**关闭**。
   - 未开启开发者选项时，访问任意接口均立即返回 **`HTTP 403 Forbidden`**，不执行任何硬件或系统操作：
     ```json
     {
       "ok": false,
       "code": "DEVELOPER_MODE_REQUIRED",
       "port": 3233,
       "error": "本地 HTTP API 未启用：请先在上位机右上角「设置 → 开发者选项」中打开开关。"
     }
     ```
   - **启用方法**：点击上位机右上角 **「设置」→ 打开「开发者选项」开关**，接口即刻解锁生效（右上角按钮会显示 `DEV` 徽章），无需重启程序；关闭开关则立即重新锁定。
3. **通用请求与响应约定**：
   - 请求编码：`Content-Type: application/json; charset=utf-8`（常用动作接口同时支持 URL Query 参数便捷调用）。
   - 跨域支持：内建 `Access-Control-Allow-Origin: *` 与 `OPTIONS` 预检响应，支持本地浏览器插件或 Web 面板直连。
   - 成功响应：`HTTP 200 OK`，结构为 `{"ok": true, "data": ...}`。
   - 错误响应：`HTTP 400 / 403 / 404 / 413 / 500`，结构为 `{"ok": false, "error": "错误原因说明"}`。
   - 多设备指定目标（可选）：若同时连接了多把键盘，可在 Query（`?transport=usb&targetId=COM5` 或 `?port=COM5`）或 JSON Body（`{"target": {"transport": "usb", "id": "COM5"}}`）中指定；省略时自动按「优先产品 USB CDC，其次已连接 BLE v3 键盘」选择。

---

## 2. 接口速览总表

| 分组 | 方法 | 路径 | 功能说明 |
| --- | :---: | --- | --- |
| **系统状态** | `GET` | `/api/v1/health` | 获取上位机版本、已发现键盘、旋钮状态、音乐律动与磁吸小键盘全量快照 |
| | `GET` | `/api/v1/endpoints` | 返回所有可用 HTTP API 路由的自描述 JSON 目录（根路径 `/` 同效） |
| **键盘与蓝牙** | `GET` | `/api/v1/device/targets` | 扫描当前在线的 USB CDC 键盘/接收器与 Windows 已连接 BLE 键盘 |
| | `GET` | `/api/v1/device/overview` | 探测目标键盘 `LX v3` 固件信息、`CAP_*` 能力位、运行状态与实时电池数据 |
| | `GET` | `/api/v1/device/battery` | 快速刷新键盘链路运行态与电量/充放电电流快照 |
| | `POST` | `/api/v1/device/mode` | 切换键盘输入通道（`usb/ble/wifi/espnow/sle`）与 USB 角色策略 |
| | `GET` | `/api/v1/device/ble` | 读取蓝牙连接状态、活动主机槽位（`0..2`）、配对数、RSSI 与发射功率档 |
| | `POST` | `/api/v1/device/ble/action` | 执行蓝牙切换主机槽位、开启新配对、断开、清除绑定、改功率或改名 |
| **灯光与律动** | `GET` | `/api/v1/lighting` | 读取键盘当前 RGB 灯效模式（`0..14`）、HSV 颜色、速度与低压保护 |
| | `POST` | `/api/v1/lighting` | 修改并持久化键盘 RGB 灯效（支持直接传 `hex: "#38BDF8"` 或 `hue/saturation/value`） |
| | `GET` | `/api/v1/music` | 查询电脑 WASAPI 8 段频谱音乐律动引擎运行状态与实时频段电平 |
| | `POST` | `/api/v1/music/start` | 启动电脑音频内录音乐律动推流（25 Hz） |
| | `POST` | `/api/v1/music/stop` | 停止电脑音乐律动推流 |
| **按键与电源** | `GET` / `POST` | `/api/v1/keys` | 读取或写入方向簇上方左右两颗自定义功能键（含 NVS 回读校验） |
| | `GET` / `POST` | `/api/v1/power` | 读取或写入三级空闲节能策略（熄灯 / 伪关机秒醒 / 真关机 / 低电量关灯） |
| | `GET` / `POST` | `/api/v1/battery-palette` | 读取或写入环形电量条 7 槽自定义 RGB 调色板 |
| **智能电机旋钮** | `GET` | `/api/v1/knob/state` | 获取旋钮当前预设、实时虚拟/伺服轴角、步进计数与 FOC 阻尼配置 |
| | `GET` / `POST` | `/api/v1/knob/config` | 从键盘 NVS 读取或写入完整的 4 组旋钮自定义按键/多媒体/滚轮预设 |
| | `POST` / `GET` | `/api/v1/knob/rotate` | **驱动旋钮旋转**：按步数（`steps`）或精确角度（`degrees`）驱动 FOC 电机并可选触发绑定快捷键 |
| | `POST` / `GET` | `/api/v1/knob/press` | 触发旋钮短按确认（或 `longPress=true` 长按退回原厂菜单） |
| | `POST` / `GET` | `/api/v1/knob/pulse` | 驱动旋钮无刷电机输出一次触觉震动脉冲（`strength: 1..3`） |
| | `POST` / `GET` | `/api/v1/knob/preset` | 切换旋钮生效预设槽位（`0..3`）或开关「自定义快捷键模式」（`customMode`） |
| | `POST` / `GET` | `/api/v1/knob/haptic` | 实时切换旋钮 11 种 SmartKnob FOC 电机力反馈阻尼手感（`profileId: 0..10`） |
| **磁吸小键盘** | `GET` | `/api/v1/keypad/status` | 获取模块化磁吸小键盘（`ESP32-P4 + C6`）连接、左右吸附侧、顶盖形态与电脑遥测 |
| | `POST` / `GET` | `/api/v1/keypad/connect` | 手动连接到指定 `host` 与 `port` 的小键盘 WebSocket / REST 服务 |
| | `POST` / `GET` | `/api/v1/keypad/disconnect` | 断开当前磁吸小键盘连接 |
| | `GET` / `POST` | `/api/v1/keypad/keymap` | 读取或保存 21 键 `74HC165D` 机械轴座盖板键位映射 |
| | `GET` / `POST` | `/api/v1/keypad/macros` | 读取或保存磁吸小键盘多步组合宏列表 |
| | `POST` / `GET` | `/api/v1/keypad/macro/play` | 按宏名称触发执行一条小键盘快捷宏 |
| | `POST` | `/api/v1/keypad/led` | 设置磁吸小键盘 RGB 氛围灯参数 |
| | `POST` / `GET` | `/api/v1/keypad/sim` | 无硬件软件仿真触发（`snap_left / snap_right / detach / swap_screen / swap_matrix / toggle_usb_drive / press_key`） |

---

## 3. 核心接口详细说明与示例

### 3.1 智能电机旋钮远程旋转与自定义按键 (`/api/v1/knob/*`)

蓝星旋钮内置 7 极对无刷电机（6-PWM SimpleFOC 驱动）与 `AS5047` 磁编码器，经键盘内部 UART（`LX v1` `0x85/0x86`）与主键盘 `LX v3`（`0x4C..0x51`，能力位 `CAP_KNOB_CTRL`）受控，支持 **USB 有线** 与 **BLE v3 无线** 双通道远程驱动。

#### (1) 驱动旋钮旋转：`POST /api/v1/knob/rotate`

- **按格步进旋转**（推荐，同步推进棘轮档位并可选执行当前预设绑定的快捷键）：
  ```bash
  curl -X POST http://127.0.0.1:3233/api/v1/knob/rotate \
    -H "Content-Type: application/json" \
    -d '{"steps": 3, "triggerAction": true, "holdDown": false}'
  ```
  - `steps`（`int`，`-32..32`，非 0）：正数顺时针旋转，负数逆时针旋转。
  - `triggerAction`（`bool`，默认 `true`）：旋转同时是否触发该方向绑定的键盘按键/多媒体/滚轮动作。
  - `holdDown`（`bool`，默认 `false`）：为 `true` 时触发「按住 + 旋转」二层功能。

- **按精确角度伺服旋转**（纯物理角度定位，`-720..720` 度）：
  ```bash
  curl -X POST http://127.0.0.1:3233/api/v1/knob/rotate \
    -H "Content-Type: application/json" \
    -d '{"degrees": -90, "triggerAction": false}'
  ```

- **Query 简写调用**：
  ```bash
  curl "http://127.0.0.1:3233/api/v1/knob/rotate?steps=-2&triggerAction=true"
  ```

#### (2) 切换 FOC 电机力反馈阻尼手感：`POST /api/v1/knob/haptic`

```bash
curl -X POST http://127.0.0.1:3233/api/v1/knob/haptic \
  -H "Content-Type: application/json" \
  -d '{"profileId": 4}'
```

常用 `profileId` 取值：
- `0`：无极顺滑（0 棘轮自由滚动）
- `1`：1° 极细飞梭（360 档/圈）
- `2`：100 档单圈边界（带首尾电子止挡墙）
- `4`：3° 细腻棘轮（视频剪辑逐帧飞梭推荐）
- `7`：32 档重机械棘轮（清脆防误触段落）
- `8`：32 档轻柔机械棘轮
- `9`：磁吸锚点吸附轨
- `10`：±6 档弹簧回中拨杆（60° 大跨距回中力感）

#### (3) 切换生效预设与自定义快捷键模式：`POST /api/v1/knob/preset`

```bash
curl -X POST http://127.0.0.1:3233/api/v1/knob/preset \
  -H "Content-Type: application/json" \
  -d '{"presetIndex": 1, "customMode": true}'
```
- `presetIndex`（`0..3`）：切换至第 1～4 组预设并同步更新旋钮圆屏标题与电机阻尼。
- `customMode`（`bool`）：`true` 让实体旋钮进入 Custom 快捷键发送模式；`false` 退回原厂菜单模式。

#### (4) 触发短按确认与触觉脉冲：`POST /api/v1/knob/press` & `/api/v1/knob/pulse`

```bash
# 模拟短按旋钮
curl -X POST http://127.0.0.1:3233/api/v1/knob/press -H "Content-Type: application/json" -d '{"longPress": false}'

# 1:1 绝对角度伺服：驱动实体旋钮直接转到指定罗盘角（0.0°..359.9°，顺时针递增）
curl -X POST http://127.0.0.1:3233/api/v1/knob/rotate -H "Content-Type: application/json" -d '{"targetAngle": 180.0, "triggerAction": true}'

# 发送一次电机强震触觉确认脉冲 (strength: 1=短促咔哒, 2=轻柔, 3=强震)
curl -X POST http://127.0.0.1:3233/api/v1/knob/pulse -H "Content-Type: application/json" -d '{"strength": 3}'
```

#### (4b) 调整旋钮应变片按压触发力度、防抖与空载去皮归零：`POST /api/v1/knob/strain`

```bash
# 将应变片触发阈值调低至校准跨度的 50%（原版为 125%），防抖设为 80ms，并持久化写入旋钮 NVS
curl -X POST http://127.0.0.1:3233/api/v1/knob/strain \
  -H "Content-Type: application/json" \
  -d '{"pressPct": 50, "debounceMs": 80, "saveNvs": true}'

# 空载去皮归零（手指松开不碰旋钮时调用，保持校准量程不变消除零点温漂）
curl -X POST http://127.0.0.1:3233/api/v1/knob/strain \
  -H "Content-Type: application/json" \
  -d '{"tareZero": true, "saveNvs": true}'
```

#### (5) 读取与自定义全部 4 组旋钮按键预设：`GET / POST /api/v1/knob/config`

每组预设包含 `cw`（顺时针）、`ccw`（逆时针）、`click`（短按）、`holdCw`（按住顺时针二层）、`holdCcw`（按住逆时针二层）共 5 个触发槽位，每个槽位支持 5 种 `kind`：
- `"key"`：任意 USB HID 键盘按键 + 修饰键位掩码（`modifier`: `0x01=Ctrl`, `0x02=Shift`, `0x04=Alt`, `0x08=Win`；如 `Ctrl+Z` 为 `{"kind": "key", "modifier": 1, "keycode": 29, "pulses": 1}`）。
- `"consumer"`：16 位多媒体控制码（如 `0x00E9` 音量+、`0x00EA` 音量-、`0x00CD` 播放/暂停、`0x00B5` 下一曲、`0x00B6` 上一曲）。
- `"mouse"`：`mouseSubkind=0` 垂直滚轮、`1` 横向平移滚轮、`2` 鼠标按键（`mouseAmount` 为滚动步幅 `-8..8` 或按键掩码 `1=左/2=右/4=中`）。
- `"builtin"`：键盘硬件联动（`builtinOp`: `1=亮度+`, `2=亮度-`, `3=色相+`, `4=色相-`, `5=下一灯效`, `6=语音静音`, `7=循环切换下一组旋钮预设`, `8=电量屏闪现`）。
- `"none"`：不执行动作。

---

### 3.2 键盘连接模式、蓝牙槽位与 RGB 灯效

#### (1) 切换输入通道与蓝牙槽位

```bash
# 切换到蓝牙模式，USB 角色使用自动检测 (auto)
curl -X POST http://127.0.0.1:3233/api/v1/device/mode \
  -H "Content-Type: application/json" \
  -d '{"mode": "ble", "usbPolicy": "auto"}'

# 切换蓝牙到第 2 号主机槽位（slot 取值 0..2）
curl -X POST http://127.0.0.1:3233/api/v1/device/ble/action \
  -H "Content-Type: application/json" \
  -d '{"kind": "selectSlot", "slot": 1}'
```

#### (2) 一行设置键盘 RGB 背光颜色与灯效模式

`POST /api/v1/lighting` 支持直接传入 `#RRGGBB` 十六进制颜色（自动换算为固件 0..255 HSV），未传字段自动继承键盘当前值：

```bash
# 切换为呼吸灯 (mode=1)，颜色设为冰川青 #38BDF8，速度 70
curl -X POST http://127.0.0.1:3233/api/v1/lighting \
  -H "Content-Type: application/json" \
  -d '{"mode": 1, "hex": "#38BDF8", "speed": 70}'
```

灯效 `mode` 编号：`0=常亮`、`1=呼吸`、`2=环境麦律动`、`5=关闭装饰灯`、`6=彩虹·流动`、`7=彩虹·漂移`、`8=彩虹·擦除`、`9=电脑音乐律动`、`10=音乐涟漪`、`11=彩虹涟漪`、`12=区域涟漪`、`13=频谱·渐进`、`14=频谱·翻转`。

---

### 3.3 模块化磁吸小键盘控制与无硬件仿真 (`/api/v1/keypad/*`)

```bash
# 播放磁吸副屏上的组合键宏
curl -X POST http://127.0.0.1:3233/api/v1/keypad/macro/play \
  -H "Content-Type: application/json" \
  -d '{"name": "复制"}'

# 无硬件仿真：模拟磁吸小键盘吸附到主键盘右侧（触发上位机右侧边缘磁吸飞入弹窗与接缝光波）
curl -X POST http://127.0.0.1:3233/api/v1/keypad/sim \
  -H "Content-Type: application/json" \
  -d '{"action": "snap_right"}'

# 无硬件仿真：热更换顶盖为 21 键 74HC165D 机械轴座并模拟按下第 8 号键
curl "http://127.0.0.1:3233/api/v1/keypad/sim?action=swap_matrix"
curl "http://127.0.0.1:3233/api/v1/keypad/sim?action=press_key&key=8"

# 无硬件仿真：模拟拔下分离
curl "http://127.0.0.1:3233/api/v1/keypad/sim?action=detach"
```

> 兼容性别名：当开启「开发者选项」后，早期简写调试路径 `/snap_left`、`/snap_right`、`/detach`、`/swap_screen`、`/swap_matrix`、`/toggle_usb`、`/press_key?key=N` 仍继续兼容可用。

---

## 4. PowerShell 与 Python 调用示例

### PowerShell (`Invoke-RestMethod`)

```powershell
# 查看全系统健康状态
Invoke-RestMethod -Uri "http://127.0.0.1:3233/api/v1/health"

# 驱动智能旋钮顺时针旋转 2 格
Invoke-RestMethod -Method Post -Uri "http://127.0.0.1:3233/api/v1/knob/rotate" `
  -ContentType "application/json" `
  -Body '{"steps": 2, "triggerAction": true}'
```

### Python（零第三方依赖）

```python
import json
import urllib.request

def lx_api(path: str, payload: dict | None = None) -> dict:
    data = json.dumps(payload).encode("utf-8") if payload is not None else None
    req = urllib.request.Request(
        f"http://127.0.0.1:3233{path}",
        data=data,
        method="POST" if data is not None else "GET",
        headers={"Content-Type": "application/json"} if data else {},
    )
    with urllib.request.urlopen(req, timeout=3.0) as resp:
        return json.loads(resp.read().decode("utf-8"))

# 切换到第 2 组旋钮预设（剪辑逐帧飞梭）并顺时针转 3 格
lx_api("/api/v1/knob/preset", {"presetIndex": 1, "customMode": True})
print(lx_api("/api/v1/knob/rotate", {"steps": 3, "triggerAction": True}))
```
