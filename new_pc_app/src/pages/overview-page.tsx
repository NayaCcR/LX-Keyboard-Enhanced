import React, { useEffect, useState } from "react";
import { Link } from "@tanstack/react-router";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  CopyButton,
  EmptyState,
  PageHeader,
  ProgressBar,
  StatCard,
  StatusBadge,
  Switch,
} from "@nayaccr/ui";
import {
  BatteryCharging,
  BatteryFull,
  Bluetooth,
  Cable,
  Cpu,
  HardDriveDownload,
  RefreshCw,
  ShieldCheck,
  Sparkles,
  SlidersHorizontal,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { useAppPreferences } from "@/components/providers/preferences-provider";
import { DiagLogCard } from "@/components/overview/diag-log-card";
import { TypingHeatmapCard } from "@/components/overview/typing-heatmap-card";
import type { CapabilityFlags } from "@/lib/tauri";

function formatUptime(ms: number): string {
  const totalSec = Math.floor(ms / 1000);
  const hours = Math.floor(totalSec / 3600);
  const mins = Math.floor((totalSec % 3600) / 60);
  const secs = totalSec % 60;
  if (hours > 0) return `${hours} 小时 ${mins} 分 ${secs} 秒`;
  if (mins > 0) return `${mins} 分 ${secs} 秒`;
  return `${secs} 秒`;
}

const CAPABILITY_ITEMS: ReadonlyArray<{
  key: keyof Omit<CapabilityFlags, "raw">;
  code: string;
  label: string;
  hint: string;
}> = [
  { key: "battery", code: "CAP_BATTERY", label: "电池采样", hint: "支持后台缓存非阻塞电量查询" },
  {
    key: "batteryExact",
    code: "CAP_BATTERY_EXACT",
    label: "精确电量计",
    hint: "SW6224 库仑计精确百分比（否则为电压估算）",
  },
  {
    key: "usbCdcOnly",
    code: "CAP_USB_CDC_ONLY",
    label: "仅 CDC 模式",
    hint: "支持插 USB 充电/调参而禁用 USB HID 打字",
  },
  {
    key: "bleMgmt",
    code: "CAP_BLE_MGMT",
    label: "蓝牙槽位管理",
    hint: "支持 3 主机绑定槽位、功率调节与改名",
  },
  {
    key: "bleBas",
    code: "CAP_BLE_BAS",
    label: "系统蓝牙电量",
    hint: "暴露标准 GATT Battery Service (0x180F)",
  },
  { key: "sle", code: "CAP_SLE", label: "星闪 SLE", hint: "板载外置星闪键盘转发模组（改版硬件）" },
  {
    key: "voice",
    code: "CAP_VOICE",
    label: "语音子系统",
    hint: "标准固件编译语音识别与采集；无语音精简版关闭",
  },
  { key: "lighting", code: "CAP_LIGHTING", label: "RGB 灯光协议", hint: "支持 13 种灯效、HSV 与低压保护读写" },
  {
    key: "customKeys",
    code: "CAP_CUSTOM_KEYS",
    label: "自定义双键",
    hint: "支持方向簇上方左/右自定义键持久化",
  },
  {
    key: "powerPolicy",
    code: "CAP_POWER_POLICY",
    label: "电源节能策略",
    hint: "支持空闲自动熄灯、自动关机与低电关灯阈值",
  },
  {
    key: "knobCtrl",
    code: "CAP_KNOB_CTRL",
    label: "旋钮联动控制",
    hint: "支持通过键盘链路读写旋钮阻尼手感、屏显与应用设置",
  },
  {
    key: "hotSwitch",
    code: "CAP_HOT_SWITCH",
    label: "五模零重启热切",
    hint: "Pure 版常驻 TinyUSB Device，五模切换零重启且不断开 USB 串口",
  },
  {
    key: "diagLog",
    code: "CAP_DIAG_LOG",
    label: "环形诊断黑匣子",
    hint: "PSRAM 常驻 256 条系统/蓝牙/模式日志与 120 点电池轨迹（全版本）",
  },
  {
    key: "nkroEager",
    code: "CAP_NKRO_EAGER",
    label: "极速防抖 + NKRO",
    hint: "非对称 Eager-Press 0ms 触发防抖 + USB Report ID 4 全键无冲",
  },
  {
    key: "viaRaw",
    code: "CAP_VIA_RAW",
    label: "内置 VIA v11",
    hint: "USB Raw HID (0xFF60:0x61) 支持 usevia.app 4 层全键改键与 16 组宏",
  },
  {
    key: "typingHud",
    code: "CAP_TYPING_HUD",
    label: "热力图与 WPM HUD",
    hint: "80 键打字热力图 + 旋钮圆屏 270° 实时 WPM 手速表与 KVM 弹窗",
  },
  {
    key: "touchBar",
    code: "CAP_TOUCH_BAR",
    label: "前缘电容触摸条",
    hint: "V1 前缘 6 格金属电容触摸条横滑手势（水平滚轮/音量/亮度）",
  },
  {
    key: "keymapV3",
    code: "CAP_KEYMAP_V3",
    label: "原生可视化改键",
    hint: "LX v3 4 层 80 键动态改键与 16 组文本宏（与 VIA 实时同步）",
  },
  {
    key: "wifiNet",
    code: "CAP_WIFI_NET",
    label: "Wi-Fi Web & MQTT",
    hint: "无线配网、内置轻网页控制台、mDNS 发现与 MQTT 通知光波/震动联动",
  },
  {
    key: "otaWireless",
    code: "CAP_OTA_WIRELESS",
    label: "统一无线 OTA",
    hint: "Wi-Fi HTTP 秒刷 + BLE 兜底双槽 OTA，支持 SHA-256 校验与异常自动回滚",
  },
];

export function OverviewPage() {
  const { developerMode } = useAppPreferences();
  const {
    desktopReady,
    resolvedTarget,
    overview,
    overviewLoading,
    overviewError,
    targetsLoading,
    rescanTargets,
    refreshRuntimeSnapshot,
  } = useDeviceConnection();

  const [autoPoll, setAutoPoll] = useState(false);
  const [refreshingRuntime, setRefreshingRuntime] = useState(false);

  useEffect(() => {
    if (!autoPoll || !desktopReady || !resolvedTarget || !overview?.v3Supported) {
      return;
    }
    const timer = window.setInterval(() => {
      void refreshRuntimeSnapshot().catch(() => {
        /* 单次轮询超时静默忽略，避免打断用户 */
      });
    }, 3000);
    return () => window.clearInterval(timer);
  }, [autoPoll, desktopReady, overview?.v3Supported, refreshRuntimeSnapshot, resolvedTarget]);

  const handleQuickRefresh = async () => {
    setRefreshingRuntime(true);
    try {
      if (resolvedTarget && overview?.v3Supported) {
        await refreshRuntimeSnapshot();
      } else {
        await rescanTargets();
      }
    } finally {
      setRefreshingRuntime(false);
    }
  };

  const info = overview?.info;
  const status = overview?.status;
  const battery = overview?.battery;

  const batteryPct = battery?.valid && battery.percent !== null ? battery.percent : null;
  const batteryBarVariant =
    batteryPct === null
      ? "primary"
      : batteryPct <= 20
        ? "destructive"
        : batteryPct <= 45
          ? "warning"
          : "success";

  return (
    <div className="mx-auto flex w-full max-w-5xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="LX Protocol v3 · Overview"
        title="设备总览与实时电量"
        description="统一读取硬件变体、固件编译风味、能力位矩阵、输入链路状态与后台非阻塞电池采样。"
        actions={
          <>
            {overview?.v3Supported && (
              <label className="flex items-center gap-2 rounded-xl border border-border/80 bg-card/75 px-3 py-1.5 text-xs text-muted-foreground">
                <span>3 秒自动刷新</span>
                <Switch size="sm" checked={autoPoll} onCheckedChange={setAutoPoll} />
              </label>
            )}
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={overviewLoading || targetsLoading || refreshingRuntime}
              onClick={() => void handleQuickRefresh()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${
                  overviewLoading || refreshingRuntime ? "animate-spin" : ""
                }`}
              />
              立即刷新
            </Button>
          </>
        }
      />

      {!desktopReady && (
        <Card className="border-amber-500/40 bg-amber-500/5">
          <CardContent className="p-4 text-sm text-amber-600 dark:text-amber-400">
            当前处于浏览器开发视图，无法直接访问系统 USB 串口与 WinRT 蓝牙句柄；您仍可前往「灯光工作台」体验完整实时键盘实例预览。
          </CardContent>
        </Card>
      )}

      {desktopReady && !resolvedTarget && (
        <Card>
          <EmptyState
            loading={targetsLoading}
            loadingLabel="正在检索产品 USB 串口与已连接蓝牙键盘…"
            empty={!targetsLoading}
            icon={<Cable className="h-8 w-8" />}
            emptyTitle="未检测到已连接的蓝星键盘"
            emptyDescription="请通过产品 USB 接口连接键盘（支持 HID+CDC 或仅 CDC 模式），或在 Windows 蓝牙中连接已配对的 LX Keyboard 后点击刷新。"
            action={
              <div className="flex flex-wrap items-center justify-center gap-2">
                <Button variant="default" size="sm" onClick={() => void rescanTargets()}>
                  重新扫描设备
                </Button>
                <Link to="/lighting">
                  <Button variant="outline" size="sm">
                    先体验离线灯光预览台
                  </Button>
                </Link>
                <Link to="/firmware">
                  <Button variant="outline" size="sm">
                    <HardDriveDownload className="mr-1.5 h-3.5 w-3.5" />
                    打开固件烧录中心
                  </Button>
                </Link>
              </div>
            }
          />
        </Card>
      )}

      {resolvedTarget && overviewError && (
        <Card>
          <EmptyState
            error={overviewError}
            retryLabel="重试读取"
            onRetry={() => void rescanTargets()}
          />
        </Card>
      )}

      {resolvedTarget && overviewLoading && !overview && (
        <Card>
          <EmptyState loading loadingLabel="正在与键盘握手并查询 LX v3 能力描述…" />
        </Card>
      )}

      {/* 连接到了尚未暴露 LX v3 的旧版 v2 固件或 Windows 蓝牙旧缓存 */}
      {overview && !overview.v3Supported && (
        <Card className="border-amber-500/40 bg-card/90">
          <CardHeader>
            <div className="flex flex-wrap items-center justify-between gap-2">
              <CardTitle className="text-lg">
                {overview.transport === "ble"
                  ? `蓝牙键盘未启用 LX v3 管理通道（${overview.displayName}）`
                  : `检测到旧版 LX v2 固件（${overview.displayName}）`}
              </CardTitle>
              <StatusBadge status="warning" label="兼容模式 (Protocol v2)" />
            </div>
            <CardDescription>
              {overview.transport === "ble"
                ? "当前蓝牙连接未发现 LX v3 管理特征 (7db8c003)：① 若键盘尚未刷写本次新编译的 LX v3 固件，属正常现象，可前往「固件烧录」刷入新固件（或插上 USB 使用旧版灯光/按键/电源配置）；② 若刚刷完 LX v3 固件仍出现此提示，说明 Windows 缓存了升级前的旧蓝牙 GATT 表，请在系统蓝牙设置中「删除设备」后重新配对一次即可。"
                : "当前键盘固件尚未包含 LX v3 控制面（0x40..0x4B），因此无法读取电量、切换仅 CDC 策略或管理蓝牙 3 槽位；但原有的 USB 灯光、自定义键与电源策略功能均可正常使用。"}
            </CardDescription>
          </CardHeader>
          <CardContent className="flex flex-wrap gap-2.5">
            <Link to="/lighting">
              <Button size="sm">
                <Sparkles className="mr-1.5 h-4 w-4" />
                打开灯光工作台
              </Button>
            </Link>
            <Link to="/settings">
              <Button variant="outline" size="sm">
                <SlidersHorizontal className="mr-1.5 h-4 w-4" />
                配置自定义键与电源
              </Button>
            </Link>
            <Link to="/firmware">
              <Button variant="secondary" size="sm">
                <HardDriveDownload className="mr-1.5 h-4 w-4" />
                升级至最新 LX v3 固件
              </Button>
            </Link>
          </CardContent>
        </Card>
      )}

      {/* LX v3 完整总览 */}
      {overview?.v3Supported && info && status && battery && (
        <>
          <div className="grid grid-cols-1 gap-4 sm:grid-cols-2 lg:grid-cols-4">
            <StatCard
              label="实时电池电量"
              icon={
                battery.charging ? (
                  <BatteryCharging className="h-4 w-4" />
                ) : (
                  <BatteryFull className="h-4 w-4" />
                )
              }
              value={batteryPct !== null ? `${batteryPct}%` : "采样未就绪"}
              detail={
                <span className="inline-flex flex-wrap items-center gap-1.5">
                  <span>{battery.sourceLabel}</span>
                  <span>·</span>
                  <span>
                    {battery.charging === true
                      ? "充电中"
                      : battery.charging === false
                        ? "放电中"
                        : "充放未知"}
                  </span>
                  <span>·</span>
                  <span>{battery.estimated ? "电压估算" : "精确库仑计"}</span>
                </span>
              }
            />

            <StatCard
              label="当前输入通道"
              icon={<Bluetooth className="h-4 w-4" />}
              value={status.activeInputLabel}
              detail={
                status.activeInput !== status.savedInput
                  ? `已保存下次生效：${status.savedInputLabel}`
                  : status.bleConnected
                    ? `蓝牙槽位 #${status.bleActiveSlot + 1} 已连接${status.bleEncrypted ? "（已加密）" : ""}`
                    : status.wifiReceiverOnline
                      ? "Wi-Fi 接收器在线"
                      : status.espnowReceiverOnline
                        ? "ESP-NOW 接收器在线"
                        : status.sleActive
                          ? "外置星闪模组就绪"
                          : "按既定链路运行中"
              }
            />

            <StatCard
              label="USB 与外接鼠标"
              icon={<Cable className="h-4 w-4" />}
              value={
                info.capabilities.hotSwitch
                  ? status.activeInput === 0
                    ? "Pure 有线 + CDC"
                    : "Pure 常驻 CDC + Hub"
                  : status.activeInput === 0
                    ? "有线键鼠 + Hub"
                    : status.usbRole === 0
                      ? "CDC 在线 + Hub 鼠标"
                      : "纯无线 + H1 转发"
              }
              detail={
                info.capabilities.hotSwitch
                  ? status.activeInput === 0
                    ? status.usbMounted
                      ? "常驻 TinyUSB Device（五模零重启热切），H1 鼠标经内置 Hub 直连电脑"
                      : "Pure 常驻 USB Device，等待电脑 USB 主机挂载"
                    : "无线输入时仍常驻 USB CDC 调参口，五模零重启秒切；H1 鼠标插线走内置 Hub"
                  : status.activeInput === 0
                    ? status.usbMounted
                      ? "USB 键鼠、CDC 与内置 Hub 直连"
                      : "等待电脑 USB 主机挂载"
                    : status.usbRole === 0
                      ? "已保留 CDC，H1 鼠标经内置 Hub 直连电脑"
                      : status.activeInput === 4
                        ? "CDC 已关闭（SLE 暂不转发无线鼠标）"
                        : status.usbHostMouseConnected
                          ? `H1 外接鼠标正随 ${status.activeInputLabel} 转发`
                          : "CDC 已关闭，等待 H1 外接鼠标接入"
              }
            />

            <StatCard
              label="硬件与固件风味"
              icon={<Cpu className="h-4 w-4" />}
              value={info.hwLabel}
              detail={`${info.flavorLabel} · ${info.fwVersion.startsWith("v") ? info.fwVersion : `v${info.fwVersion}`}`}
            />
          </div>

          <div className="grid grid-cols-1 gap-4 lg:grid-cols-12">
            {/* 电池电气详情卡 */}
            <Card className="lg:col-span-5">
              <CardHeader className="pb-3">
                <div className="flex items-center justify-between gap-2">
                  <CardTitle className="text-base">电源与采样遥测</CardTitle>
                  <StatusBadge
                    status={
                      !battery.valid
                        ? "pending"
                        : battery.lowVoltageBlocked || battery.lowPercentBlocked
                          ? "warning"
                          : "healthy"
                    }
                    label={
                      !battery.valid
                        ? "等待首帧采样"
                        : battery.lowVoltageBlocked || battery.lowPercentBlocked
                          ? "低电保护触发中"
                          : "供电正常"
                    }
                  />
                </div>
                <CardDescription>
                  固件后台 5 秒缓存快照，零 I2C 阻塞读取（采样芯片：{battery.sourceLabel}）
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between text-xs">
                    <span className="text-muted-foreground">荷电状态 (SoC)</span>
                    <span className="font-mono font-medium">
                      {batteryPct !== null ? `${batteryPct}%` : "—"}
                    </span>
                  </div>
                  <ProgressBar
                    value={batteryPct ?? 0}
                    max={100}
                    variant={batteryBarVariant}
                    ariaLabel="键盘电池百分比"
                  />
                </div>

                <div className="grid grid-cols-2 gap-2.5 text-xs">
                  <div className="rounded-xl border border-border/75 bg-muted/35 p-3">
                    <div className="text-muted-foreground">电池端电压</div>
                    <div className="mt-1 font-mono text-base font-semibold">
                      {battery.voltageMv !== null
                        ? `${(battery.voltageMv / 1000).toFixed(3)} V`
                        : "未知"}
                    </div>
                    {battery.voltageMv !== null && (
                      <div className="text-[11px] text-muted-foreground">{battery.voltageMv} mV</div>
                    )}
                  </div>

                  <div className="rounded-xl border border-border/75 bg-muted/35 p-3">
                    <div className="text-muted-foreground">充放电流</div>
                    <div className="mt-1 font-mono text-base font-semibold">
                      {battery.currentMa !== null
                        ? `${battery.currentMa > 0 ? "+" : ""}${battery.currentMa} mA`
                        : "芯片不提供"}
                    </div>
                    <div className="text-[11px] text-muted-foreground">
                      {battery.currentMa === null
                        ? "仅监控电压与充放状态"
                        : battery.currentMa > 0
                          ? "正值表示电池放电输出"
                          : battery.currentMa < 0
                            ? "负值表示电池充电输入"
                            : "外部供电平衡 / 待机"}
                    </div>
                  </div>
                </div>

                <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/70 pt-3 text-xs text-muted-foreground">
                  <span>
                    快照新鲜度：
                    {battery.sampleAgeMs !== null
                      ? `${(battery.sampleAgeMs / 1000).toFixed(1)} 秒前更新`
                      : "尚未完成采样"}
                  </span>
                  <span>
                    {battery.lowVoltageBlocked
                      ? "低压护灯生效"
                      : battery.lowPercentBlocked
                        ? "低电量阈值关灯生效"
                        : "背光供电未受限"}
                  </span>
                </div>
              </CardContent>
            </Card>

            {/* 设备身份与运行态摘要 */}
            <Card className="lg:col-span-7">
              <CardHeader className="pb-3">
                <div className="flex items-center justify-between gap-2">
                  <CardTitle className="text-base">设备身份与固件信息</CardTitle>
                  <Badge variant="secondary">
                    LX v{info.v3Major}.{info.v3Minor} · 最大帧净荷 {info.maxPayload} B
                  </Badge>
                </div>
                <CardDescription>
                  当前通过 {overview.transport === "usb" ? `USB CDC (${overview.targetId})` : "Windows BLE GATT (7db8c003)"}{" "}
                  建立控制会话
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-3.5">
                <div className="grid grid-cols-1 gap-2.5 text-xs sm:grid-cols-2">
                  <div className="flex items-center justify-between rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                    <span className="text-muted-foreground">硬件平台</span>
                    <span className="font-medium">{info.hwLabel}</span>
                  </div>
                  <div className="flex items-center justify-between rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                    <span className="text-muted-foreground">编译风味</span>
                    <span className="font-medium">{info.flavorLabel}</span>
                  </div>
                  <div className="flex items-center justify-between rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                    <span className="text-muted-foreground">设备 MAC</span>
                    <span className="inline-flex items-center gap-1.5 font-mono font-medium">
                      {info.mac}
                      <CopyButton
                        value={info.mac}
                        label="复制 MAC"
                        copiedLabel="已复制"
                        className="h-6 w-6"
                      />
                    </span>
                  </div>
                  <div className="flex items-center justify-between rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                    <span className="text-muted-foreground">本次开机时长</span>
                    <span className="font-mono font-medium">{formatUptime(status.uptimeMs)}</span>
                  </div>
                </div>

                <div className="flex flex-wrap items-center gap-2 pt-1">
                  <StatusBadge
                    status={status.usbHidEnabled ? "active" : "pending"}
                    label={status.usbHidEnabled ? "USB HID 打字已开启" : "USB HID 打字已隔离"}
                  />
                  <StatusBadge
                    status={status.bleConnected ? "healthy" : status.bleAdvertising ? "running" : "idle"}
                    label={
                      status.bleConnected
                        ? `BLE 已连接（槽位 #${status.bleActiveSlot + 1}）`
                        : status.bleAdvertising
                          ? "BLE 广播等待重连"
                          : `BLE 已绑定 ${status.bleBondCount} 台`
                    }
                  />
                  {info.capabilities.hotSwitch && (
                    <StatusBadge status="healthy" label="Pure 五模零重启热切" />
                  )}
                  <StatusBadge
                    status={status.voiceCompiledIn ? (status.voiceActive ? "running" : "ready") : "idle"}
                    label={
                      !status.voiceCompiledIn
                        ? info.capabilities.hotSwitch
                          ? "Pure 无语音 · 高余量"
                          : "无语音模块 (精简固件)"
                        : status.voiceActive
                          ? "语音采集中"
                          : "语音模块就绪"
                    }
                  />
                </div>
              </CardContent>
            </Card>
          </div>

          {/* 80 键打字热力图与实时 WPM 手速表 */}
          {info.capabilities.typingHud && (
            <TypingHeatmapCard target={resolvedTarget} enabled={Boolean(overview?.v3Supported)} />
          )}

          {/* PSRAM 环形诊断日志与电池历史黑匣子 */}
          {info.capabilities.diagLog && (
            <DiagLogCard target={resolvedTarget} enabled={Boolean(overview?.v3Supported)} />
          )}

          {/* 固件能力位矩阵（开发者选项开启时展示） */}
          {developerMode && (
            <Card>
              <CardHeader className="pb-3">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <ShieldCheck className="h-4 w-4 text-primary" />
                    <CardTitle className="text-base">固件能力位矩阵（Capabilities）</CardTitle>
                    <Badge variant="outline" className="font-mono text-[10px]">
                      DEV
                    </Badge>
                  </div>
                  <span className="font-mono text-xs text-muted-foreground">
                    Bitmask: 0x{info.capabilities.raw.toString(16).toUpperCase().padStart(4, "0")}
                  </span>
                </div>
                <CardDescription>
                  上位机根据设备上报的 `CAP_*` 能力位自动启用或裁剪对应配置入口，无需硬编码区分原版、改版或无语音固件。
                </CardDescription>
              </CardHeader>
              <CardContent>
                <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-2 lg:grid-cols-5">
                  {CAPABILITY_ITEMS.map((cap) => {
                    const enabled = info.capabilities[cap.key];
                    return (
                      <div
                        key={cap.code}
                        className={`rounded-xl border p-3 transition-colors ${
                          enabled
                            ? "border-primary/35 bg-primary/5"
                            : "border-border/60 bg-muted/20 opacity-65"
                        }`}
                      >
                        <div className="flex items-center justify-between gap-1">
                          <span className="text-xs font-semibold">{cap.label}</span>
                          <Badge variant={enabled ? "success" : "outline"} className="text-[10px]">
                            {enabled ? "已支持" : "未启用"}
                          </Badge>
                        </div>
                        <div className="mt-0.5 font-mono text-[10px] text-muted-foreground">
                          {cap.code}
                        </div>
                        <p className="mt-1.5 text-[11px] leading-4 text-muted-foreground">
                          {cap.hint}
                        </p>
                      </div>
                    );
                  })}
                </div>
              </CardContent>
            </Card>
          )}
        </>
      )}
    </div>
  );
}
