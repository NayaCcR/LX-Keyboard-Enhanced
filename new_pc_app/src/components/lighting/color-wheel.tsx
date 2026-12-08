import React, { useCallback, useEffect, useRef } from "react";
import { cn } from "@nayaccr/utils";
import { hexToHueSat, hsvToHex, hsvToRgb } from "@/lib/tauri";

export const LIGHTING_COLOR_SWATCHES: ReadonlyArray<{ label: string; hex: string }> = [
  { label: "琥珀橙", hex: "#FF8E08" },
  { label: "薄荷绿", hex: "#08FF7C" },
  { label: "冰川蓝", hex: "#0882FF" },
  { label: "霓虹紫", hex: "#9908FF" },
  { label: "樱桃粉", hex: "#FF087C" },
  { label: "纯净白", hex: "#FFFFFF" },
];

export interface HsvColorWheelProps {
  hue: number; // 0..255
  saturation: number; // 0..255
  disabled?: boolean;
  onChange: (next: { hue: number; saturation: number }) => void;
}

const WHEEL_SIZE = 188;
const WHEEL_RADIUS = WHEEL_SIZE / 2 - 6;

export function HsvColorWheel({ hue, saturation, disabled = false, onChange }: HsvColorWheelProps) {
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const draggingRef = useRef(false);

  // 仅在首次挂载时绘制一次静态 HSV 色盘位图，后续拖拽仅移动 CSS 游标，零重绘开销
  useEffect(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext("2d");
    if (!ctx) return;

    const image = ctx.createImageData(WHEEL_SIZE, WHEEL_SIZE);
    const center = WHEEL_SIZE / 2;

    for (let y = 0; y < WHEEL_SIZE; y += 1) {
      for (let x = 0; x < WHEEL_SIZE; x += 1) {
        const dx = x - center;
        const dy = y - center;
        const dist = Math.sqrt(dx * dx + dy * dy);
        const offset = (y * WHEEL_SIZE + x) * 4;
        if (dist > WHEEL_RADIUS + 1) {
          image.data[offset + 3] = 0;
          continue;
        }
        let angle = Math.atan2(dy, dx) / (Math.PI * 2);
        if (angle < 0) angle += 1;
        const sat = Math.min(1, dist / WHEEL_RADIUS);
        const [r, g, b] = hsvToRgb(Math.round(angle * 255), Math.round(sat * 255), 255);
        // 边缘 1px 抗锯齿
        const alpha = dist > WHEEL_RADIUS ? Math.round((WHEEL_RADIUS + 1 - dist) * 255) : 255;
        image.data[offset] = r;
        image.data[offset + 1] = g;
        image.data[offset + 2] = b;
        image.data[offset + 3] = alpha;
      }
    }

    ctx.putImageData(image, 0, 0);
  }, []);

  const pickFromClientPoint = useCallback(
    (clientX: number, clientY: number) => {
      if (disabled) return;
      const canvas = canvasRef.current;
      if (!canvas) return;
      const rect = canvas.getBoundingClientRect();
      const cx = rect.left + rect.width / 2;
      const cy = rect.top + rect.height / 2;
      const scaleR = (rect.width / WHEEL_SIZE) * WHEEL_RADIUS;
      const dx = clientX - cx;
      const dy = clientY - cy;
      const dist = Math.sqrt(dx * dx + dy * dy);
      let angle = Math.atan2(dy, dx) / (Math.PI * 2);
      if (angle < 0) angle += 1;
      const satRatio = Math.max(0, Math.min(1, dist / Math.max(1, scaleR)));
      onChange({
        hue: Math.round(angle * 255),
        saturation: Math.round(satRatio * 255),
      });
    },
    [disabled, onChange]
  );

  const angleRad = (hue / 255) * Math.PI * 2;
  const distPx = (saturation / 255) * WHEEL_RADIUS;
  const thumbX = WHEEL_SIZE / 2 + Math.cos(angleRad) * distPx;
  const thumbY = WHEEL_SIZE / 2 + Math.sin(angleRad) * distPx;
  const currentHex = hsvToHex(hue, saturation, 255);

  return (
    <div className="flex flex-col gap-4 sm:flex-row sm:items-center">
      <div
        className={cn(
          "relative mx-auto shrink-0 select-none sm:mx-0",
          disabled && "pointer-events-none opacity-45"
        )}
        style={{ width: WHEEL_SIZE, height: WHEEL_SIZE }}
      >
        <canvas
          ref={canvasRef}
          width={WHEEL_SIZE}
          height={WHEEL_SIZE}
          className="cursor-crosshair rounded-full shadow-inner ring-1 ring-border/80"
          onPointerDown={(event) => {
            if (disabled) return;
            draggingRef.current = true;
            event.currentTarget.setPointerCapture(event.pointerId);
            pickFromClientPoint(event.clientX, event.clientY);
          }}
          onPointerMove={(event) => {
            if (!draggingRef.current) return;
            pickFromClientPoint(event.clientX, event.clientY);
          }}
          onPointerUp={(event) => {
            draggingRef.current = false;
            if (event.currentTarget.hasPointerCapture(event.pointerId)) {
              event.currentTarget.releasePointerCapture(event.pointerId);
            }
          }}
        />
        <span
          aria-hidden="true"
          className="pointer-events-none absolute h-4 w-4 -translate-x-1/2 -translate-y-1/2 rounded-full border-2 border-white shadow-md ring-1 ring-black/40"
          style={{
            left: thumbX,
            top: thumbY,
            backgroundColor: currentHex,
          }}
        />
      </div>

      <div className="flex flex-1 flex-col gap-3">
        <div className="flex items-center gap-3 rounded-xl border border-border/80 bg-muted/35 px-3 py-2.5">
          <span
            aria-hidden="true"
            className="h-8 w-8 shrink-0 rounded-lg border border-white/25 shadow-sm"
            style={{ backgroundColor: currentHex }}
          />
          <div className="min-w-0 flex-1">
            <div className="font-mono text-sm font-semibold tracking-wide">{currentHex}</div>
            <div className="text-xs text-muted-foreground tabular-nums">
              色相 H={hue} · 饱和度 S={saturation}
            </div>
          </div>
        </div>

        <div className="space-y-1.5">
          <div className="text-xs font-medium text-muted-foreground">快捷预设色板</div>
          <div className="grid grid-cols-3 gap-2">
            {LIGHTING_COLOR_SWATCHES.map((swatch) => {
              const active = currentHex.toUpperCase() === swatch.hex.toUpperCase();
              return (
                <button
                  key={swatch.hex}
                  type="button"
                  disabled={disabled}
                  onClick={() => {
                    const next = hexToHueSat(swatch.hex);
                    if (next) onChange(next);
                  }}
                  className={cn(
                    "flex items-center gap-2 rounded-lg border px-2.5 py-1.5 text-left text-xs transition-colors",
                    active
                      ? "border-primary bg-primary/10 text-foreground font-medium"
                      : "border-border/80 bg-background/60 text-muted-foreground hover:bg-muted/50 hover:text-foreground",
                    disabled && "cursor-not-allowed opacity-45"
                  )}
                >
                  <span
                    aria-hidden="true"
                    className="h-3.5 w-3.5 shrink-0 rounded-full border border-black/15"
                    style={{ backgroundColor: swatch.hex }}
                  />
                  <span className="truncate">{swatch.label}</span>
                </button>
              );
            })}
          </div>
        </div>
      </div>
    </div>
  );
}
