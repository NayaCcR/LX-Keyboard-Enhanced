# 蓝星键盘上位机（LX v3 控制中心）

基于 **Tauri v2 (Rust + WebView2)** + **Vite + React + TanStack Router + TanStack Query + Tailwind CSS + NyaStack (`@nayaccr/ui@0.3.0` / `@nayaccr/theme@0.2.1`)** 构建的新版 Windows 桌面端上位机（支持经典 **Dock 底部工作坞** 与 NyaStack **Deck 多窗口工作台** 切换）。

## 核心能力（v1.1.0）

- **LX v3 / v2 双协议与双通道控制**：
  - **产品 USB CDC**（`VID 0x303A` / `PID 0x4001`，打开时强制关闭 `DTR/RTS` 防止误复位）：同时支持 LX v3 控制面（`0x40..0x4B`）与 LX v2 持久化配置（灯光 `20/21`、自定义键 `18/19`、电源策略 `22/23`），连接旧版 v2 固件时自动识别并平滑降级。
  - **Windows 已配对连接蓝牙 GATT**（控制服务 `7db8c001-...` 下 LX v3 特征 `7db8c003-...`，缓存未命中时自动执行设备级 `Uncached` 重发现）：支持无线查询信息、运行状态、实时电量、一键切换连接模式及管理蓝牙多主机槽位。
- **五大 Dock 工作台页面 + 全局设置面板**：
  1. **总览与电量 (`/`)**：展示硬件变体、固件风味（标准版 / 无语音精简版）、链路运行态与 USB/`H1` 鼠标路由状态，以及后台非阻塞电池采样（百分比、充放电状态、精确库仑计/电压估算标记、端电压与电流）。
  2. **模式与蓝牙 (`/connectivity`)**：一键切换 `USB 有线 / 蓝牙 BLE / 接收器 Wi-Fi / 接收器 ESP-NOW / 星闪 SLE`（无线模式默认采用 `AUTO` 策略：插电脑保留 CDC 且 `H1` 鼠标走内置 Hub 直连电脑，拔线自动关闭 CDC 并切换为 `H1` 鼠标无线转发）；可视化管理 **3 个蓝牙设备槽位**与广播名称。
  3. **灯光工作台 (`/lighting`)**：**边修改边预览，确认后再保存到键盘**。基于魔改版实测定位板 CAD 尺寸 1:1 还原 **80 键配列 + 胶囊状态窗 + 右上 360° 完整 12 灯珠环形灯带 + 同心内嵌交互旋钮舱**（支持拖动旋钮外圈实时调色/调光、点击圆屏切表盘，并预留旋钮屏扩展槽位）；内置纯 Rust **Windows WASAPI 系统音频回环音乐律动引擎**（1024 点 Hann FFT + 8 段对数频谱与自适应量程 AGC，支持自动 / USB / 蓝牙 `7db8c002` / 接收器 Wi-Fi / 接收器 ESP-NOW 四通道 `25Hz` 实时推送与配置任务协作让出），并联动上方 80 键与 360° 灯环实时跳动。
  4. **按键与电源 (`/settings`)**：方向簇上方左右两颗自定义键可视化配置、空闲自动熄灯/自动关机/低电量关灯阈值设置，以及 **环形电量条 7 色可定制调色板**（`CONTROL op 36/37`，支持 10 灯电量与充电态动态仿真、快捷配色主题与 NVS 回读校验）。
  5. **固件烧录 (`/firmware`)**：基于 `espflash` 的零 Python 依赖纯 Rust **UART 串口烧录中心**，支持从 **GitHub / Gitee / CNB** 拉取 Releases 固件包（SHA-256 校验）或自选本地 `.zip` / `.bin`，自动识别 CH342 / CH343 / CP210x 下载口、拦截产品运行态 USB 口误刷、校验 `esp_app_desc` 防止三端错刷，支持「仅升级主程序（键盘/接收器 `0x10000`、旋钮 `0x20000` 保留配置）」与「全量出厂烧录」。
  6. **全局设置抽屉**：右上角「设置」按钮集中管理三渠道固件下载源地址与 **开发者选项**（按需展开手动 USB 角色覆写、蓝牙发射功率、底层 `CAP_*` 掩码矩阵、`#灯珠号` 标定及烧录波特率/手动 BOOT/整片擦除/`espflash` 终端日志）。

## 常用开发与打包命令

开发阶段通过相对路径 `link:../../NyaStack/packages/*` 链接 `@nayaccr/theme`、`@nayaccr/ui`、`@nayaccr/utils`。在 `new_pc_app/` 目录执行：

```powershell
# 安装依赖
pnpm install

# 启动桌面开发模式（前端 HMR + Rust 后端）
pnpm tauri:dev

# 类型检查与前端构建
pnpm typecheck
pnpm build

# 运行 Rust 协议、v3 报文、烧录防呆与配置校验单元测试
cargo test --manifest-path src-tauri/Cargo.toml

# 打包 Release EXE 与 Windows NSIS 安装包
pnpm tauri:build
```

打包产物位于：
- 独立可执行文件：`src-tauri/target/release/lx-keyboard-desktop.exe`
- Windows NSIS 安装包：`src-tauri/target/release/bundle/nsis/LXKeyboardSetup_1.1.0_x64-setup.exe`

## 官方三远端仓库

- GitHub：<https://github.com/NayaCcR/LX-Keyboard-Enhanced>
- Gitee：<https://gitee.com/liu-xueyang/LX-Keyboard-Enhanced>
- CNB：<https://cnb.cool/NayaCcR/LX-Keyboard-Enhanced>
