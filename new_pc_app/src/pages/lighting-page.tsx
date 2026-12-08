import React, { useEffect, useMemo, useRef, useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  PageHeader,
  Switch,
  useToast,
} from "@nayaccr/ui";
import {
  AlertCircle,
  Palette,
  RefreshCw,
  RotateCcw,
  Save,
  ShieldAlert,
  Sliders,
} from "lucide-react";
import { HsvColorWheel } from "@/components/lighting/color-wheel";
import { KeyboardLightingPreview } from "@/components/lighting/keyboard-preview";
import { MusicReactiveCard } from "@/components/lighting/music-reactive-card";
import { useDeviceConnection } from "@/components/providers/device-provider";
import type { LightingPreviewDraft } from "@/lib/lighting-simulator";
import {
  batteryPaletteQueryOptions,
  lightingStateQueryKey,
  lightingStateQueryOptions,
} from "@/lib/queries";
import {
  DEFAULT_MUSIC_REACTIVE_PARAMS,
  LIGHTING_MODE_OPTIONS,
  saveKeyboardLighting,
  type KeyboardLightingState,
  type MusicReactiveParams,
  type MusicTelemetryEvent,
} from "@/lib/tauri";

const DEFAULT_PREVIEW_DRAFT: LightingPreviewDraft = {
  mode: 6, // 彩虹·流动
  hue: 136,
  saturation: 240,
  value: 204, // 80%
  speed: 60,
  lowVoltageProtection: true,
};

function stateToDraft(s: KeyboardLightingState): LightingPreviewDraft {
  return {
    mode: s.mode,
    hue: s.hue,
    saturation: s.saturation,
    value: s.value,
    speed: s.speed,
    lowVoltageProtection: s.lowVoltageProtection,
  };
}

function draftsEqual(a: LightingPreviewDraft, b: LightingPreviewDraft): boolean {
  return (
    a.mode === b.mode &&
    a.hue === b.hue &&
    a.saturation === b.saturation &&
    a.value === b.value &&
    a.speed === b.speed &&
    a.lowVoltageProtection === b.lowVoltageProtection
  );
}

export function LightingPage() {
  const { toast } = useToast();
  const queryClient = useQueryClient();
  const {
    desktopReady,
    resolvedTarget,
    usbConfigPort,
    overview,
    capabilities,
  } = useDeviceConnection();

  const canUseUsbLighting = Boolean(
    desktopReady && usbConfigPort && capabilities.lighting
  );

  const lightingQuery = useQuery(
    lightingStateQueryOptions(usbConfigPort, canUseUsbLighting)
  );
  const paletteQuery = useQuery(
    batteryPaletteQueryOptions(usbConfigPort, Boolean(desktopReady && usbConfigPort))
  );

  const [musicParams, setMusicParams] = useState<MusicReactiveParams>(
    DEFAULT_MUSIC_REACTIVE_PARAMS
  );
  const [musicTelemetry, setMusicTelemetry] = useState<MusicTelemetryEvent>({
    running: false,
    phase: "stopped",
    activeRouteLabel: null,
    audioDeviceName: null,
    level: 0,
    bands: [0, 0, 0, 0, 0, 0, 0, 0],
    message: "电脑音乐律动未启动",
  });

  const [draft, setDraft] = useState<LightingPreviewDraft>(DEFAULT_PREVIEW_DRAFT);
  const lastSyncedReadAtRef = useRef<number>(0);

  // 首次读取或点击「读取键盘」返回新快照时同步草稿
  useEffect(() => {
    const remote = lightingQuery.data;
    if (!remote) return;
    if (remote.readAtMs !== lastSyncedReadAtRef.current) {
      lastSyncedReadAtRef.current = remote.readAtMs;
      setDraft(stateToDraft(remote));
    }
  }, [lightingQuery.data]);

  const savedDraft = useMemo<LightingPreviewDraft | null>(
    () => (lightingQuery.data ? stateToDraft(lightingQuery.data) : null),
    [lightingQuery.data]
  );

  const isDirty = savedDraft ? !draftsEqual(draft, savedDraft) : false;

  const activeModeMeta = useMemo(
    () =>
      LIGHTING_MODE_OPTIONS.find((m) => m.mode === draft.mode) ??
      LIGHTING_MODE_OPTIONS[0],
    [draft.mode]
  );

  const handleReloadFromKeyboard = async () => {
    const res = await lightingQuery.refetch();
    if (res.data) {
      lastSyncedReadAtRef.current = res.data.readAtMs;
      setDraft(stateToDraft(res.data));
      toast({
        title: "已从键盘读取当前灯光配置",
        description: `${res.data.port} · ${res.data.modeLabel} · 亮度 ${res.data.brightnessPercent}%`,
        variant: "default",
      });
    } else if (res.error instanceof Error) {
      toast({
        title: "读取键盘灯光失败",
        description: res.error.message,
        variant: "error",
      });
    }
  };

  const saveMutation = useMutation({
    mutationFn: () =>
      saveKeyboardLighting({
        port: usbConfigPort,
        input: draft,
      }),
    onSuccess: (verified) => {
      queryClient.setQueryData<KeyboardLightingState>(
        lightingStateQueryKey(usbConfigPort),
        verified
      );
      lastSyncedReadAtRef.current = verified.readAtMs;
      setDraft(stateToDraft(verified));
      toast({
        title: "灯光设置已保存并完成键盘回读校验",
        description: `${verified.modeLabel} · ${verified.hexColor} · 亮度 ${verified.brightnessPercent}%`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存灯光到键盘失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const brightnessPct = Math.round((draft.value * 100) / 255);
  const periodMs = 6000 - draft.speed * 50;

  return (
    <div className="mx-auto flex w-full max-w-6xl flex-col gap-5 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="Modded V1 Plate · 360° Ring & Knob Preview"
        title="灯光实时预览工作台"
        description="基于魔改版实测定位板与 360° 完整环形灯带实时渲染；支持拖动灯环内旋钮或下方色盘零写入预览，满意后再点击「保存到键盘」。"
        actions={
          <div className="flex flex-wrap items-center gap-2">
            {savedDraft && isDirty && (
              <Badge variant="warning">未保存修改</Badge>
            )}
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={!canUseUsbLighting || lightingQuery.isFetching || saveMutation.isPending}
              onClick={() => void handleReloadFromKeyboard()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${
                  lightingQuery.isFetching ? "animate-spin" : ""
                }`}
              />
              读取键盘
            </Button>
            <Button
              type="button"
              variant="ghost"
              size="sm"
              disabled={!isDirty || !savedDraft || saveMutation.isPending}
              onClick={() => savedDraft && setDraft(savedDraft)}
            >
              <RotateCcw className="mr-1.5 h-3.5 w-3.5" />
              撤销修改
            </Button>
            <Button
              type="button"
              size="sm"
              disabled={
                !canUseUsbLighting ||
                saveMutation.isPending ||
                lightingQuery.isFetching ||
                (Boolean(savedDraft) && !isDirty)
              }
              onClick={() => saveMutation.mutate()}
            >
              <Save className="mr-1.5 h-3.5 w-3.5" />
              {saveMutation.isPending ? "正在写入校验…" : "保存到键盘"}
            </Button>
          </div>
        }
      />

      {/* 当纯蓝牙连接或未插入 USB 时的引导提示：允许自由预览，但说明写入需插 USB CDC */}
      {!canUseUsbLighting && (
        <div className="flex items-start gap-2.5 rounded-xl border border-border/80 bg-muted/40 px-4 py-3 text-xs text-muted-foreground">
          <AlertCircle className="mt-0.5 h-4 w-4 shrink-0 text-primary" />
          <div>
            {resolvedTarget?.transport === "ble" ? (
              <span>
                当前处于<strong>纯蓝牙无线连接</strong>。您可以在下方自由调试并转动灯环内旋钮预览所有灯效；需要读取或保存到键盘 NVS 时，直接插上电脑 USB 线即可（无线模式已默认保留 USB CDC 配置口，不影响蓝牙打字）。
              </span>
            ) : (
              <span>
                当前未检测到产品 USB CDC 键盘接口，已启用<strong>离线交互预览模式</strong>。接入键盘 USB 后即可一键读取或将当前预览配方保存到键盘。
              </span>
            )}
          </div>
        </div>
      )}

      {lightingQuery.error instanceof Error && canUseUsbLighting && (
        <div className="flex items-center justify-between gap-3 rounded-xl border border-destructive/40 bg-destructive/10 px-4 py-3 text-xs text-destructive">
          <span>读取灯光状态失败：{lightingQuery.error.message}</span>
          <Button
            type="button"
            size="sm"
            variant="outline"
            onClick={() => void handleReloadFromKeyboard()}
          >
            重试读取
          </Button>
        </div>
      )}

      {/* 魔改版实测定位板 + 360° 完整灯环 + 内嵌旋钮实时预览画布 */}
      <KeyboardLightingPreview
        draft={draft}
        onDraftChange={setDraft}
        modeLabel={activeModeMeta.label}
        isDirty={isDirty}
        batteryPercent={overview?.battery?.percent ?? 80}
        batteryCharging={
          Boolean(overview?.battery?.charging) || Boolean(usbConfigPort)
        }
        batteryPalette={paletteQuery.data?.slots ?? null}
        activeInput={overview?.status?.activeInput ?? 0}
        liveMusic={{
          active: musicTelemetry.running,
          level: musicTelemetry.level,
          bands: musicTelemetry.bands,
        }}
        musicParams={musicParams}
      />

      {/* 电脑音乐律动同步工作台（WASAPI 回环 + 四通道推送） */}
      <MusicReactiveCard
        currentMode={draft.mode}
        onSelectMode={(mode) => setDraft((prev) => ({ ...prev, mode }))}
        params={musicParams}
        onParamsChange={setMusicParams}
        telemetry={musicTelemetry}
        onTelemetryChange={setMusicTelemetry}
      />

      {/* 下方左右分栏控制面板 */}
      <div className="grid grid-cols-1 gap-4 lg:grid-cols-12">
        {/* 左栏：13 种灯效模式 + 亮度 + 速度 + 低电压保护 */}
        <Card className="lg:col-span-7">
          <CardHeader className="pb-3">
            <div className="flex items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <Sliders className="h-4 w-4 text-primary" />
                <CardTitle className="text-base">灯效模式与动态参数</CardTitle>
              </div>
              <Badge variant="outline">模式 #{draft.mode}</Badge>
            </div>
            <CardDescription>{activeModeMeta.description}</CardDescription>
          </CardHeader>

          <CardContent className="space-y-5">
            {/* 13 种可选模式网格 */}
            <div className="grid grid-cols-2 gap-2 sm:grid-cols-3">
              {LIGHTING_MODE_OPTIONS.map((item) => {
                const selected = draft.mode === item.mode;
                return (
                  <button
                    key={item.mode}
                    type="button"
                    onClick={() => setDraft((prev) => ({ ...prev, mode: item.mode }))}
                    className={`flex items-center justify-between rounded-xl border px-3 py-2 text-left text-xs transition-colors ${
                      selected
                        ? "border-primary bg-primary/12 font-semibold text-foreground shadow-sm"
                        : "border-border/80 bg-background/55 text-muted-foreground hover:bg-muted/45 hover:text-foreground"
                    }`}
                  >
                    <span className="truncate">{item.label}</span>
                    {selected && (
                      <span className="h-1.5 w-1.5 shrink-0 rounded-full bg-primary" />
                    )}
                  </button>
                );
              })}
            </div>

            {/* 亮度滑块 */}
            <div className="space-y-2">
              <div className="flex items-center justify-between text-xs">
                <span className="font-medium text-foreground">背光亮度 (Brightness)</span>
                <span className="font-mono text-muted-foreground">
                  {brightnessPct}% (V={draft.value})
                </span>
              </div>
              <input
                type="range"
                min={0}
                max={100}
                step={1}
                disabled={draft.mode === 5}
                value={brightnessPct}
                onChange={(e) => {
                  const pct = Number(e.target.value);
                  setDraft((prev) => ({
                    ...prev,
                    value: Math.round((pct * 255) / 100),
                  }));
                }}
                className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted disabled:cursor-not-allowed disabled:opacity-45"
              />
            </div>

            {/* 速度滑块 */}
            <div className="space-y-2">
              <div className="flex items-center justify-between text-xs">
                <span className="font-medium text-foreground">动画速度 (Speed)</span>
                <span className="font-mono text-muted-foreground">
                  {activeModeMeta.usesSpeed
                    ? `${draft.speed} / 100 · 周期 ${(periodMs / 1000).toFixed(2)}s`
                    : "当前模式无需速度"}
                </span>
              </div>
              <input
                type="range"
                min={1}
                max={100}
                step={1}
                disabled={!activeModeMeta.usesSpeed}
                value={draft.speed}
                onChange={(e) =>
                  setDraft((prev) => ({ ...prev, speed: Number(e.target.value) }))
                }
                className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted disabled:cursor-not-allowed disabled:opacity-45"
              />
            </div>

            {/* 低电压保护策略 */}
            <div className="flex items-center justify-between gap-3 rounded-xl border border-border/75 bg-muted/30 px-3.5 py-3">
              <div className="flex items-start gap-2.5">
                <ShieldAlert className="mt-0.5 h-4 w-4 shrink-0 text-primary" />
                <div>
                  <div className="text-xs font-semibold">电池低电压自动护灯保护</div>
                  <p className="mt-0.5 text-[11px] text-muted-foreground">
                    开启后，当电池负载下电压跌落至安全阈值时自动压低或切断高功耗灯效，防止欠压掉线。
                  </p>
                </div>
              </div>
              <Switch
                checked={draft.lowVoltageProtection}
                onCheckedChange={(checked) =>
                  setDraft((prev) => ({ ...prev, lowVoltageProtection: checked }))
                }
              />
            </div>
          </CardContent>
        </Card>

        {/* 右栏：HSV 色轮与快捷色板 */}
        <Card className="lg:col-span-5">
          <CardHeader className="pb-3">
            <div className="flex items-center gap-2">
              <Palette className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">HSV 色彩拾取器</CardTitle>
            </div>
            <CardDescription>
              {!activeModeMeta.usesColor
                ? "「关闭装饰灯」模式下色彩不生效，切换任意发光模式即可调色。"
                : activeModeMeta.category === "rainbow"
                  ? "彩虹模式下，色相 H 决定整圈彩虹在键盘左起第 1 颗灯珠的起始相位。"
                  : "拖动色盘游标或点击快捷色板，上方键盘实例图将即时同步色彩。"}
            </CardDescription>
          </CardHeader>
          <CardContent>
            <HsvColorWheel
              hue={draft.hue}
              saturation={draft.saturation}
              disabled={!activeModeMeta.usesColor}
              onChange={({ hue, saturation }) =>
                setDraft((prev) => ({
                  ...prev,
                  hue,
                  saturation,
                }))
              }
            />
          </CardContent>
        </Card>
      </div>
    </div>
  );
}
