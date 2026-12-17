import React, { useCallback, useEffect, useRef, useState } from "react";
import { listen } from "@tauri-apps/api/event";
import type { PlateKnobRingGeometry } from "@/lib/keyboard-layout";
import type { LightingPreviewDraft, RgbTuple } from "@/lib/lighting-simulator";
import { isTauriRuntime, type KnobRealtimeEvent } from "@/lib/tauri";

export type KnobDialMode = "telemetry" | "hue" | "brightness";

export interface KnobRingModuleProps {
  geometry: PlateKnobRingGeometry;
  unitPx: number;
  padX: number;
  padY: number;
  pixels: ReadonlyArray<RgbTuple>;
  draft: LightingPreviewDraft;
  onDraftChange?: (updater: (prev: LightingPreviewDraft) => LightingPreviewDraft) => void;
  batteryPercent?: number | null;
  activeInput?: number;
  showLedIndex?: boolean;
  /** 预留给后续真实旋钮接入上位机时的中心圆屏自定义渲染槽位 */
  customScreenSlot?: React.ReactNode;
}

const INPUT_SHORT_BADGE: Record<number, string> = {
  0: "USB",
  1: "BLE",
  2: "Wi-Fi",
  3: "2.4G",
  4: "SLE",
};

function rgbCss([r, g, b]: RgbTuple, alpha = 1): string {
  return alpha >= 1 ? `rgb(${r}, ${g}, ${b})` : `rgba(${r}, ${g}, ${b}, ${alpha})`;
}

/** 极坐标转笛卡尔坐标（0° = 正北 12 点钟，顺时针） */
function polarToCartesian(cx: number, cy: number, r: number, angleDeg: number): [number, number] {
  const rad = ((angleDeg - 90) * Math.PI) / 180;
  return [cx + r * Math.cos(rad), cy + r * Math.sin(rad)];
}

/** 生成环形扇区 SVG Path */
function describeRingSector(
  cx: number,
  cy: number,
  rInner: number,
  rOuter: number,
  startDeg: number,
  endDeg: number
): string {
  const [x1Out, y1Out] = polarToCartesian(cx, cy, rOuter, startDeg);
  const [x2Out, y2Out] = polarToCartesian(cx, cy, rOuter, endDeg);
  const [x2In, y2In] = polarToCartesian(cx, cy, rInner, endDeg);
  const [x1In, y1In] = polarToCartesian(cx, cy, rInner, startDeg);
  const largeArc = endDeg - startDeg > 180 ? 1 : 0;

  return [
    `M ${x1Out.toFixed(2)} ${y1Out.toFixed(2)}`,
    `A ${rOuter.toFixed(2)} ${rOuter.toFixed(2)} 0 ${largeArc} 1 ${x2Out.toFixed(2)} ${y2Out.toFixed(2)}`,
    `L ${x2In.toFixed(2)} ${y2In.toFixed(2)}`,
    `A ${rInner.toFixed(2)} ${rInner.toFixed(2)} 0 ${largeArc} 0 ${x1In.toFixed(2)} ${y1In.toFixed(2)}`,
    "Z",
  ].join(" ");
}

export function KnobRingModule({
  geometry,
  unitPx,
  padX,
  padY,
  pixels,
  draft,
  onDraftChange,
  batteryPercent = 80,
  activeInput = 0,
  showLedIndex = false,
  customScreenSlot,
}: KnobRingModuleProps) {
  const cx = padX + geometry.cx * unitPx;
  const cy = padY + geometry.cy * unitPx;
  const rCutout = geometry.cutoutRadiusU * unitPx;
  const rRingOuter = geometry.ringOuterRadiusU * unitPx;
  const rRingInner = geometry.ringInnerRadiusU * unitPx;
  const rKnobOuter = geometry.knobOuterRadiusU * unitPx;
  const rScreen = geometry.knobScreenRadiusU * unitPx;

  const [dialMode, setDialMode] = useState<KnobDialMode>("telemetry");
  const [visualAngle, setVisualAngle] = useState<number>(0);
  const [dragging, setDragging] = useState(false);

  useEffect(() => {
    if (!isTauriRuntime()) return;
    let unlisten: (() => void) | undefined;
    void listen<KnobRealtimeEvent>("lx://knob-event", (ev) => {
      setVisualAngle(ev.payload.virtualAngleDeg % 360);
    }).then((fn) => {
      unlisten = fn;
    });
    return () => {
      if (unlisten) unlisten();
    };
  }, []);

  const groupRef = useRef<SVGGElement | null>(null);
  const lastPointerAngleRef = useRef<number | null>(null);

  const computePointerDeg = useCallback(
    (clientX: number, clientY: number): number | null => {
      const svg = groupRef.current?.ownerSVGElement;
      if (!svg) return null;
      const rect = svg.getBoundingClientRect();
      if (rect.width <= 0 || rect.height <= 0) return null;
      const viewBox = svg.viewBox.baseVal;
      const svgX = ((clientX - rect.left) / rect.width) * viewBox.width;
      const svgY = ((clientY - rect.top) / rect.height) * viewBox.height;
      const rad = Math.atan2(svgY - cy, svgX - cx);
      return ((rad * 180) / Math.PI + 90 + 360) % 360;
    },
    [cx, cy]
  );

  const handleDialPointerDown = (e: React.PointerEvent<SVGCircleElement>) => {
    if (!onDraftChange) return;
    const angle = computePointerDeg(e.clientX, e.clientY);
    if (angle === null) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    lastPointerAngleRef.current = angle;
    setDragging(true);
    if (dialMode === "telemetry") {
      setDialMode(draft.mode === 5 ? "brightness" : "hue");
    }
  };

  const handleDialPointerMove = (e: React.PointerEvent<SVGCircleElement>) => {
    if (!dragging || !onDraftChange || lastPointerAngleRef.current === null) return;
    const angle = computePointerDeg(e.clientX, e.clientY);
    if (angle === null) return;
    let delta = angle - lastPointerAngleRef.current;
    if (delta > 180) delta -= 360;
    if (delta < -180) delta += 360;
    lastPointerAngleRef.current = angle;
    if (Math.abs(delta) < 0.2) return;

    setVisualAngle((prev) => (prev + delta) % 360);

    const activeDial = dialMode === "telemetry" ? "hue" : dialMode;
    onDraftChange((prev) => {
      if (activeDial === "hue") {
        const nextHue = Math.round(prev.hue + (delta * 256) / 360) & 255;
        return { ...prev, hue: nextHue };
      }
      const nextVal = Math.max(0, Math.min(255, Math.round(prev.value + delta * 1.15)));
      return { ...prev, value: nextVal };
    });
  };

  const handleDialPointerUp = (e: React.PointerEvent<SVGCircleElement>) => {
    if (dragging) {
      try {
        e.currentTarget.releasePointerCapture(e.pointerId);
      } catch {
        /* ignore */
      }
    }
    setDragging(false);
    lastPointerAngleRef.current = null;
  };

  const cycleScreenMode = () => {
    setDialMode((prev) =>
      prev === "telemetry" ? "hue" : prev === "hue" ? "brightness" : "telemetry"
    );
  };

  // 计算整圈平均发光强度，用于中心柔和环境晕染
  let avgR = 0;
  let avgG = 0;
  let avgB = 0;
  for (const seg of geometry.segments) {
    const c = pixels[seg.ledIndex] ?? [0, 0, 0];
    avgR += c[0];
    avgG += c[1];
    avgB += c[2];
  }
  const segCount = Math.max(1, geometry.segments.length);
  const ambientRgb: RgbTuple = [
    Math.round(avgR / segCount),
    Math.round(avgG / segCount),
    Math.round(avgB / segCount),
  ];
  const ambientStrength = Math.max(ambientRgb[0], ambientRgb[1], ambientRgb[2]) / 255;

  const hueDeg = Math.round((draft.hue * 360) / 255);
  const brightPct = Math.round((draft.value * 100) / 255);
  const pointerIndicatorDeg =
    dialMode === "hue"
      ? hueDeg
      : dialMode === "brightness"
        ? -135 + (brightPct / 100) * 270
        : visualAngle;
  const [dotX, dotY] = polarToCartesian(cx, cy, (rKnobOuter + rScreen) / 2, pointerIndicatorDeg);

  return (
    <g ref={groupRef} aria-label="360° 完整环形灯带与多媒体旋钮舱">
      {/* 1. 定位板圆形下沉开孔槽 */}
      <circle
        cx={cx}
        cy={cy}
        r={rCutout}
        fill="#070b14"
        stroke="#1e293b"
        strokeWidth={1.6}
      />

      {/* 2. 灯环环境外晕光层 */}
      {ambientStrength > 0.02 && (
        <circle
          cx={cx}
          cy={cy}
          r={(rRingOuter + rRingInner) / 2}
          fill="none"
          stroke={rgbCss(ambientRgb, 0.14 + ambientStrength * 0.22)}
          strokeWidth={rRingOuter - rRingInner + 10}
        />
      )}

      {/* 3. 360° 连续亚克力柔光导光底环（确保未点亮段也形成完整一体圆环） */}
      <circle
        cx={cx}
        cy={cy}
        r={(rRingOuter + rRingInner) / 2}
        fill="none"
        stroke="#131c2e"
        strokeWidth={rRingOuter - rRingInner}
      />
      <circle
        cx={cx}
        cy={cy}
        r={rRingOuter}
        fill="none"
        stroke="#24324a"
        strokeWidth={0.9}
      />
      <circle
        cx={cx}
        cy={cy}
        r={rRingInner}
        fill="none"
        stroke="#1e293b"
        strokeWidth={0.9}
      />

      {/* 4. 12 颗 WS2812 环形扇区（LED 84..95，每颗 30° 拼合完整 360° 灯环） */}
      {geometry.segments.map((seg) => {
        const rgb = pixels[seg.ledIndex] ?? [0, 0, 0];
        const intensity = Math.max(rgb[0], rgb[1], rgb[2]) / 255;
        const sectorPath = describeRingSector(
          cx,
          cy,
          rRingInner + 0.8,
          rRingOuter - 0.8,
          seg.startDeg + 1.15,
          seg.endDeg - 1.15
        );
        const midDeg = (seg.startDeg + seg.endDeg) / 2;
        const [labelX, labelY] = polarToCartesian(
          cx,
          cy,
          (rRingInner + rRingOuter) / 2,
          midDeg
        );

        return (
          <g key={seg.id}>
            {intensity > 0.03 && (
              <path
                d={describeRingSector(
                  cx,
                  cy,
                  rRingInner - 1.5,
                  rRingOuter + 2.2,
                  seg.startDeg + 0.4,
                  seg.endDeg - 0.4
                )}
                fill={rgbCss(rgb, 0.16 + intensity * 0.26)}
              />
            )}
            <path
              d={sectorPath}
              fill={intensity > 0.02 ? rgbCss(rgb, 0.35 + intensity * 0.63) : "#182235"}
              stroke={intensity > 0.04 ? rgbCss(rgb, 0.85) : "#243149"}
              strokeWidth={0.75}
            />
            {showLedIndex && (
              <text
                x={labelX}
                y={labelY}
                textAnchor="middle"
                dominantBaseline="middle"
                fill="#f8fafc"
                stroke="#020617"
                strokeWidth={2}
                paintOrder="stroke"
                fontSize={7.5}
                fontWeight={700}
                fontFamily="ui-monospace, SFMono-Regular, monospace"
              >
                {seg.ledIndex}
              </text>
            )}
          </g>
        );
      })}

      {/* 5. 灯环内部同心多媒体旋钮（CNC 滚花金属外圈 + 可交互旋转阻尼层） */}
      <g>
        <circle
          cx={cx}
          cy={cy}
          r={rKnobOuter}
          fill="url(#lx-knob-metal-grad)"
          stroke={dragging ? "#38bdf8" : "#334155"}
          strokeWidth={dragging ? 1.8 : 1.2}
          className={onDraftChange ? "cursor-grab active:cursor-grabbing" : undefined}
          onPointerDown={handleDialPointerDown}
          onPointerMove={handleDialPointerMove}
          onPointerUp={handleDialPointerUp}
          onPointerCancel={handleDialPointerUp}
        >
          <title>拖动外圈模拟旋转旋钮（实时预览调色/调光），点击中心圆屏切换表盘</title>
        </circle>

        {/* 36 道滚花刻度线（随旋转角度同步转动） */}
        <g
          transform={`rotate(${visualAngle.toFixed(1)} ${cx.toFixed(2)} ${cy.toFixed(2)})`}
          className="pointer-events-none"
        >
          {Array.from({ length: 36 }, (_, idx) => {
            const deg = idx * 10;
            const [x1, y1] = polarToCartesian(cx, cy, rKnobOuter - 4.2, deg);
            const [x2, y2] = polarToCartesian(cx, cy, rKnobOuter - 1.2, deg);
            return (
              <line
                key={deg}
                x1={x1}
                y1={y1}
                x2={x2}
                y2={y2}
                stroke={idx % 3 === 0 ? "#64748b" : "#334155"}
                strokeWidth={idx % 3 === 0 ? 1.15 : 0.75}
                strokeLinecap="round"
              />
            );
          })}
        </g>

        {/* 旋钮方位指示荧光点 */}
        <circle
          cx={dotX}
          cy={dotY}
          r={2.4}
          fill="#38bdf8"
          className="pointer-events-none"
        />

        {/* 6. 旋钮中央圆形显示屏舱（点击切换表盘，同时预留 customScreenSlot 供后续真旋钮接入） */}
        <circle
          cx={cx}
          cy={cy}
          r={rScreen}
          fill="#060a12"
          stroke="#1e293b"
          strokeWidth={1.3}
          className="cursor-pointer"
          onClick={cycleScreenMode}
        >
          <title>点击切换旋钮圆屏预览模式（状态表盘 / 旋钮调色 / 旋钮调光）</title>
        </circle>

        {/* 圆屏边缘细微高光环 */}
        <circle
          cx={cx}
          cy={cy}
          r={rScreen - 2.5}
          fill="none"
          stroke={ambientStrength > 0.05 ? rgbCss(ambientRgb, 0.28) : "#1e293b"}
          strokeWidth={0.8}
          className="pointer-events-none"
        />

        {customScreenSlot ? (
          <foreignObject
            x={cx - rScreen * 0.78}
            y={cy - rScreen * 0.78}
            width={rScreen * 1.56}
            height={rScreen * 1.56}
            className="pointer-events-none"
          >
            <div className="flex h-full w-full items-center justify-center overflow-hidden rounded-full text-center">
              {customScreenSlot}
            </div>
          </foreignObject>
        ) : dialMode === "telemetry" ? (
          <g className="pointer-events-none">
            <text
              x={cx}
              y={cy - 14}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#38bdf8"
              fontSize={8.5}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {INPUT_SHORT_BADGE[activeInput] ?? "USB"} · KNOB
            </text>
            <text
              x={cx}
              y={cy + 2}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#f1f5f9"
              fontSize={14}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {batteryPercent !== null ? `${batteryPercent}%` : "--%"}
            </text>
            <text
              x={cx}
              y={cy + 17}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#64748b"
              fontSize={7.5}
            >
              点屏切换 · 拖圈调光
            </text>
          </g>
        ) : dialMode === "hue" ? (
          <g className="pointer-events-none">
            <text
              x={cx}
              y={cy - 14}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#38bdf8"
              fontSize={8}
              fontWeight={600}
            >
              旋钮调色 · HUE
            </text>
            <text
              x={cx}
              y={cy + 2}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#f8fafc"
              fontSize={14}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {hueDeg}°
            </text>
            <text
              x={cx}
              y={cy + 17}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#64748b"
              fontSize={7.5}
            >
              拖动外圈旋转色相
            </text>
          </g>
        ) : (
          <g className="pointer-events-none">
            <text
              x={cx}
              y={cy - 14}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#fbbf24"
              fontSize={8}
              fontWeight={600}
            >
              旋钮调光 · DIM
            </text>
            <text
              x={cx}
              y={cy + 2}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#f8fafc"
              fontSize={14}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {brightPct}%
            </text>
            <text
              x={cx}
              y={cy + 17}
              textAnchor="middle"
              dominantBaseline="middle"
              fill="#64748b"
              fontSize={7.5}
            >
              拖动外圈增减亮度
            </text>
          </g>
        )}
      </g>
    </g>
  );
}
