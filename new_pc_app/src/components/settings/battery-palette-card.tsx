import React, { useEffect, useMemo, useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  Switch,
  useToast,
} from "@nayaccr/ui";
import {
  AlertCircle,
  BatteryCharging,
  Palette,
  RefreshCw,
  RotateCcw,
  Save,
  Sparkles,
} from "lucide-react";
import { HsvColorWheel } from "@/components/lighting/color-wheel";
import { boostHardwareLedForScreen, type RgbTuple } from "@/lib/lighting-simulator";
import {
  batteryPaletteQueryKey,
  batteryPaletteQueryOptions,
} from "@/lib/queries";
import {
  BATTERY_PALETTE_SLOT_META,
  DEFAULT_BATTERY_PALETTE,
  hsvToRgb,
  rgbToHex,
  rgbToHsv,
  saveBatteryPalette,
  type BatteryPaletteState,
} from "@/lib/tauri";

const PALETTE_THEMES: ReadonlyArray<{
  id: string;
  label: string;
  slots: ReadonlyArray<RgbTuple>;
}> = [
  {
    id: "qingqiu-default",
    label: "清秋默认（常亮绿 + 没电红）",
    slots: DEFAULT_BATTERY_PALETTE as ReadonlyArray<RgbTuple>,
  },
  {
    id: "classic-tiered",
    label: "经典分档（没电段熄灭）",
    slots: [
      [0x00, 0x32, 0x0e], // >=80% 翠绿
      [0x1e, 0x32, 0x00], // >=60% 黄绿
      [0x34, 0x28, 0x00], // >=40% 琥珀黄
      [0x00, 0x1e, 0x38], // >=20% 科技蓝
      [0x38, 0x06, 0x06], // >=10% 告警红
      [0x00, 0x00, 0x00], // 没电色：熄灭
      [0x00, 0x32, 0x28], // 充电中：青绿
    ],
  },
  {
    id: "cyber-aurora",
    label: "极光霓虹（青蓝紫渐变）",
    slots: [
      [0x00, 0x36, 0x30],
      [0x00, 0x26, 0x3a],
      [0x14, 0x16, 0x3c],
      [0x2c, 0x0c, 0x3a],
      [0x3a, 0x06, 0x1e],
      [0x06, 0x08, 0x10],
      [0x0c, 0x38, 0x22],
    ],
  },
];

function cloneSlots(src: ReadonlyArray<readonly [number, number, number]>): RgbTuple[] {
  return src.map(([r, g, b]) => [r, g, b]);
}

function palettesEqual(
  a: ReadonlyArray<readonly [number, number, number]>,
  b: ReadonlyArray<readonly [number, number, number]>
): boolean {
  if (a.length !== b.length) return false;
  for (let i = 0; i < a.length; i += 1) {
    if (a[i][0] !== b[i][0] || a[i][1] !== b[i][1] || a[i][2] !== b[i][2]) {
      return false;
    }
  }
  return true;
}

export interface BatteryPaletteCardProps {
  usbConfigPort: string | null;
  usbReady: boolean;
  liveBatteryPercent?: number | null;
  liveCharging?: boolean | null;
}

export function BatteryPaletteCard({
  usbConfigPort,
  usbReady,
  liveBatteryPercent,
  liveCharging,
}: BatteryPaletteCardProps) {
  const { toast } = useToast();
  const queryClient = useQueryClient();

  const paletteQuery = useQuery(batteryPaletteQueryOptions(usbConfigPort, usbReady));

  const [slotsDraft, setSlotsDraft] = useState<RgbTuple[]>(() =>
    cloneSlots(DEFAULT_BATTERY_PALETTE)
  );
  const [selectedSlot, setSelectedSlot] = useState<number>(0);
  const [previewPct, setPreviewPct] = useState<number>(liveBatteryPercent ?? 65);
  const [previewCharging, setPreviewCharging] = useState<boolean>(
    Boolean(liveCharging)
  );

  useEffect(() => {
    if (paletteQuery.data?.slots && paletteQuery.data.slots.length === 7) {
      setSlotsDraft(cloneSlots(paletteQuery.data.slots));
    }
  }, [paletteQuery.data]);

  const isDirty = useMemo(() => {
    if (!paletteQuery.data?.slots) return false;
    return !palettesEqual(slotsDraft, paletteQuery.data.slots);
  }, [paletteQuery.data, slotsDraft]);

  const saveMutation = useMutation({
    mutationFn: () =>
      saveBatteryPalette({
        port: usbConfigPort,
        desired: { slots: slotsDraft },
      }),
    onSuccess: (verified: BatteryPaletteState) => {
      queryClient.setQueryData(batteryPaletteQueryKey(usbConfigPort), verified);
      setSlotsDraft(cloneSlots(verified.slots));
      toast({
        title: "电量条 7 色调色板已保存并通过回读校验",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存电量条调色板失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const activeRgb = slotsDraft[selectedSlot] ?? [0, 0x29, 0];
  const activeHsv = useMemo(() => rgbToHsv(activeRgb), [activeRgb]);
  const activeMeta =
    BATTERY_PALETTE_SLOT_META[selectedSlot] ?? BATTERY_PALETTE_SLOT_META[0];
  const activeIntensityPct = Math.round((activeHsv.value / 255) * 100);

  const updateActiveSlotRgb = (nextRgb: RgbTuple) => {
    setSlotsDraft((prev) =>
      prev.map((item, idx) => (idx === selectedSlot ? nextRgb : item))
    );
  };

  // 计算 10 颗预览电量灯（LED 94 -> 85）的屏幕预览颜色
  const simulatedSegments = useMemo(() => {
    const lowCutoff = previewPct <= 10 && !previewCharging;
    const band =
      previewPct >= 80
        ? 0
        : previewPct >= 60
          ? 1
          : previewPct >= 40
            ? 2
            : previewPct >= 20
              ? 3
              : 4;

    return Array.from({ length: 10 }, (_, step) => {
      const ledIdx = 94 - step;
      const threshold = 100 - step * 10;
      if (lowCutoff) {
        return { ledIdx, threshold, raw: [0, 0, 0] as RgbTuple, screen: [0, 0, 0] as RgbTuple };
      }
      const raw = previewCharging
        ? slotsDraft[6]
        : previewPct >= threshold
          ? slotsDraft[band]
          : slotsDraft[5];
      return {
        ledIdx,
        threshold,
        raw,
        screen: boostHardwareLedForScreen(raw),
      };
    });
  }, [previewCharging, previewPct, slotsDraft]);

  return (
    <Card>
      <CardHeader className="pb-4">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <Palette className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">环形电量条 7 色可定制调色板</CardTitle>
          </div>
          <div className="flex flex-wrap items-center gap-2">
            {isDirty && <Badge variant="warning">未保存修改</Badge>}
            <Badge variant="secondary">LED #85～#94</Badge>
            {usbConfigPort && <Badge variant="outline">USB · {usbConfigPort}</Badge>}
          </div>
        </div>
        <CardDescription>
          定制灯环 10 颗电量灯（10%～100%）的五档电量色、跌破阈值「没电色」与「充电中」颜色；非充电态电量 ≤10% 时固件自动全灭整机灯光保护电池（来自清秋协议扩展）。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-5">
        {paletteQuery.error instanceof Error && (
          <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-amber-500/45 bg-amber-500/10 px-3.5 py-2.5 text-xs text-amber-800 dark:text-amber-200">
            <div className="flex items-center gap-2">
              <AlertCircle className="h-4 w-4 shrink-0" />
              <span>{paletteQuery.error.message}</span>
            </div>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={paletteQuery.isFetching}
              onClick={() => void paletteQuery.refetch()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${paletteQuery.isFetching ? "animate-spin" : ""}`}
              />
              重试读取
            </Button>
          </div>
        )}

        {/* 快捷主题预设栏 */}
        <div className="flex flex-wrap items-center justify-between gap-2">
          <span className="inline-flex items-center gap-1.5 text-xs font-medium text-muted-foreground">
            <Sparkles className="h-3.5 w-3.5 text-primary" />
            快捷配色方案：
          </span>
          <div className="flex flex-wrap gap-1.5">
            {PALETTE_THEMES.map((theme) => (
              <Button
                key={theme.id}
                type="button"
                size="sm"
                variant="outline"
                onClick={() => setSlotsDraft(cloneSlots(theme.slots))}
              >
                {theme.label}
              </Button>
            ))}
          </div>
        </div>

        {/* 10 颗电量灯动态仿真条 */}
        <div className="space-y-3 rounded-xl border border-border/80 bg-muted/25 p-4">
          <div className="flex flex-wrap items-center justify-between gap-3 text-xs">
            <div className="flex items-center gap-2">
              <BatteryCharging className="h-4 w-4 text-primary" />
              <span className="font-semibold text-foreground">
                10 颗电量灯效果仿真（#85 → #94）
              </span>
              {previewPct <= 10 && !previewCharging && (
                <Badge variant="destructive" className="text-[10px]">
                  ≤10% 低电全灭保护生效
                </Badge>
              )}
            </div>

            <div className="flex flex-wrap items-center gap-4">
              <label className="flex items-center gap-2">
                <span className="text-muted-foreground">模拟电量：{previewPct}%</span>
                <input
                  type="range"
                  min={0}
                  max={100}
                  step={5}
                  value={previewPct}
                  onChange={(e) => setPreviewPct(Number(e.target.value))}
                  className="accent-primary h-1.5 w-28 cursor-pointer rounded-lg bg-muted"
                />
              </label>
              <label className="flex items-center gap-1.5">
                <span className="text-muted-foreground">模拟充电/插线</span>
                <Switch
                  size="sm"
                  checked={previewCharging}
                  onCheckedChange={setPreviewCharging}
                />
              </label>
            </div>
          </div>

          <div className="grid grid-cols-10 gap-2">
            {[...simulatedSegments].reverse().map((seg) => {
              const isOff =
                seg.screen[0] === 0 && seg.screen[1] === 0 && seg.screen[2] === 0;
              const cssColor = `rgb(${seg.screen[0]}, ${seg.screen[1]}, ${seg.screen[2]})`;
              return (
                <div key={seg.ledIdx} className="flex flex-col items-center gap-1">
                  <div
                    className="h-6 w-full rounded-lg border border-border/70 transition-all"
                    style={{
                      backgroundColor: isOff ? "#0f172a" : cssColor,
                      boxShadow: isOff ? "none" : `0 0 10px ${cssColor}`,
                    }}
                    title={`LED #${seg.ledIdx} (${seg.threshold}%) · 硬件值 ${rgbToHex(seg.raw)}`}
                  />
                  <span className="font-mono text-[10px] text-muted-foreground">
                    {seg.threshold}%
                  </span>
                </div>
              );
            })}
          </div>
        </div>

        {/* 7 个槽位网格 + 右侧色盘调节 */}
        <div className="grid grid-cols-1 gap-5 lg:grid-cols-12">
          <div className="space-y-2.5 lg:col-span-7">
            <div className="text-xs font-medium text-muted-foreground">
              点击任意槽位在右侧调色（硬件 RGB 值直接驱动 WS2812 灯珠）
            </div>
            <div className="grid grid-cols-2 gap-2.5 sm:grid-cols-4">
              {BATTERY_PALETTE_SLOT_META.map((meta) => {
                const rgb = slotsDraft[meta.slot] ?? [0, 0, 0];
                const screenRgb = boostHardwareLedForScreen(rgb);
                const isOff = rgb[0] === 0 && rgb[1] === 0 && rgb[2] === 0;
                const active = selectedSlot === meta.slot;
                return (
                  <button
                    key={meta.slot}
                    type="button"
                    onClick={() => setSelectedSlot(meta.slot)}
                    className={`flex flex-col gap-2 rounded-xl border p-3 text-left transition-all ${
                      active
                        ? "border-primary bg-primary/10 shadow-sm"
                        : "border-border/80 bg-background/60 hover:bg-muted/40"
                    }`}
                  >
                    <div className="flex items-center justify-between gap-1.5">
                      <span className="text-xs font-semibold text-foreground">
                        {meta.label}
                      </span>
                      <span className="font-mono text-[10px] text-muted-foreground">
                        #{meta.slot}
                      </span>
                    </div>
                    <div className="flex items-center gap-2">
                      <span
                        className="h-5 w-5 shrink-0 rounded-full border border-border/80"
                        style={{
                          backgroundColor: isOff
                            ? "#0f172a"
                            : `rgb(${screenRgb[0]}, ${screenRgb[1]}, ${screenRgb[2]})`,
                        }}
                      />
                      <span className="font-mono text-[11px] text-muted-foreground">
                        {isOff ? "熄灭" : rgbToHex(rgb)}
                      </span>
                    </div>
                  </button>
                );
              })}
            </div>

            <div className="rounded-xl border border-border/70 bg-muted/25 px-3.5 py-2.5 text-xs text-muted-foreground">
              <strong className="text-foreground">
                当前选中【{activeMeta.label}】：
              </strong>
              {activeMeta.hint}
            </div>

            {/* 物理灯珠输出强度滑块 */}
            <div className="space-y-1.5 rounded-xl border border-border/75 bg-background/55 p-3.5">
              <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
                <span className="font-medium">
                  该槽位灯珠发光强度（建议 15%～35% 柔和不刺眼）
                </span>
                <div className="flex items-center gap-2">
                  <span className="font-mono text-muted-foreground">
                    {activeIntensityPct}% ({rgbToHex(activeRgb)})
                  </span>
                  <Button
                    type="button"
                    size="sm"
                    variant="ghost"
                    onClick={() => updateActiveSlotRgb([0, 0, 0])}
                  >
                    设为熄灭
                  </Button>
                </div>
              </div>
              <input
                type="range"
                min={0}
                max={255}
                step={1}
                value={activeHsv.value}
                onChange={(e) => {
                  const nextV = Number(e.target.value);
                  const nextRgb =
                    nextV <= 0
                      ? ([0, 0, 0] as RgbTuple)
                      : hsvToRgb(activeHsv.hue, activeHsv.saturation, nextV);
                  updateActiveSlotRgb(nextRgb);
                }}
                className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted"
              />
            </div>
          </div>

          {/* 右侧色盘 */}
          <div className="flex flex-col items-center justify-center rounded-xl border border-border/75 bg-background/45 p-3.5 lg:col-span-5">
            <HsvColorWheel
              hue={activeHsv.hue}
              saturation={activeHsv.saturation}
              onChange={({ hue, saturation }) => {
                // 若当前槽位处于 0 熄灭态，点选色盘自动赋予柔和默认强度 0x29 (16%)
                const v = activeHsv.value > 0 ? activeHsv.value : 0x29;
                updateActiveSlotRgb(hsvToRgb(hue, saturation, v));
              }}
            />
          </div>
        </div>

        <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/70 pt-3">
          <Button
            type="button"
            variant="outline"
            size="sm"
            disabled={!usbReady || paletteQuery.isFetching || saveMutation.isPending}
            onClick={() => void paletteQuery.refetch()}
          >
            <RefreshCw
              className={`mr-1.5 h-3.5 w-3.5 ${paletteQuery.isFetching ? "animate-spin" : ""}`}
            />
            从键盘读取颜色
          </Button>

          <div className="flex flex-wrap items-center gap-2">
            <Button
              type="button"
              variant="ghost"
              size="sm"
              disabled={!isDirty || !paletteQuery.data || saveMutation.isPending}
              onClick={() =>
                paletteQuery.data && setSlotsDraft(cloneSlots(paletteQuery.data.slots))
              }
            >
              <RotateCcw className="mr-1.5 h-3.5 w-3.5" />
              撤销
            </Button>
            <Button
              type="button"
              size="sm"
              disabled={
                !usbReady ||
                Boolean(paletteQuery.error) ||
                paletteQuery.isFetching ||
                saveMutation.isPending ||
                (Boolean(paletteQuery.data) && !isDirty)
              }
              onClick={() => saveMutation.mutate()}
            >
              <Save className="mr-1.5 h-3.5 w-3.5" />
              {saveMutation.isPending ? "正在写入校验…" : "保存电量条颜色"}
            </Button>
          </div>
        </div>
      </CardContent>
    </Card>
  );
}
