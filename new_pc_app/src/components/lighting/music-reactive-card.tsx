import React, { useCallback, useEffect, useMemo, useState } from "react";
import { listen } from "@tauri-apps/api/event";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  Input,
  SegmentedControl,
  SelectMenu,
  Switch,
  useToast,
  type SegmentedOption,
  type SelectMenuOption,
} from "@nayaccr/ui";
import {
  AudioWaveform,
  Play,
  RefreshCw,
  Sparkles,
  Square,
  Volume2,
} from "lucide-react";
import {
  DEFAULT_MUSIC_REACTIVE_PARAMS,
  getMusicReactiveState,
  isTauriRuntime,
  listAudioLoopbackDevices,
  startMusicReactive,
  stopMusicReactive,
  updateMusicReactiveParams,
  type AudioLoopbackDevice,
  type MusicReactiveParams,
  type MusicRouteChoice,
  type MusicTelemetryEvent,
} from "@/lib/tauri";

const ROUTE_OPTIONS: ReadonlyArray<SelectMenuOption<MusicRouteChoice>> = [
  {
    value: "auto",
    label: "自动优选通道",
    description: "按 USB 直连 → 蓝牙 BLE → 无线接收器 → 局域网 Wi-Fi 顺序自动连接",
  },
  {
    value: "lan",
    label: "局域网 Wi-Fi 直连 (UDP)",
    description: "纯无线直推 25Hz 音频频谱 + 1Hz 电脑 CPU/RAM 负载到旋钮（默认 lx-keyboard.local）",
  },
  {
    value: "usb",
    label: "USB 直连 (CDC)",
    description: "最低延迟；无线模式插电脑线时同样支持",
  },
  {
    value: "ble",
    label: "蓝牙 BLE (7db8c002)",
    description: "纯无线蓝牙直推 25Hz 电平与频谱",
  },
  {
    value: "wifi",
    label: "无线接收器 (Wi-Fi)",
    description: "经 USB 接收器无线转发至 Wi-Fi 模式键盘",
  },
  {
    value: "espnow",
    label: "无线接收器 (ESP-NOW)",
    description: "经 USB 接收器无线转发至 ESP-NOW 模式键盘",
  },
];

const HUE_SHIFT_OPTIONS: ReadonlyArray<SelectMenuOption<string>> = [
  { value: "0", label: "0°（同色相）" },
  { value: "15", label: "15°（微偏邻近色）" },
  { value: "30", label: "30°（推荐柔和撞色）" },
  { value: "45", label: "45°（暖冷过渡）" },
  { value: "60", label: "60°（鲜明对比）" },
  { value: "90", label: "90°（正交撞色）" },
  { value: "120", label: "120°（三等分对比）" },
  { value: "180", label: "180°（互补反转色）" },
];

const SPECTRUM_DIR_OPTIONS: ReadonlyArray<SegmentedOption<string>> = [
  { value: "0", label: "左低右高（默认）" },
  { value: "1", label: "右低左高（翻转）" },
];

const BAND_FREQ_LABELS = [
  "60Hz",
  "140Hz",
  "280Hz",
  "560Hz",
  "1.1k",
  "2.2k",
  "4.5k",
  "9.0k",
] as const;

const PC_MUSIC_MODES = [9, 10, 11, 12, 13, 14] as const;

export interface MusicReactiveCardProps {
  currentMode: number;
  onSelectMode: (mode: number) => void;
  params: MusicReactiveParams;
  onParamsChange: (next: MusicReactiveParams) => void;
  telemetry: MusicTelemetryEvent;
  onTelemetryChange: (ev: MusicTelemetryEvent) => void;
}

export function MusicReactiveCard({
  currentMode,
  onSelectMode,
  params,
  onParamsChange,
  telemetry,
  onTelemetryChange,
}: MusicReactiveCardProps) {
  const { toast } = useToast();
  const desktopReady = isTauriRuntime();

  const [audioDevices, setAudioDevices] = useState<AudioLoopbackDevice[]>([
    { id: "", name: "系统默认输出（自动跟随切换）", isDefault: true },
  ]);
  const [devicesLoading, setDevicesLoading] = useState(false);
  const [toggling, setToggling] = useState(false);

  const isPcMusicMode = (PC_MUSIC_MODES as readonly number[]).includes(currentMode);

  const refreshDevices = useCallback(async () => {
    if (!desktopReady) return;
    setDevicesLoading(true);
    try {
      const list = await listAudioLoopbackDevices();
      if (list.length > 0) {
        setAudioDevices(list);
      }
    } catch (err) {
      toast({
        title: "枚举音频输出设备失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setDevicesLoading(false);
    }
  }, [desktopReady, toast]);

  useEffect(() => {
    if (!desktopReady) return;
    void refreshDevices();
    void getMusicReactiveState()
      .then((snap) => {
        onParamsChange(snap.params);
        onTelemetryChange(snap.telemetry);
      })
      .catch(() => {
        /* ignore */
      });

    let unlisten: (() => void) | undefined;
    void listen<MusicTelemetryEvent>("lx://music-reactive-telemetry", (ev) => {
      onTelemetryChange(ev.payload);
    }).then((fn) => {
      unlisten = fn;
    });

    return () => {
      unlisten?.();
    };
  }, [desktopReady, onParamsChange, onTelemetryChange, refreshDevices]);

  const applyParams = useCallback(
    (patch: Partial<MusicReactiveParams>) => {
      const next: MusicReactiveParams = { ...params, ...patch };
      onParamsChange(next);
      if (desktopReady) {
        void updateMusicReactiveParams(next).catch(() => {
          /* ignore */
        });
      }
    },
    [desktopReady, onParamsChange, params]
  );

  const handleToggleStream = async () => {
    if (!desktopReady) return;
    setToggling(true);
    try {
      if (telemetry.running) {
        const snap = await stopMusicReactive();
        onTelemetryChange(snap.telemetry);
      } else {
        const snap = await startMusicReactive(params);
        onParamsChange(snap.params);
        onTelemetryChange(snap.telemetry);
      }
    } catch (err) {
      toast({
        title: telemetry.running ? "停止音乐律动失败" : "启动音乐律动失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setToggling(false);
    }
  };

  const deviceOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      audioDevices.map((d) => ({
        value: d.id,
        label: d.name,
        description: d.id ? undefined : "切换耳机/音箱时自动无缝跟随",
      })),
    [audioDevices]
  );

  const statusBadgeVariant = !telemetry.running
    ? "outline"
    : telemetry.phase === "streaming"
      ? "success"
      : telemetry.phase === "error"
        ? "destructive"
        : "warning";

  const statusBadgeText = !telemetry.running
    ? "待机中"
    : telemetry.phase === "streaming"
      ? telemetry.activeRouteLabel ?? "实时推送中"
      : telemetry.phase === "error"
        ? "等待重连"
        : "正在连接…";

  const levelPct = Math.round((telemetry.level / 255) * 100);

  return (
    <Card className={telemetry.running ? "border-primary/45 shadow-sm" : undefined}>
      <CardHeader className="pb-3">
        <div className="flex flex-wrap items-center justify-between gap-2.5">
          <div className="flex flex-wrap items-center gap-2">
            <AudioWaveform className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">
              电脑音乐律动同步（WASAPI 回环 · 四通道实时推送）
            </CardTitle>
            <Badge variant={statusBadgeVariant}>{statusBadgeText}</Badge>
          </div>

          <div className="flex items-center gap-2">
            <Button
              type="button"
              variant="ghost"
              size="sm"
              disabled={toggling}
              onClick={() => applyParams(DEFAULT_MUSIC_REACTIVE_PARAMS)}
            >
              重置参数
            </Button>
            <Button
              type="button"
              size="sm"
              variant={telemetry.running ? "destructive" : "default"}
              disabled={!desktopReady || toggling}
              onClick={() => void handleToggleStream()}
            >
              {telemetry.running ? (
                <>
                  <Square className="mr-1.5 h-3.5 w-3.5" />
                  停止音乐律动
                </>
              ) : (
                <>
                  <Play className="mr-1.5 h-3.5 w-3.5" />
                  启动音乐律动
                </>
              )}
            </Button>
          </div>
        </div>
        <CardDescription>
          免驱动采集系统扬声器/耳机播放音频，实时计算总电平与 8 段对数频谱（40Hz–12kHz），通过 USB / 蓝牙 BLE / 无线接收器以 25Hz 驱动键盘与上方预览画布（来自清秋协议扩展）。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-4">
        {/* 若当前选中的不是电脑音乐类模式（9..14），提供一键切换提示 */}
        {!isPcMusicMode && (
          <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-amber-500/40 bg-amber-500/10 px-3.5 py-2.5 text-xs text-amber-800 dark:text-amber-200">
            <div className="flex items-center gap-2">
              <Sparkles className="h-4 w-4 shrink-0" />
              <span>
                当前灯效模式不支持电脑音频驱动；请选择以下任一电脑音乐模式并点击右上角「保存到键盘」使实体键盘响应律动：
              </span>
            </div>
            <div className="flex flex-wrap items-center gap-1.5">
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => onSelectMode(12)}
              >
                区域涟漪 (#12)
              </Button>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => onSelectMode(13)}
              >
                频谱·渐进 (#13)
              </Button>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => onSelectMode(14)}
              >
                频谱·翻转 (#14)
              </Button>
              <Button
                type="button"
                size="sm"
                variant="outline"
                onClick={() => onSelectMode(10)}
              >
                音乐涟漪 (#10)
              </Button>
            </div>
          </div>
        )}

        {/* 实时 8 段频谱 + 主电平可视化仪表盘 */}
        <div className="grid grid-cols-1 items-center gap-4 rounded-xl border border-border/80 bg-muted/25 p-3.5 lg:grid-cols-12">
          <div className="space-y-2 lg:col-span-5">
            <div className="flex items-center justify-between text-xs">
              <span className="inline-flex items-center gap-1.5 font-medium text-foreground">
                <Volume2 className="h-3.5 w-3.5 text-primary" />
                实时总电平 (RMS)
              </span>
              <span className="font-mono text-muted-foreground">
                {telemetry.level} / 255 ({levelPct}%)
              </span>
            </div>
            <div className="h-2.5 w-full overflow-hidden rounded-full bg-muted">
              <div
                className="h-full rounded-full bg-gradient-to-r from-emerald-500 via-primary to-amber-500 transition-[width] duration-75"
                style={{ width: `${levelPct}%` }}
              />
            </div>
            <div className="truncate text-[11px] text-muted-foreground">
              {telemetry.message}
            </div>
          </div>

          {/* 8 段频谱柱状图 */}
          <div className="grid grid-cols-8 gap-2 lg:col-span-7">
            {BAND_FREQ_LABELS.map((freq, idx) => {
              const displayIdx = params.spectrumDir ? 7 - idx : idx;
              const val = telemetry.bands[displayIdx] ?? 0;
              const pct = Math.max(4, Math.round((val / 255) * 100));
              return (
                <div key={freq} className="flex flex-col items-center gap-1">
                  <div className="flex h-14 w-full items-end overflow-hidden rounded-lg border border-border/60 bg-background/70 p-1">
                    <div
                      className="w-full rounded-sm bg-gradient-to-t from-primary/80 via-sky-400 to-emerald-300 transition-[height] duration-75"
                      style={{ height: `${telemetry.running ? pct : 6}%` }}
                    />
                  </div>
                  <span className="font-mono text-[10px] text-muted-foreground">{freq}</span>
                </div>
              );
            })}
          </div>
        </div>

        {/* 音频输出源 + 推送链路选择 */}
        <div className="grid grid-cols-1 gap-3 md:grid-cols-12">
          <div className="space-y-1.5 md:col-span-7">
            <div className="flex items-center justify-between text-xs">
              <span className="font-medium text-foreground">系统音频回环源</span>
              <button
                type="button"
                disabled={!desktopReady || devicesLoading}
                onClick={() => void refreshDevices()}
                className="inline-flex items-center gap-1 text-[11px] text-muted-foreground hover:text-foreground"
              >
                <RefreshCw className={`h-3 w-3 ${devicesLoading ? "animate-spin" : ""}`} />
                刷新设备
              </button>
            </div>
            <SelectMenu
              fullWidth
              searchable={false}
              ariaLabel="选择系统音频回环设备"
              value={params.deviceId ?? ""}
              options={deviceOptions}
              onValueChange={(val) => applyParams({ deviceId: val || null })}
            />
          </div>

          <div className="space-y-1.5 md:col-span-5">
            <div className="text-xs font-medium text-foreground">律动数据推送通道</div>
            <SelectMenu
              fullWidth
              searchable={false}
              ariaLabel="选择音乐律动推送通道"
              value={params.route}
              options={ROUTE_OPTIONS}
              onValueChange={(val) => applyParams({ route: val })}
            />
          </div>
        </div>

        {(params.route === "lan" || params.route === "auto") && (
          <div className="flex flex-wrap items-center gap-2 rounded-xl border border-border/70 bg-muted/20 px-3 py-2 text-xs">
            <span className="text-muted-foreground">局域网键盘地址（Wi-Fi 直连用）：</span>
            <Input
              value={params.lanHost ?? ""}
              onChange={(e) => applyParams({ lanHost: e.target.value || null })}
              placeholder="留空默认 lx-keyboard.local（或填如 192.168.1.206）"
              className="h-8 max-w-xs text-xs"
            />
          </div>
        )}

        {/* 律动动态参数调节网格 */}
        <div className="grid grid-cols-1 gap-4 rounded-xl border border-border/75 bg-background/50 p-3.5 md:grid-cols-3">
          {/* 1. 灵敏度增益 */}
          <div className="space-y-1.5">
            <div className="flex items-center justify-between text-xs">
              <span className="font-medium">音频灵敏度</span>
              <span className="font-mono text-muted-foreground">{params.gain.toFixed(2)}×</span>
            </div>
            <input
              type="range"
              min={0.25}
              max={4.0}
              step={0.05}
              value={params.gain}
              onChange={(e) => applyParams({ gain: Number(e.target.value) })}
              className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted"
            />
            <div className="flex justify-between text-[10px] text-muted-foreground">
              <span>0.25× 弱化</span>
              <span>1.0× 标准</span>
              <span>4.0× 高敏</span>
            </div>
          </div>

          {/* 2. 涟漪/翻转基色亮度 */}
          <div className="space-y-1.5">
            <div className="flex items-center justify-between text-xs">
              <span className="font-medium">底色常驻亮度</span>
              <span className="font-mono text-muted-foreground">{params.basePct}%</span>
            </div>
            <input
              type="range"
              min={0}
              max={40}
              step={1}
              value={params.basePct}
              onChange={(e) => applyParams({ basePct: Number(e.target.value) })}
              className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted"
            />
            <div className="flex justify-between text-[10px] text-muted-foreground">
              <span>0% 纯黑底</span>
              <span>12% 柔和</span>
              <span>40% 明亮底</span>
            </div>
          </div>

          {/* 3. 区域涟漪光斑大小 */}
          <div className="space-y-1.5">
            <div className="flex items-center justify-between text-xs">
              <span className="font-medium">区域涟漪半径</span>
              <span className="font-mono text-muted-foreground">
                {(params.radiusHalfKey / 2).toFixed(1)} 键
              </span>
            </div>
            <input
              type="range"
              min={4}
              max={20}
              step={1}
              value={params.radiusHalfKey}
              onChange={(e) => applyParams({ radiusHalfKey: Number(e.target.value) })}
              className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted"
            />
            <div className="flex justify-between text-[10px] text-muted-foreground">
              <span>2 键紧凑</span>
              <span>5 键均衡</span>
              <span>10 键全幅</span>
            </div>
          </div>
        </div>

        {/* 律动色相偏移 + 频谱方向 + AGC */}
        <div className="grid grid-cols-1 items-center gap-3 md:grid-cols-12">
          <div className="space-y-1.5 md:col-span-4">
            <div className="text-xs font-medium">律动/激活段色相偏移</div>
            <SelectMenu
              fullWidth
              searchable={false}
              ariaLabel="选择律动色相偏移角度"
              value={String(params.hueShiftDeg)}
              options={HUE_SHIFT_OPTIONS}
              onValueChange={(v) => applyParams({ hueShiftDeg: Number(v) })}
            />
          </div>

          <div className="space-y-1.5 md:col-span-4">
            <div className="text-xs font-medium">8 段频谱横向排列</div>
            <SegmentedControl
              fullWidth
              ariaLabel="选择频谱横向排列方向"
              value={String(params.spectrumDir)}
              options={SPECTRUM_DIR_OPTIONS}
              onValueChange={(v) => applyParams({ spectrumDir: Number(v) })}
            />
          </div>

          <div className="flex items-center justify-between gap-2 rounded-xl border border-border/75 bg-muted/25 px-3.5 py-2.5 md:col-span-4">
            <div>
              <div className="text-xs font-semibold">频谱自适应量程 (AGC)</div>
              <div className="text-[10px] text-muted-foreground">
                独立均衡低频鼓点与高频细节动态
              </div>
            </div>
            <Switch
              checked={params.adaptiveAgc}
              onCheckedChange={(checked) => applyParams({ adaptiveAgc: checked })}
            />
          </div>
        </div>
      </CardContent>
    </Card>
  );
}
