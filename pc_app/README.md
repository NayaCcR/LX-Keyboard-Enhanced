# 蓝星键盘上位机

> `ModdedVersion` 分支的选取合并功能目前仅在源码中提供，未发布新的 EXE/BIN。新增电源、音乐和频谱功能需要配套更新的键盘/接收器固件；原发布版程序不代表具备这些功能。变更范围见 [发布说明](../CHANGELOG.md)。

## 使用说明

Windows 10/11 x64：从[最新 Release](https://github.com/LX-DMT/LX-Keyboard/releases/latest) 下载并完整解压 `LXKeyboardSetup-Windows-x64.zip`，运行 `LXKeyboardSetup.exe`。`_internal` 必须与 EXE 一起保留，无需安装 Python。

设备配置前，将键盘切到 **USB 模式**，用数据线连接键盘的产品 USB 接口。

| 页面 | 操作 |
| --- | --- |
| 配网 | 点击“开始配网”，选择设备并填写 2.4 GHz Wi-Fi；绑定接收器时同时插入接收器，按向导验证与保存 |
| 小智 | 点击“开始配置”，按键盘播报的六位验证码到[官方控制台](https://xiaozhi.me/)绑定；更换账号先在官网解除原绑定 |
| 按键 | 参照方向键位置图，为两个可自定义按键选择功能并保存；“读取键盘”可查看当前设置 |
| 灯光 | 选择颜色、常亮/呼吸/律动/彩虹/涟漪/频谱等效果及亮度；电脑音乐使用输出设备回环采集，需单独开启推送；低电压保护开关独立保存 |
| 电源 | 读取和保存空闲熄灯时间、自动关机时间、低电量关灯百分比；0 表示关闭相应策略，关机时间不能早于熄灯时间 |

“旋钮同步”显示电脑 CPU、GPU 和内存负载，可自动或手动选择 USB、蓝牙、接收器 Wi-Fi、接收器 ESP-NOW。该选择不改变键盘的输入模式；GPU 数据缺失时通过 `0xFF` 标记，配套旋钮固件显示 `--`。自动选择优先复用本次运行中最近成功的通道，不跨上位机重启保存。

关闭窗口后继续在托盘运行，右键托盘选择“退出”才完全退出。打开“开机自启动”后，登录 Windows 时自动在托盘运行；移动程序目录后，关闭再开启此开关以更新启动路径。

语音输入由键盘发送按键，在目标输入框切到微软拼音中文状态后使用；上位机不代替键盘输入文字。

## 源码运行和打包

安装 Windows x64 Python 3.13（含 Tcl/Tk），在本目录执行：

```powershell
python -m venv .venv
.venv\Scripts\python -m pip install -r requirements.txt -r requirements-build.txt
.venv\Scripts\python main.py
.venv\Scripts\python -m PyInstaller --noconfirm LXKeyboardSetup.spec
```

输出目录为 `dist/LXKeyboardSetup/`。协议文件已包含在本目录，可单独下载、运行与打包。首次安装 Python 依赖需要联网；不需要 ESP-IDF 或额外 C 编译器。

自有部分按本目录 [LICENSE](LICENSE) 非商业许可提供；第三方依赖见 [THIRD_PARTY.md](THIRD_PARTY.md)。
