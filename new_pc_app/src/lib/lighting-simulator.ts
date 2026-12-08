/**
 * 键盘 96 颗 WS2812 灯带实时色彩仿真器（与 `keyboard/main/user_controls.c` 算法对齐）。
 * 支持全部 13 种可选灯效（0, 1, 2, 6, 7, 8, 9, 10, 11, 12, 13, 14, 5）以及 84..95 环形灯带的实时预览。
 */

import { FIRMWARE_KEY_XY } from "@/lib/keyboard-layout";

export const BOARD_LED_COUNT = 96;
const FLOW_BAND = 16;

export type RingOverlayMode = "hardware" | "effect";

export interface LightingPreviewDraft {
  mode: number;
  hue: number; // 0..255
  saturation: number; // 0..255
  value: number; // 0..255
  speed: number; // 1..100
  lowVoltageProtection: boolean;
}

export type RgbTuple = [number, number, number];

/** 与固件 `user_controls.c` 中 `rgb(h, s, v)` 完全一致的整数色域映射 */
export function firmwareHsvToRgb(hInput: number, sInput: number, vInput: number): RgbTuple {
  const h = hInput & 255;
  const s = Math.max(0, Math.min(255, Math.round(sInput)));
  const v = Math.max(0, Math.min(255, Math.round(vInput)));
  const sector = Math.floor((h * 6) / 256) % 6;
  const f = (h * 6) % 256;
  const a = Math.floor((v * (255 - s)) / 255);
  const b = Math.floor((v * (255 - Math.floor((s * f) / 255))) / 255);
  const c = Math.floor((v * (255 - Math.floor((s * (255 - f)) / 255))) / 255);
  switch (sector) {
    case 0:
      return [v, c, a];
    case 1:
      return [b, v, a];
    case 2:
      return [a, v, c];
    case 3:
      return [a, b, v];
    case 4:
      return [c, a, v];
    default:
      return [v, a, b];
  }
}

function hueColor(hueDeg: number, value: number): RgbTuple {
  const hByte = Math.floor(((((hueDeg % 360) + 360) % 360) * 256) / 360) & 255;
  return firmwareHsvToRgb(hByte, 255, value);
}

function baseHueDeg(prefHue: number, index: number): number {
  return (Math.floor((prefHue * 360) / 256) + Math.floor((index * 360) / BOARD_LED_COUNT)) % 360;
}

/** 生成用于预览律动 / 涟漪 / 频谱模式的平滑演示音频包络（0..255） */
function syntheticAudioLevel(nowMs: number): number {
  const beatPhase = (nowMs % 680) / 680;
  const kick = Math.pow(Math.max(0, 1 - beatPhase * 2.4), 2.1);
  const swell = 0.45 + 0.35 * Math.sin(nowMs / 420) + 0.2 * Math.sin(nowMs / 190);
  return Math.round(Math.min(255, Math.max(24, (kick * 0.68 + swell * 0.42) * 245)));
}

/** 生成用于预览 8 段频谱（模式 13 / 14）的演示频段电平 */
function syntheticSpectrumBand(band: number, nowMs: number): number {
  const t = nowMs / 1000;
  const w1 = Math.sin(t * (3.1 + band * 0.47) + band * 0.85);
  const w2 = Math.cos(t * (5.4 - band * 0.28) + band * 1.4);
  const beat = Math.pow(Math.max(0, Math.sin(t * Math.PI * 2.1 - band * 0.22)), 2);
  const raw = 0.34 + 0.28 * ((w1 + 1) / 2) + 0.18 * ((w2 + 1) / 2) + 0.35 * beat;
  return Math.round(Math.max(28, Math.min(248, raw * 230)));
}

interface DemoRipple {
  centerIndex: number;
  startMs: number;
  amp: number;
}

function activeDemoRipples(nowMs: number, maxCenter: number, base: number, top: number): DemoRipple[] {
  const stepMs = 360;
  const lifeMs = 520;
  const currentStep = Math.floor(nowMs / stepMs);
  const ripples: DemoRipple[] = [];
  for (let s = currentStep - 2; s <= currentStep; s += 1) {
    const startMs = s * stepMs;
    const age = nowMs - startMs;
    if (age < 0 || age >= lifeMs) continue;
    const hash = Math.imul(s ^ 0x9e3779b9, 1664525) + 1013904223;
    const centerIndex = Math.abs(hash >>> 8) % maxCenter;
    const level = 185 + (Math.abs(hash >>> 16) % 70);
    const amp = ((top - base) * level) / 255;
    ripples.push({ centerIndex, startMs, amp });
  }
  return ripples;
}

export interface RenderedLightingFrame {
  /** 96 颗灯珠的屏幕预览 RGB（0..255） */
  pixels: RgbTuple[];
  /** 当前模式是否使用了合成音频演示信号 */
  usesSyntheticAudio: boolean;
}

export function renderLightingFrame(
  draft: LightingPreviewDraft,
  nowMs: number,
  options?: {
    batteryPercent?: number | null;
    activeInput?: number;
    /** hardware: 84/95 随灯效 + 85..94 环形电量；effect: 整圈 84..95 均预览主灯效 */
    ringOverlayMode?: RingOverlayMode;
  }
): RenderedLightingFrame {
  const pixels: RgbTuple[] = Array.from({ length: BOARD_LED_COUNT }, () => [0, 0, 0]);
  const speed = Math.max(1, Math.min(100, draft.speed));
  const periodMs = Math.max(500, 6000 - speed * 50);
  const phase = nowMs % periodMs;

  const peakV = Math.max(0, Math.min(255, draft.value));
  const mode = draft.mode;
  const usesSyntheticAudio = [2, 9, 10, 11, 12, 13, 14].includes(mode);

  // 1. 与固件 `user_controls.c` 一致：先在全部 0..95 灯珠上计算基础灯效（使北侧 84/95 及全环灯效自然连续）
  if (mode === 5 || peakV === 0) {
    // 关闭装饰灯或亮度为 0
  } else if (mode === 0 || mode === 1 || mode === 2 || mode === 3 || mode === 4 || mode === 9) {
    let v = peakV;
    let h = draft.hue;
    if (mode === 1) {
      const half = periodMs / 2;
      const factor = phase < half ? phase : periodMs - phase;
      v = Math.round((v * factor) / half);
    } else if (mode === 2 || mode === 9) {
      v = Math.round((v * syntheticAudioLevel(nowMs)) / 255);
    } else if (mode === 3) {
      if (phase >= periodMs / 2) v = 0;
    } else if (mode === 4) {
      h = Math.round(draft.hue + (phase * 256) / periodMs) & 255;
    }
    const rgb = firmwareHsvToRgb(h, draft.saturation, v);
    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      pixels[i] = rgb;
    }
  } else if (mode === 6 || mode === 7) {
    const effPeriod = mode === 7 ? periodMs * 6 : periodMs;
    const shift = ((nowMs % effPeriod) * 360) / effPeriod;
    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      pixels[i] = hueColor(baseHueDeg(draft.hue, i) + shift, peakV);
    }
  } else if (mode === 8) {
    const step = Math.floor(nowMs / periodMs);
    const front = ((nowMs % periodMs) * BOARD_LED_COUNT) / periodMs;
    const baseAdd = (step * 15) % 360;
    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      let t = front > i ? front - i : 0;
      if (t > FLOW_BAND) t = FLOW_BAND;
      pixels[i] = hueColor(baseHueDeg(draft.hue, i) + baseAdd + (t * 15) / FLOW_BAND, peakV);
    }
  } else if (mode === 10 || mode === 11) {
    const rainbow = mode === 11;
    const base = Math.round(peakV * 0.28);
    const ripples = activeDemoRipples(nowMs, BOARD_LED_COUNT, base, peakV);
    const shift = ((nowMs % periodMs) * 360) / periodMs;
    const lifeMs = 520;
    const rippleWidth = 12;

    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      let val = base;
      for (const r of ripples) {
        const age = nowMs - r.startMs;
        const dist = Math.abs(i - r.centerIndex);
        if (dist >= rippleWidth) continue;
        const fall = rippleWidth - dist;
        const add =
          ((r.amp * fall * fall) / (rippleWidth * rippleWidth)) * ((lifeMs - age) / lifeMs);
        val += add;
      }
      val = Math.min(peakV, Math.round(val));
      if (rainbow) {
        pixels[i] = hueColor(baseHueDeg(draft.hue, i) + shift, val);
      } else {
        pixels[i] = firmwareHsvToRgb(draft.hue, draft.saturation, val);
      }
    }
  } else if (mode === 12) {
    // 区域涟漪：0..79 按 2D 距离扩散，80..95 保持底色（与 `user_controls.c:201` 一致）
    const base = Math.round(peakV * 0.26);
    const ripples = activeDemoRipples(nowMs, 80, base, peakV);
    const radius = 8;
    const r2 = radius * radius;
    const lifeMs = 520;
    const shiftedHue = Math.floor(((((draft.hue * 360) / 256 + 38) % 360) * 256) / 360) & 255;
    const ringBaseRgb = firmwareHsvToRgb(draft.hue, draft.saturation, base);

    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      if (i >= 80) {
        pixels[i] = ringBaseRgb;
        continue;
      }
      const [kx, ky] = FIRMWARE_KEY_XY[i] ?? [0, 0];
      let val = base;
      let added = 0;
      for (const r of ripples) {
        const [cx, cy] = FIRMWARE_KEY_XY[r.centerIndex] ?? [0, 0];
        const dx = kx - cx;
        const dy = ky - cy;
        const d2 = dx * dx + dy * dy;
        if (d2 >= r2) continue;
        const age = nowMs - r.startMs;
        const add = ((r.amp * (r2 - d2)) / r2) * ((lifeMs - age) / lifeMs);
        val += add;
        added += add;
      }
      val = Math.min(peakV, Math.round(val));
      pixels[i] = firmwareHsvToRgb(
        added > peakV * 0.14 ? shiftedHue : draft.hue,
        draft.saturation,
        val
      );
    }
  } else if (mode === 13 || mode === 14) {
    // 8 段频谱：mode 13 渐进，mode 14 翻转（80..95 保持 base）
    const flip = mode === 14;
    const base = flip ? Math.round(peakV * 0.28) : 0;
    const shiftedHue = Math.floor(((((draft.hue * 360) / 256 + 180) % 360) * 256) / 360) & 255;
    const ringBaseRgb = firmwareHsvToRgb(draft.hue, draft.saturation, base);

    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      if (i >= 80) {
        pixels[i] = ringBaseRgb;
        continue;
      }
      const [kx, ky] = FIRMWARE_KEY_XY[i] ?? [0, 0];
      const band = Math.min(7, Math.floor((kx * 8) / 30));
      const level = syntheticSpectrumBand(band, nowMs);
      const rows = Math.floor((level * 11) / 255);
      const lit = ky >= 11 - rows && rows > 0;
      let hue = draft.hue;
      let val = base;
      if (flip) {
        if (lit && level > 64) hue = shiftedHue;
        val = base + (lit ? Math.round((level * (peakV - base)) / 255) : 0);
      } else {
        val = lit ? Math.round((level * peakV) / 255) : 0;
      }
      pixels[i] = firmwareHsvToRgb(hue, draft.saturation, Math.min(peakV, val));
    }
  }

  // 2. 状态指示灯叠层 80..82（CAPS / NUM / LINK，与 `status_led.c` 一致）
  pixels[80] = [210, 228, 248];
  pixels[81] = [210, 228, 248];
  const linkColors: Record<number, RgbTuple> = {
    0: [192, 92, 232], // USB 紫 (`COMM_LED_USB`)
    1: [59, 130, 246], // BLE 蓝 (`COMM_LED_BLE`)
    2: [215, 234, 46], // Wi-Fi 黄绿 (`COMM_LED_WIFI`)
    3: [34, 197, 94], // ESP-NOW 绿 (`COMM_LED_ESPNOW`)
    4: [45, 212, 191], // SLE 青 (`COMM_LED_SLE`)
  };
  pixels[82] = linkColors[options?.activeInput ?? 0] ?? [192, 92, 232];

  // 3. 环形电量条叠层 85..94（当 ringOverlayMode !== "effect" 时按固件 `battery_led.c` 覆盖 85..94，保留 84/95 灯效）
  if ((options?.ringOverlayMode ?? "hardware") === "hardware") {
    const pct = options?.batteryPercent ?? 80;
    const litBars = pct <= 10 ? 0 : Math.min(10, Math.floor((pct + 5) / 10));
    let barColor: RgbTuple = [34, 197, 94]; // >80 绿
    if (pct <= 20) barColor = [239, 68, 68]; // 11..20 红
    else if (pct <= 50) barColor = [59, 130, 246]; // 21..50 蓝
    else if (pct <= 80) barColor = [234, 179, 8]; // 51..80 黄

    for (let step = 0; step < 10; step += 1) {
      const ledIdx = 94 - step;
      pixels[ledIdx] = step < litBars ? barColor : [0, 0, 0];
    }
  }

  return { pixels, usesSyntheticAudio };
}
