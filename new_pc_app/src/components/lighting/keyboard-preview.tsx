import React, { useEffect, useRef, useState } from "react";
import { Badge, Button } from "@nayaccr/ui";
import {
  CircleDot,
  Grid3X3,
  Hash,
  Magnet,
  MonitorSmartphone,
  Pause,
  Play,
  Sparkles,
} from "lucide-react";
import { KnobRingModule } from "@/components/lighting/knob-ring-module";
import { MagneticKeypadSvgModule } from "@/components/lighting/magnetic-keypad-module";
import { useKeypadHub } from "@/components/providers/keypad-provider";
import { useAppPreferences } from "@/components/providers/preferences-provider";
import {
  ACTIVE_KEYBOARD_PLATE_LAYOUT,
  type KeyboardPlateLayout,
  type PlateKeyDef,
} from "@/lib/keyboard-layout";
import {
  renderLightingFrame,
  type LightingPreviewDraft,
  type LiveMusicFrameInput,
  type MusicPreviewParams,
  type RgbTuple,
  type RingOverlayMode,
} from "@/lib/lighting-simulator";

export interface KeyboardLightingPreviewProps {
  draft: LightingPreviewDraft;
  onDraftChange?: (updater: (prev: LightingPreviewDraft) => LightingPreviewDraft) => void;
  modeLabel: string;
  isDirty: boolean;
  layout?: KeyboardPlateLayout;
  batteryPercent?: number | null;
  batteryCharging?: boolean;
  batteryPalette?: ReadonlyArray<RgbTuple> | null;
  activeInput?: number;
  liveMusic?: LiveMusicFrameInput | null;
  musicParams?: MusicPreviewParams;
  /** 预留：后续旋钮接入上位机时直接嵌入灯环中央圆屏 */
  knobScreenSlot?: React.ReactNode;
}

const UNIT_PX = 52;
const KEY_GAP = 4.2;
const PAD_X = 24;
const PAD_Y = 22;

function rgbCss([r, g, b]: RgbTuple, alpha = 1): string {
  return alpha >= 1 ? `rgb(${r}, ${g}, ${b})` : `rgba(${r}, ${g}, ${b}, ${alpha})`;
}

function baseKeycapPalette(kind: PlateKeyDef["kind"]): {
  shell: string;
  top: string;
  text: string;
} {
  switch (kind) {
    case "accent":
      return { shell: "#17253b", top: "#1e3250", text: "#cbd5e1" };
    case "custom":
      return { shell: "#192238", top: "#222f4c", text: "#cbd5e1" };
    case "mod":
    case "arrow":
      return { shell: "#121927", top: "#182133", text: "#94a3b8" };
    default:
      return { shell: "#161f30", top: "#1e293e", text: "#cbd5e1" };
  }
}

export function KeyboardLightingPreview({
  draft,
  onDraftChange,
  modeLabel,
  isDirty,
  layout = ACTIVE_KEYBOARD_PLATE_LAYOUT,
  batteryPercent = 80,
  batteryCharging = false,
  batteryPalette = null,
  activeInput = 0,
  liveMusic = null,
  musicParams,
  knobScreenSlot,
}: KeyboardLightingPreviewProps) {
  const { developerMode } = useAppPreferences();
  const {
    hub: keypadHub,
    hardwareAttached,
    effectiveAttached,
    effectiveSide,
    effectiveModule,
    seamWaveEpoch,
    triggerMagneticPreview,
    wallpaperPreviewUrl,
  } = useKeypadHub();
  const [paused, setPaused] = useState(false);
  const [showLedIndex, setShowLedIndex] = useState(false);
  const [ringOverlayMode, setRingOverlayMode] = useState<RingOverlayMode>("hardware");
  const [seamShockProgress, setSeamShockProgress] = useState<number | null>(null);

  useEffect(() => {
    if (seamWaveEpoch <= 0) return;
    let raf = 0;
    const t0 = performance.now();
    const duration = 620;
    const step = (now: number) => {
      const p = Math.min(1, (now - t0) / duration);
      setSeamShockProgress(p);
      if (p < 1) {
        raf = window.requestAnimationFrame(step);
      } else {
        setSeamShockProgress(null);
      }
    };
    raf = window.requestAnimationFrame(step);
    return () => window.cancelAnimationFrame(raf);
  }, [seamWaveEpoch]);

  useEffect(() => {
    if (!developerMode && showLedIndex) {
      setShowLedIndex(false);
    }
  }, [developerMode, showLedIndex]);

  const liveMusicRef = useRef<LiveMusicFrameInput | null>(liveMusic);
  liveMusicRef.current = liveMusic;
  const musicParamsRef = useRef<MusicPreviewParams | undefined>(musicParams);
  musicParamsRef.current = musicParams;

  const [frame, setFrame] = useState(() =>
    renderLightingFrame(draft, 0, {
      batteryPercent,
      batteryCharging,
      batteryPalette,
      activeInput,
      ringOverlayMode,
      liveMusic,
      musicParams,
    })
  );
  const startTimeRef = useRef<number | null>(null);
  const frozenElapsedRef = useRef<number>(0);

  const isAnimatedMode = draft.mode !== 0 && draft.mode !== 5 && draft.value > 0;

  useEffect(() => {
    if (!isAnimatedMode || paused) {
      setFrame(
        renderLightingFrame(draft, frozenElapsedRef.current, {
          batteryPercent,
          batteryCharging,
          batteryPalette,
          activeInput,
          ringOverlayMode,
          liveMusic: liveMusicRef.current,
          musicParams: musicParamsRef.current,
        })
      );
      return;
    }

    let rafId = 0;
    let lastPaint = 0;

    const tick = (timestamp: number) => {
      if (startTimeRef.current === null) {
        startTimeRef.current = timestamp - frozenElapsedRef.current;
      }
      const elapsed = timestamp - startTimeRef.current;
      frozenElapsedRef.current = elapsed;

      if (timestamp - lastPaint >= 32) {
        lastPaint = timestamp;
        setFrame(
          renderLightingFrame(draft, elapsed, {
            batteryPercent,
            batteryCharging,
            batteryPalette,
            activeInput,
            ringOverlayMode,
            liveMusic: liveMusicRef.current,
            musicParams: musicParamsRef.current,
          })
        );
      }
      rafId = window.requestAnimationFrame(tick);
    };

    rafId = window.requestAnimationFrame(tick);
    return () => window.cancelAnimationFrame(rafId);
  }, [
    activeInput,
    batteryCharging,
    batteryPalette,
    batteryPercent,
    draft,
    isAnimatedMode,
    paused,
    ringOverlayMode,
  ]);

  const mainWidth = layout.widthU * UNIT_PX + PAD_X * 2;
  const svgHeight = layout.heightU * UNIT_PX + PAD_Y * 2;
  const keypadOuterW = 4.65 * UNIT_PX + 24;
  const seamGap = 6;
  const totalSvgWidth = effectiveAttached
    ? mainWidth + keypadOuterW + seamGap
    : mainWidth;
  const mainOffsetX =
    effectiveAttached && effectiveSide === "left" ? keypadOuterW + seamGap : 0;
  const keypadX =
    effectiveSide === "left" ? 6 : mainWidth - 6 + seamGap;

  // 采样主键盘左/右边缘 6 行灯珠色彩，让彩虹与音乐律动无缝流入磁吸小键盘
  const leftEdgeIndices = [0, 26, 27, 53, 54, 73];
  const rightEdgeIndices = [12, 13, 40, 74, 76, 79];
  const edgeColors: RgbTuple[] = (
    effectiveSide === "left" ? leftEdgeIndices : rightEdgeIndices
  ).map((idx) => frame.pixels[idx] ?? [34, 211, 238]);

  const pillX = PAD_X + layout.statusPill.x * UNIT_PX;
  const pillY = PAD_Y + layout.statusPill.y * UNIT_PX;
  const pillW = layout.statusPill.w * UNIT_PX;
  const pillH = layout.statusPill.h * UNIT_PX;

  return (
    <div className="rounded-2xl border border-border/80 bg-card/85 p-4 shadow-sm backdrop-blur-md sm:p-5">
      {/* 顶部控制栏 */}
      <div className="mb-3.5 flex flex-wrap items-center justify-between gap-2">
        <div className="flex flex-wrap items-center gap-2">
          <div className="inline-flex items-center gap-1.5 text-sm font-semibold text-foreground">
            <Sparkles className="h-4 w-4 text-primary" />
            <span>魔改版 80 键 + 360° 灯环旋钮实时预览</span>
          </div>
          <Badge variant={isDirty ? "warning" : "secondary"} className="text-[11px]">
            {isDirty ? "预览中（未写入键盘）" : "与键盘已保存状态一致"}
          </Badge>
          {frame.usesLiveAudio && (
            <Badge variant="success" className="text-[11px]">
              实时电脑音频律动中
            </Badge>
          )}
          {frame.usesSyntheticAudio && (
            <Badge variant="outline" className="text-[11px]">
              合成音频节拍演示
            </Badge>
          )}
        </div>

        <div className="flex flex-wrap items-center gap-1.5">
          {/* 双侧磁吸小键盘方位切换（◀ 左吸 | 分离 | 右吸 ▶） */}
          <div
            className="inline-flex items-center rounded-xl border border-border/80 bg-muted/45 p-0.5 text-xs"
            role="group"
            aria-label="磁吸小键盘左右吸附预览控制"
          >
            <Magnet className="mx-1.5 h-3.5 w-3.5 text-primary" />
            <button
              type="button"
              onClick={() => triggerMagneticPreview("left")}
              className={`rounded-lg px-2 py-1 font-medium transition-colors ${
                effectiveAttached && effectiveSide === "left"
                  ? "bg-primary text-primary-foreground shadow-sm"
                  : "text-muted-foreground hover:text-foreground"
              }`}
              title="将小键盘吸附在主键盘左侧磁吸触点并触发飞入动效"
            >
              ◀ 左吸
            </button>
            <button
              type="button"
              onClick={() => triggerMagneticPreview("detached")}
              className={`rounded-lg px-2 py-1 font-medium transition-colors ${
                !effectiveAttached
                  ? "bg-background text-foreground shadow-sm"
                  : "text-muted-foreground hover:text-foreground"
              }`}
              title="分离磁吸小键盘"
            >
              分离
            </button>
            <button
              type="button"
              onClick={() => triggerMagneticPreview("right")}
              className={`rounded-lg px-2 py-1 font-medium transition-colors ${
                effectiveAttached && effectiveSide === "right"
                  ? "bg-primary text-primary-foreground shadow-sm"
                  : "text-muted-foreground hover:text-foreground"
              }`}
              title="将小键盘吸附在主键盘右侧磁吸触点并触发飞入动效"
            >
              右吸 ▶
            </button>
          </div>

          {/* 顶部热更换磁吸模块切换（5寸触控副屏 ↔ 74HC165D 机械轴座） */}
          {effectiveAttached && (
            <div
              className="inline-flex items-center rounded-xl border border-border/80 bg-muted/45 p-0.5 text-xs"
              role="group"
              aria-label="热更换顶部模块切换"
            >
              <button
                type="button"
                onClick={() => triggerMagneticPreview(effectiveSide, "screen")}
                className={`inline-flex items-center gap-1 rounded-lg px-2 py-1 font-medium transition-colors ${
                  effectiveModule === "screen"
                    ? "bg-cyan-500/20 text-cyan-500 dark:text-cyan-300"
                    : "text-muted-foreground hover:text-foreground"
                }`}
                title="热更换为 5.0 寸 480×854 IPS 触控副屏模块"
              >
                <MonitorSmartphone className="h-3.5 w-3.5" />
                5寸副屏
              </button>
              <button
                type="button"
                onClick={() => triggerMagneticPreview(effectiveSide, "matrix")}
                className={`inline-flex items-center gap-1 rounded-lg px-2 py-1 font-medium transition-colors ${
                  effectiveModule === "matrix"
                    ? "bg-cyan-500/20 text-cyan-500 dark:text-cyan-300"
                    : "text-muted-foreground hover:text-foreground"
                }`}
                title="热更换为 74HC165D 21 键机械轴座矩阵模块"
              >
                <Grid3X3 className="h-3.5 w-3.5" />
                机械轴座
              </button>
            </div>
          )}
          {hardwareAttached && (
            <Badge variant="success" className="text-[11px]">
              实机磁吸在线
            </Badge>
          )}

          <Button
            type="button"
            variant={ringOverlayMode === "effect" ? "secondary" : "ghost"}
            size="sm"
            onClick={() =>
              setRingOverlayMode((prev) => (prev === "hardware" ? "effect" : "hardware"))
            }
            title="切换右上 12 灯珠灯环的显示方式：实机状态（北侧随灯效 + 10 段电量环）或全环跟随主灯效"
          >
            <CircleDot className="mr-1.5 h-3.5 w-3.5 text-primary" />
            {ringOverlayMode === "hardware" ? "灯环：实机电量+灯效" : "灯环：全环灯效"}
          </Button>

          {developerMode && (
            <Button
              type="button"
              variant={showLedIndex ? "secondary" : "ghost"}
              size="sm"
              onClick={() => setShowLedIndex((prev) => !prev)}
              title="显示每颗按键与灯环对应的固件 WS2812 灯珠序号（0..95）"
            >
              <Hash className="mr-1 h-3.5 w-3.5" />
              灯珠号
            </Button>
          )}

          {isAnimatedMode && (
            <Button
              type="button"
              variant="ghost"
              size="sm"
              onClick={() => {
                if (paused) {
                  startTimeRef.current = null;
                }
                setPaused((prev) => !prev);
              }}
            >
              {paused ? (
                <>
                  <Play className="mr-1 h-3.5 w-3.5" />
                  继续动画
                </>
              ) : (
                <>
                  <Pause className="mr-1 h-3.5 w-3.5" />
                  暂停动画
                </>
              )}
            </Button>
          )}
        </div>
      </div>

      {/* CNC 阳极氧化铝外壳与定位板画布（支持左右双侧磁吸小键盘平滑延展） */}
      <div className="overflow-x-auto rounded-2xl border border-slate-800/90 bg-gradient-to-b from-slate-900 via-slate-950 to-slate-900 p-3 shadow-inner sm:p-4">
        <svg
          viewBox={`0 0 ${totalSvgWidth} ${svgHeight}`}
          className={`mx-auto block h-auto w-full select-none transition-all duration-500 ${
            effectiveAttached ? "max-w-[1340px]" : "max-w-[1060px]"
          }`}
          role="img"
          aria-label={`魔改版键盘与磁吸模块实时预览：${modeLabel}`}
        >
          <defs>
            <linearGradient id="lx-chassis-bezel" x1="0" y1="0" x2="0" y2="1">
              <stop offset="0%" stopColor="#162033" />
              <stop offset="50%" stopColor="#0b101b" />
              <stop offset="100%" stopColor="#0f1728" />
            </linearGradient>
            <radialGradient id="lx-knob-metal-grad" cx="38%" cy="32%" r="70%">
              <stop offset="0%" stopColor="#334155" />
              <stop offset="55%" stopColor="#1e293b" />
              <stop offset="100%" stopColor="#0f172a" />
            </radialGradient>
          </defs>

          {/* 模块化磁吸小键盘（左吸或右吸时呈现，含接缝冲击波与副屏/轴座热更换形态） */}
          {effectiveAttached && (
            <MagneticKeypadSvgModule
              x={keypadX}
              y={6}
              width={keypadOuterW - 12}
              height={svgHeight - 12}
              side={effectiveSide}
              activeModule={effectiveModule}
              edgeColors={edgeColors}
              seamShockProgress={seamShockProgress}
              telemetry={keypadHub.pcTelemetry}
              pressedMask={keypadHub.pressedMask}
              wallpaperPreviewUrl={wallpaperPreviewUrl}
              liveBands={liveMusic?.bands ?? null}
            />
          )}

          {/* 80 键主键盘主体（左吸时自动右移让出左侧磁吸舱位） */}
          <g transform={`translate(${mainOffsetX}, 0)`}>
            {/* 左侧与右侧实物镀金磁吸 Pogo 触点组（左右双侧对称布置） */}
            {[0.3, 0.43, 0.57, 0.7].map((ratio, idx) => (
              <React.Fragment key={idx}>
                <rect
                  x={3.5}
                  y={svgHeight * ratio - 4}
                  width={4.5}
                  height={8}
                  rx={2}
                  fill={
                    effectiveAttached && effectiveSide === "left"
                      ? "#38bdf8"
                      : "#d97706"
                  }
                  opacity={effectiveAttached && effectiveSide === "left" ? 0.95 : 0.72}
                />
                <rect
                  x={mainWidth - 8}
                  y={svgHeight * ratio - 4}
                  width={4.5}
                  height={8}
                  rx={2}
                  fill={
                    effectiveAttached && effectiveSide === "right"
                      ? "#38bdf8"
                      : "#d97706"
                  }
                  opacity={effectiveAttached && effectiveSide === "right" ? 0.95 : 0.72}
                />
              </React.Fragment>
            ))}

            {/* 键盘外框倒角底壳 */}
            <rect
              x={6}
              y={6}
              width={mainWidth - 12}
              height={svgHeight - 12}
              rx={18}
              fill="url(#lx-chassis-bezel)"
              stroke="#24324a"
              strokeWidth={1.5}
            />
            {/* 定位板内沉阶梯线 */}
            <rect
              x={13}
              y={13}
              width={mainWidth - 26}
              height={svgHeight - 26}
              rx={13}
              fill="#090e18"
              stroke="#172133"
              strokeWidth={1}
            />

          {/* CAD 定位板开槽（Flex Cuts）细节还原 */}
          {layout.flexCuts.map((slot, idx) => (
            <rect
              key={idx}
              x={PAD_X + slot.x * UNIT_PX}
              y={PAD_Y + slot.y * UNIT_PX}
              width={slot.w * UNIT_PX}
              height={slot.h * UNIT_PX}
              rx={Math.min(slot.w, slot.h) * UNIT_PX * 0.5}
              fill="#04070d"
              stroke="#151f30"
              strokeWidth={0.7}
            />
          ))}

          {/* 右上：360° 完整 12 灯珠环形灯带 + 同心内嵌多媒体旋钮舱 */}
          <KnobRingModule
            geometry={layout.knobRing}
            unitPx={UNIT_PX}
            padX={PAD_X}
            padY={PAD_Y}
            pixels={frame.pixels}
            draft={draft}
            onDraftChange={onDraftChange}
            batteryPercent={batteryPercent}
            activeInput={activeInput}
            showLedIndex={showLedIndex}
            customScreenSlot={knobScreenSlot}
          />

          {/* 灯环正下方、右侧 3×2 区上方的横向胶囊导光状态窗（LED 80=CAPS, 81=NUM, 82=LINK） */}
          <g aria-label="状态指示胶囊导光条">
            <rect
              x={pillX}
              y={pillY}
              width={pillW}
              height={pillH}
              rx={pillH / 2}
              fill="#0d1422"
              stroke="#243148"
              strokeWidth={1.1}
            />
            {layout.statusPill.leds.map((ind) => {
              const rgb = frame.pixels[ind.ledIndex] ?? [0, 0, 0];
              const segGap = 5;
              const innerPad = 5;
              const segW = (pillW - innerPad * 2 - segGap * 2) / 3;
              const segH = pillH - 9;
              const sx = pillX + innerPad + ind.slot * (segW + segGap);
              const sy = pillY + (pillH - segH) / 2;

              return (
                <g key={ind.id}>
                  <rect
                    x={sx}
                    y={sy}
                    width={segW}
                    height={segH}
                    rx={segH / 2}
                    fill={rgbCss(rgb, 0.86)}
                    stroke={rgbCss(rgb, 0.95)}
                    strokeWidth={0.6}
                  />
                  <text
                    x={sx + segW / 2}
                    y={pillY + pillH + 10}
                    textAnchor="middle"
                    fill="#64748b"
                    fontSize={7.2}
                    fontWeight={600}
                    fontFamily="ui-monospace, SFMono-Regular, monospace"
                  >
                    {showLedIndex ? `#${ind.ledIndex}` : ind.label}
                  </text>
                </g>
              );
            })}
            {/* 右侧对称装饰定位圆点（还原定位板 CAD 右侧导光孔细节） */}
            <circle
              cx={PAD_X + 17.75 * UNIT_PX}
              cy={pillY + pillH / 2}
              r={4.2}
              fill="#111a2c"
              stroke="#27354d"
              strokeWidth={0.9}
            />
          </g>

          {/* 80 颗主键区轴下背光与键帽排版 */}
          {layout.keys.map((k) => {
            const rgb = frame.pixels[k.ledIndex] ?? [0, 0, 0];
            const intensity = Math.max(rgb[0], rgb[1], rgb[2]) / 255;
            const palette = baseKeycapPalette(k.kind);

            const outerX = PAD_X + k.x * UNIT_PX + KEY_GAP / 2;
            const outerY = PAD_Y + k.y * UNIT_PX + KEY_GAP / 2;
            const outerW = k.w * UNIT_PX - KEY_GAP;
            const outerH = k.h * UNIT_PX - KEY_GAP;

            const capInset = 4.0;
            const capX = outerX + capInset;
            const capY = outerY + capInset - 0.7;
            const capW = Math.max(10, outerW - capInset * 2);
            const capH = Math.max(10, outerH - capInset * 2);

            const hasShift = Boolean(k.shiftLabel && !showLedIndex);
            const hasBottomNote = Boolean(showLedIndex || k.subLabel);

            const mainFontSize =
              k.label.length >= 7
                ? 9.2
                : k.label.length >= 4
                  ? 10.2
                  : k.kind === "arrow"
                    ? 13
                    : 11.8;

            const mainY = hasShift
              ? capY + capH * 0.64
              : hasBottomNote
                ? capY + capH * 0.42
                : capY + capH * 0.53;

            return (
              <g key={k.id}>
                {/* 轴下导光缝隙底光（Per-Key Underglow） */}
                <rect
                  x={outerX - 1.1}
                  y={outerY - 1.1}
                  width={outerW + 2.2}
                  height={outerH + 2.2}
                  rx={8}
                  fill={intensity > 0.01 ? rgbCss(rgb, 0.24 + intensity * 0.58) : "#0c1220"}
                />

                {/* 键帽侧裙底座 */}
                <rect
                  x={outerX}
                  y={outerY}
                  width={outerW}
                  height={outerH}
                  rx={7}
                  fill={palette.shell}
                  stroke={intensity > 0.02 ? rgbCss(rgb, 0.55 + intensity * 0.45) : "#243146"}
                  strokeWidth={intensity > 0.02 ? 1.35 : 0.95}
                />

                {/* 键帽内凹顶面 */}
                <rect
                  x={capX}
                  y={capY}
                  width={capW}
                  height={capH}
                  rx={5}
                  fill={palette.top}
                />
                {intensity > 0.02 && (
                  <rect
                    x={capX}
                    y={capY}
                    width={capW}
                    height={capH}
                    rx={5}
                    fill={rgbCss(rgb, 0.1 + intensity * 0.17)}
                  />
                )}

                {/* 空格键横条微雕导光槽 */}
                {k.id === "space" && (
                  <rect
                    x={capX + capW * 0.36}
                    y={capY + capH * 0.48}
                    width={capW * 0.28}
                    height={2.6}
                    rx={1.3}
                    fill={intensity > 0.08 ? rgbCss(rgb, 0.88) : "#475569"}
                  />
                )}

                {/* 左上角上档副字符（~ ! @ # ...） */}
                {hasShift && (
                  <text
                    x={capX + 6}
                    y={capY + 9.5}
                    textAnchor="start"
                    dominantBaseline="middle"
                    fill={intensity > 0.25 ? rgbCss(rgb, 0.78) : "#64748b"}
                    fontSize={8.2}
                    fontWeight={600}
                  >
                    {k.shiftLabel}
                  </text>
                )}

                {/* 键帽主字符 */}
                {k.label && (
                  <text
                    x={hasShift && !hasBottomNote ? capX + capW * 0.54 : capX + capW / 2}
                    y={mainY}
                    textAnchor="middle"
                    dominantBaseline="middle"
                    fill={intensity > 0.14 ? rgbCss(rgb, 0.98) : palette.text}
                    fontSize={mainFontSize}
                    fontWeight={600}
                    letterSpacing={k.label.length >= 5 ? "-0.02em" : undefined}
                  >
                    {k.label}
                  </text>
                )}

                {/* 底部功能副标签或开发者 #灯珠号 */}
                {hasBottomNote && (
                  <text
                    x={hasShift ? capX + capW - 5 : capX + capW / 2}
                    y={hasShift ? capY + 9.5 : capY + capH * 0.79}
                    textAnchor={hasShift ? "end" : "middle"}
                    dominantBaseline="middle"
                    fill={showLedIndex ? "#38bdf8" : "#64748b"}
                    fontSize={7.6}
                    fontWeight={500}
                    fontFamily="ui-monospace, SFMono-Regular, monospace"
                  >
                    {showLedIndex ? `#${k.ledIndex}` : k.subLabel}
                  </text>
                )}
              </g>
            );
          })}
          </g>
        </svg>
      </div>

      {/* 底部提示栏 */}
      <div className="mt-2.5 flex flex-wrap items-center justify-between gap-2 text-xs text-muted-foreground">
        <span>
          当前预览：{modeLabel} · 亮度 {Math.round((draft.value * 100) / 255)}% · 速度{" "}
          {draft.speed}（周期 {6000 - draft.speed * 50} ms）
        </span>
        <span>
          可直接拖动右上角灯环内的<strong>旋钮外圈</strong>实时调色/调光（点击圆屏切换表盘），满意后点击「保存到键盘」
        </span>
      </div>
    </div>
  );
}
