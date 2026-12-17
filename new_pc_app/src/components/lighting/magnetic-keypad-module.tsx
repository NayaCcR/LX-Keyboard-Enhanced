import React from "react";
import type { RgbTuple } from "@/lib/lighting-simulator";
import type {
  KeypadActiveModule,
  KeypadDockSide,
  PcTelemetrySnapshot,
} from "@/lib/tauri";

export interface MagneticKeypadSvgModuleProps {
  x: number;
  y: number;
  width: number;
  height: number;
  side: KeypadDockSide;
  activeModule: KeypadActiveModule;
  /** 从主键盘相邻边缘采样出的 6 行 RGB 颜色，实现跨磁吸接缝连续灯效流动 */
  edgeColors: ReadonlyArray<RgbTuple>;
  /** 0..1 接缝吸附冲击波动画进度（null 表示冲击波已结束） */
  seamShockProgress: number | null;
  telemetry: PcTelemetrySnapshot;
  pressedMask: number;
  wallpaperPreviewUrl: string | null;
  liveBands?: ReadonlyArray<number> | null;
}

interface SwitchKeyRect {
  index: number;
  label: string;
  col: number;
  row: number;
  w?: number;
  h?: number;
  accent?: boolean;
}

const MATRIX_21_KEYS: ReadonlyArray<SwitchKeyRect> = [
  // Row 0: 顶部 4 颗快捷宏键
  { index: 0, label: "Esc", col: 0, row: 0, accent: true },
  { index: 1, label: "Tab", col: 1, row: 0 },
  { index: 2, label: "Bksp", col: 2, row: 0 },
  { index: 3, label: "复制", col: 3, row: 0, accent: true },
  // Row 1
  { index: 4, label: "Num", col: 0, row: 1 },
  { index: 5, label: "/", col: 1, row: 1 },
  { index: 6, label: "*", col: 2, row: 1 },
  { index: 7, label: "-", col: 3, row: 1 },
  // Row 2
  { index: 8, label: "7", col: 0, row: 2 },
  { index: 9, label: "8", col: 1, row: 2 },
  { index: 10, label: "9", col: 2, row: 2 },
  { index: 11, label: "+", col: 3, row: 2, h: 2, accent: true },
  // Row 3
  { index: 12, label: "4", col: 0, row: 3 },
  { index: 13, label: "5", col: 1, row: 3 },
  { index: 14, label: "6", col: 2, row: 3 },
  // Row 4
  { index: 15, label: "1", col: 0, row: 4 },
  { index: 16, label: "2", col: 1, row: 4 },
  { index: 17, label: "3", col: 2, row: 4 },
  { index: 18, label: "Enter", col: 3, row: 4, h: 2, accent: true },
  // Row 5
  { index: 19, label: "0", col: 0, row: 5, w: 2 },
  { index: 20, label: ".", col: 2, row: 5 },
];

function rgbCss([r, g, b]: RgbTuple, alpha = 1): string {
  return alpha >= 1 ? `rgb(${r}, ${g}, ${b})` : `rgba(${r}, ${g}, ${b}, ${alpha})`;
}

export function MagneticKeypadSvgModule({
  x,
  y,
  width,
  height,
  side,
  activeModule,
  edgeColors,
  seamShockProgress,
  telemetry,
  pressedMask,
  wallpaperPreviewUrl,
  liveBands,
}: MagneticKeypadSvgModuleProps) {
  const primaryRgb: RgbTuple = edgeColors[2] ?? [34, 211, 238];
  const secondaryRgb: RgbTuple = edgeColors[4] ?? [139, 92, 246];
  const intensity = Math.max(primaryRgb[0], primaryRgb[1], primaryRgb[2]) / 255;

  const seamX = side === "left" ? x + width + 3 : x - 3;
  const pogoX = side === "left" ? x + width - 2.5 : x - 2.5;
  const clipId = `lx-kp-screen-clip-${side}`;

  const innerX = x + 15;
  const innerY = y + 15;
  const innerW = width - 30;
  const innerH = height - 30;

  const nowDate = new Date();
  const hh = String(nowDate.getHours()).padStart(2, "0");
  const mm = String(nowDate.getMinutes()).padStart(2, "0");

  return (
    <g aria-label={`磁吸小键盘模块（${side === "left" ? "左侧" : "右侧"} · ${activeModule}）`}>
      <defs>
        <clipPath id={clipId}>
          <rect x={innerX + 4} y={innerY + 4} width={innerW - 8} height={innerH - 8} rx={11} />
        </clipPath>
      </defs>

      {/* 磁吸接缝高能光柱与扩散冲击波（吸附或热更换瞬间触发） */}
      <line
        x1={seamX}
        y1={y + 22}
        x2={seamX}
        y2={y + height - 22}
        stroke={rgbCss(primaryRgb, 0.35 + intensity * 0.5)}
        strokeWidth={2.4}
        strokeLinecap="round"
      />
      {seamShockProgress !== null && (
        <g pointerEvents="none">
          <line
            x1={seamX}
            y1={y + 12}
            x2={seamX}
            y2={y + height - 12}
            stroke="#38bdf8"
            strokeOpacity={Math.max(0, 1 - seamShockProgress)}
            strokeWidth={3 + (1 - seamShockProgress) * 7}
            strokeLinecap="round"
          />
          <ellipse
            cx={seamX}
            cy={y + height / 2}
            rx={8 + seamShockProgress * 58}
            ry={32 + seamShockProgress * (height * 0.48)}
            fill="none"
            stroke="#22d3ee"
            strokeOpacity={Math.max(0, (1 - seamShockProgress) * 0.85)}
            strokeWidth={2.2}
          />
        </g>
      )}

      {/* 小键盘 CNC 阳极氧化铝外壳 */}
      <rect
        x={x}
        y={y}
        width={width}
        height={height}
        rx={18}
        fill="url(#lx-chassis-bezel)"
        stroke={intensity > 0.04 ? rgbCss(primaryRgb, 0.55 + intensity * 0.35) : "#24324a"}
        strokeWidth={1.6}
      />

      {/* 小键盘侧边 4 颗镀金磁吸 Pogo 顶针触点 */}
      {[0.3, 0.43, 0.57, 0.7].map((ratio, idx) => (
        <rect
          key={idx}
          x={pogoX}
          y={y + height * ratio - 4}
          width={5}
          height={8}
          rx={2}
          fill="#fbbf24"
          stroke="#38bdf8"
          strokeWidth={0.7}
        />
      ))}

      {/* 内沉底舱与环绕 RGB 导光槽 */}
      <rect
        x={x + 7}
        y={y + 7}
        width={width - 14}
        height={height - 14}
        rx={13}
        fill="#080d17"
        stroke={intensity > 0.03 ? rgbCss(secondaryRgb, 0.38 + intensity * 0.45) : "#172133"}
        strokeWidth={1.25}
      />

      {activeModule === "screen" ? (
        /* ==================== 形态 A：5.0" 480×854 IPS 触控副屏模块 ==================== */
        <g>
          {/* 屏幕黑边玻璃盖板 */}
          <rect
            x={innerX}
            y={innerY}
            width={innerW}
            height={innerH}
            rx={13}
            fill="#04070d"
            stroke="#1e293b"
            strokeWidth={1.2}
          />

          <g clipPath={`url(#${clipId})`}>
            {/* 默认深空流光底色或用户上传的 480×854 壁纸实时缩略 */}
            <rect
              x={innerX + 4}
              y={innerY + 4}
              width={innerW - 8}
              height={innerH - 8}
              fill="#07101e"
            />
            {wallpaperPreviewUrl ? (
              <image
                href={wallpaperPreviewUrl}
                x={innerX + 4}
                y={innerY + 4}
                width={innerW - 8}
                height={innerH - 8}
                preserveAspectRatio="xMidYMid slice"
                opacity={0.55}
              />
            ) : (
              <circle
                cx={innerX + innerW * 0.75}
                cy={innerY + innerH * 0.2}
                r={innerW * 0.55}
                fill={rgbCss(primaryRgb, 0.16)}
              />
            )}

            {/* 顶部状态胶囊 + 实时大时钟 */}
            <text
              x={innerX + 16}
              y={innerY + 26}
              fill="#38bdf8"
              fontSize={9}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              5.0&quot; IPS · 480×854
            </text>
            <circle
              cx={innerX + innerW - 18}
              cy={innerY + 23}
              r={3.5}
              fill="#22c55e"
            />

            <text
              x={innerX + 16}
              y={innerY + 62}
              fill="#f8fafc"
              fontSize={30}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {hh}:{mm}
            </text>
            <text
              x={innerX + 16}
              y={innerY + 78}
              fill="#94a3b8"
              fontSize={9.5}
              fontWeight={500}
            >
              ↑ {telemetry.netUpKbps.toFixed(0)} KB/s · ↓ {telemetry.netDownKbps.toFixed(0)} KB/s
            </text>

            {/* 电脑 CPU / 内存实时双进度仪表卡片 */}
            <rect
              x={innerX + 13}
              y={innerY + 92}
              width={innerW - 26}
              height={68}
              rx={9}
              fill="rgba(15, 23, 42, 0.76)"
              stroke="rgba(56, 189, 248, 0.25)"
              strokeWidth={0.9}
            />
            <text
              x={innerX + 22}
              y={innerY + 111}
              fill="#cbd5e1"
              fontSize={9.5}
              fontWeight={600}
            >
              CPU 负载
            </text>
            <text
              x={innerX + innerW - 22}
              y={innerY + 111}
              textAnchor="end"
              fill="#38bdf8"
              fontSize={9.5}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {Math.round(telemetry.cpu)}%
            </text>
            <rect
              x={innerX + 22}
              y={innerY + 117}
              width={innerW - 44}
              height={5.5}
              rx={2.75}
              fill="#1e293b"
            />
            <rect
              x={innerX + 22}
              y={innerY + 117}
              width={Math.max(4, ((innerW - 44) * Math.min(100, telemetry.cpu)) / 100)}
              height={5.5}
              rx={2.75}
              fill="#38bdf8"
            />

            <text
              x={innerX + 22}
              y={innerY + 139}
              fill="#cbd5e1"
              fontSize={9.5}
              fontWeight={600}
            >
              内存占用
            </text>
            <text
              x={innerX + innerW - 22}
              y={innerY + 139}
              textAnchor="end"
              fill="#a78bfa"
              fontSize={9.5}
              fontWeight={700}
              fontFamily="ui-monospace, SFMono-Regular, monospace"
            >
              {Math.round(telemetry.mem)}%
            </text>
            <rect
              x={innerX + 22}
              y={innerY + 145}
              width={innerW - 44}
              height={5.5}
              rx={2.75}
              fill="#1e293b"
            />
            <rect
              x={innerX + 22}
              y={innerY + 145}
              width={Math.max(4, ((innerW - 44) * Math.min(100, telemetry.mem)) / 100)}
              height={5.5}
              rx={2.75}
              fill="#a78bfa"
            />

            {/* Windows SMTC 实时正在播放曲目卡片 */}
            <rect
              x={innerX + 13}
              y={innerY + 170}
              width={innerW - 26}
              height={48}
              rx={9}
              fill="rgba(15, 23, 42, 0.76)"
              stroke="rgba(148, 163, 184, 0.2)"
              strokeWidth={0.9}
            />
            <text
              x={innerX + 22}
              y={innerY + 188}
              fill="#e2e8f0"
              fontSize={9.8}
              fontWeight={600}
            >
              {(telemetry.title || "未在播放媒体").slice(0, 14)}
            </text>
            <text
              x={innerX + 22}
              y={innerY + 205}
              fill="#94a3b8"
              fontSize={8.5}
            >
              {(telemetry.artist || (telemetry.playing ? "正在播放" : "SMTC 媒体联动就绪")).slice(
                0,
                16
              )}
            </text>

            {/* 底部同步律动频谱柱 */}
            <g>
              {Array.from({ length: 8 }).map((_, bIdx) => {
                const rawLv = liveBands?.[bIdx] ?? (45 + ((bIdx * 37) % 120));
                const barMaxH = Math.max(18, innerH - 238);
                const barH = Math.max(5, (Math.min(255, rawLv) / 255) * barMaxH);
                const gap = 5;
                const totalW = innerW - 32;
                const barW = (totalW - gap * 7) / 8;
                const bx = innerX + 16 + bIdx * (barW + gap);
                const by = innerY + innerH - 16 - barH;
                const c = edgeColors[bIdx % edgeColors.length] ?? primaryRgb;
                return (
                  <rect
                    key={bIdx}
                    x={bx}
                    y={by}
                    width={barW}
                    height={barH}
                    rx={2.5}
                    fill={rgbCss(c, 0.88)}
                  />
                );
              })}
            </g>
          </g>
        </g>
      ) : (
        /* ==================== 形态 B：74HC165D 21 键热更换机械轴座模块 ==================== */
        <g>
          {MATRIX_21_KEYS.map((mk) => {
            const cols = 4;
            const rows = 6;
            const cellW = innerW / cols;
            const cellH = innerH / rows;
            const kw = (mk.w ?? 1) * cellW;
            const kh = (mk.h ?? 1) * cellH;
            const gap = 4.0;

            const ox = innerX + mk.col * cellW + gap / 2;
            const oy = innerY + mk.row * cellH + gap / 2;
            const ow = kw - gap;
            const oh = kh - gap;

            const isDown = ((pressedMask >>> mk.index) & 1) !== 0;
            const rowRgb = edgeColors[mk.row % edgeColors.length] ?? primaryRgb;
            const rowIntensity = Math.max(rowRgb[0], rowRgb[1], rowRgb[2]) / 255;

            return (
              <g key={mk.index}>
                {/* 轴下导光底光 */}
                <rect
                  x={ox - 1}
                  y={oy - 1}
                  width={ow + 2}
                  height={oh + 2}
                  rx={7}
                  fill={
                    isDown
                      ? "rgba(56, 189, 248, 0.92)"
                      : rowIntensity > 0.01
                        ? rgbCss(rowRgb, 0.24 + rowIntensity * 0.56)
                        : "#0c1220"
                  }
                />
                {/* 键帽底座 */}
                <rect
                  x={ox}
                  y={oy}
                  width={ow}
                  height={oh}
                  rx={6.5}
                  fill={mk.accent ? "#17253b" : "#151e2f"}
                  stroke={
                    isDown
                      ? "#7dd3fc"
                      : rowIntensity > 0.02
                        ? rgbCss(rowRgb, 0.55 + rowIntensity * 0.42)
                        : "#243146"
                  }
                  strokeWidth={isDown ? 1.8 : 1.1}
                />
                {/* 键帽内顶面 */}
                <rect
                  x={ox + 3.5}
                  y={oy + 3.2}
                  width={Math.max(8, ow - 7)}
                  height={Math.max(8, oh - 7)}
                  rx={4.5}
                  fill={isDown ? "#0ea5e9" : mk.accent ? "#1e3250" : "#1e293e"}
                />
                <text
                  x={ox + ow / 2}
                  y={oy + oh / 2 + 0.5}
                  textAnchor="middle"
                  dominantBaseline="middle"
                  fill={
                    isDown
                      ? "#ffffff"
                      : rowIntensity > 0.14
                        ? rgbCss(rowRgb, 0.98)
                        : "#cbd5e1"
                  }
                  fontSize={mk.label.length >= 4 ? 9.4 : 11.2}
                  fontWeight={600}
                >
                  {mk.label}
                </text>
              </g>
            );
          })}
        </g>
      )}
    </g>
  );
}
