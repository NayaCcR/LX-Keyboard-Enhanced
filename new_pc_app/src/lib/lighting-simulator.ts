/**
 * 键盘 96 颗 WS2812 灯带实时色彩仿真器（与 `keyboard/main/user_controls.c` 及 `battery_led.c` 对齐）。
 * 支持全部 13 种可选灯效、实时电脑音频回环律动/8 段频谱（来自清秋）以及 7 色可定制环形电量条预览。
 */

import { FIRMWARE_KEY_XY } from "@/lib/keyboard-layout";

export const BOARD_LED_COUNT = 96;
const FLOW_BAND = 16;
const SPECTRUM_ANCHORS = [0, 2, 4, 11, 17, 20, 21, 24] as const;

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

export interface LiveMusicFrameInput {
  active: boolean;
  level: number; // 0..255
  bands: ReadonlyArray<number>; // 8 bands 0..255
}

export interface MusicPreviewParams {
  basePct?: number; // 0..40
  radiusHalfKey?: number; // 4..20
  hueShiftDeg?: number; // 0..180
  spectrumDir?: number; // 0 | 1
}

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

/** 将固件低驱动电流的物理电量灯 RGB（如 `0x00,0x29,0x00`）提升到屏幕清晰可见亮度，同时保留 `#000000` 熄灭语义 */
export function boostHardwareLedForScreen([r, g, b]: readonly [number, number, number]): RgbTuple {
  const peak = Math.max(r, g, b);
  if (peak <= 0) return [0, 0, 0];
  if (peak >= 175) return [r, g, b];
  const targetPeak = Math.min(242, Math.round(135 + (peak / 175) * 107));
  const scale = targetPeak / peak;
  return [
    Math.min(255, Math.round(r * scale)),
    Math.min(255, Math.round(g * scale)),
    Math.min(255, Math.round(b * scale)),
  ];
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

interface SimRipple {
  centerIndex: number;
  startMs: number;
  amp: number;
}

// 实时电脑音频节拍触发的涟漪状态池（与 `user_controls.c` 中 `s_ripples[6]` 一致）
let liveBeatAvg = 0;
let liveLastBeatMs = -1000;
let liveRippleSeed = 0x1234567;
const liveRipples1D: SimRipple[] = [];
const liveRipples2D: SimRipple[] = [];

function stepLiveRipples(
  pool: SimRipple[],
  nowMs: number,
  maxCenter: number,
  level: number,
  base: number,
  top: number
): SimRipple[] {
  const lifeMs = 450;
  for (let i = pool.length - 1; i >= 0; i -= 1) {
    const age = nowMs - pool[i].startMs;
    if (age < 0 || age >= lifeMs) {
      pool.splice(i, 1);
    }
  }
  liveBeatAvg = (liveBeatAvg * 7 + level) / 8;
  if (level > 40 && level * 10 > liveBeatAvg * 12 && nowMs - liveLastBeatMs > 80) {
    liveLastBeatMs = nowMs;
    liveRippleSeed = (Math.imul(liveRippleSeed, 1664525) + 1013904223) >>> 0;
    const centerIndex = (liveRippleSeed >>> 8) % maxCenter;
    const amp = ((top - base) * level) / 255;
    pool.push({ centerIndex, startMs: nowMs, amp });
    if (pool.length > 6) pool.shift();
  }
  return pool;
}

function activeDemoRipples(
  nowMs: number,
  maxCenter: number,
  base: number,
  top: number
): SimRipple[] {
  const stepMs = 360;
  const lifeMs = 480;
  const currentStep = Math.floor(nowMs / stepMs);
  const ripples: SimRipple[] = [];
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

function nearestAnchorBand(kx: number, spectrumDir: number): number {
  let band = 0;
  let best = 999;
  for (let k = 0; k < SPECTRUM_ANCHORS.length; k += 1) {
    const d = Math.abs(kx - SPECTRUM_ANCHORS[k]);
    if (d < best) {
      best = d;
      band = k;
    }
  }
  return spectrumDir ? 7 - band : band;
}

export interface RenderedLightingFrame {
  /** 96 颗灯珠的屏幕预览 RGB（0..255） */
  pixels: RgbTuple[];
  /** 当前模式是否使用了合成音频演示信号 */
  usesSyntheticAudio: boolean;
  /** 当前模式是否正在由真实电脑系统音频驱动 */
  usesLiveAudio: boolean;
}

export function renderLightingFrame(
  draft: LightingPreviewDraft,
  nowMs: number,
  options?: {
    batteryPercent?: number | null;
    batteryCharging?: boolean;
    batteryPalette?: ReadonlyArray<RgbTuple> | null;
    activeInput?: number;
    /** hardware: 84/95 随灯效 + 85..94 环形电量；effect: 整圈 84..95 均预览主灯效 */
    ringOverlayMode?: RingOverlayMode;
    liveMusic?: LiveMusicFrameInput | null;
    musicParams?: MusicPreviewParams;
  }
): RenderedLightingFrame {
  const pixels: RgbTuple[] = Array.from({ length: BOARD_LED_COUNT }, () => [0, 0, 0]);
  const speed = Math.max(1, Math.min(100, draft.speed));
  const periodMs = Math.max(500, 6000 - speed * 50);
  const phase = nowMs % periodMs;

  const peakV = Math.max(0, Math.min(255, draft.value));
  const mode = draft.mode;
  const isPcMusicMode = [9, 10, 11, 12, 13, 14].includes(mode);
  const liveActive = Boolean(options?.liveMusic?.active && isPcMusicMode);
  const usesSyntheticAudio = (mode === 2 || isPcMusicMode) && !liveActive;
  const usesLiveAudio = liveActive;

  const basePct = Math.max(0, Math.min(40, options?.musicParams?.basePct ?? 12));
  const radiusHalfKey = Math.max(4, Math.min(20, options?.musicParams?.radiusHalfKey ?? 10));
  const hueShiftDeg = Math.max(0, Math.min(180, options?.musicParams?.hueShiftDeg ?? 30));
  const spectrumDir = options?.musicParams?.spectrumDir ? 1 : 0;
  const currentAudioLevel = liveActive
    ? Math.max(0, Math.min(255, options?.liveMusic?.level ?? 0))
    : syntheticAudioLevel(nowMs);

  // 1. 先在全部 0..95 灯珠上计算基础灯效（与固件 `user_controls.c` 一致）
  if (mode === 5 || peakV === 0) {
    // 关闭装饰灯或亮度为 0
  } else if (mode === 0 || mode === 1 || mode === 2 || mode === 3 || mode === 4 || mode === 9) {
    let v = peakV;
    let h = draft.hue;
    if (mode === 1) {
      const half = periodMs / 2;
      const factor = phase < half ? phase : periodMs - phase;
      v = Math.round((v * factor) / half);
    } else if (mode === 2) {
      v = Math.round((v * syntheticAudioLevel(nowMs)) / 255);
    } else if (mode === 9) {
      v = Math.round((v * currentAudioLevel) / 255);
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
    const base = Math.round((peakV * basePct) / 100);
    const ripples = liveActive
      ? stepLiveRipples(liveRipples1D, nowMs, BOARD_LED_COUNT, currentAudioLevel, base, peakV)
      : activeDemoRipples(nowMs, BOARD_LED_COUNT, base, peakV);
    const shift = ((nowMs % periodMs) * 360) / periodMs;
    const lifeMs = liveActive ? 450 : 480;
    const rippleWidth = 12;
    const shiftedHue =
      Math.floor(((((draft.hue * 360) / 256 + hueShiftDeg) % 360) * 256) / 360) & 255;

    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      let val = base;
      let added = 0;
      for (const r of ripples) {
        const age = nowMs - r.startMs;
        if (age < 0 || age >= lifeMs) continue;
        const dist = Math.abs(i - r.centerIndex);
        if (dist >= rippleWidth) continue;
        const fall = rippleWidth - dist;
        const add =
          ((r.amp * fall * fall) / (rippleWidth * rippleWidth)) * ((lifeMs - age) / lifeMs);
        val += add;
        added += add;
      }
      val = Math.min(peakV, Math.round(val));
      if (rainbow) {
        pixels[i] = hueColor(baseHueDeg(draft.hue, i) + shift + hueShiftDeg, val);
      } else {
        pixels[i] = firmwareHsvToRgb(
          added > peakV * 0.125 ? shiftedHue : draft.hue,
          draft.saturation,
          val
        );
      }
    }
  } else if (mode === 12) {
    // 区域涟漪：0..79 按 2D 距离扩散，80..95 保持底色（与 `user_controls.c` 一致）
    const base = Math.round((peakV * basePct) / 100);
    const ripples = liveActive
      ? stepLiveRipples(liveRipples2D, nowMs, 80, currentAudioLevel, base, peakV)
      : activeDemoRipples(nowMs, 80, base, peakV);
    const r2 = radiusHalfKey * radiusHalfKey;
    const lifeMs = liveActive ? 450 : 480;
    const shiftedHue =
      Math.floor(((((draft.hue * 360) / 256 + hueShiftDeg) % 360) * 256) / 360) & 255;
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
        const age = nowMs - r.startMs;
        if (age < 0 || age >= lifeMs) continue;
        const [cx, cy] = FIRMWARE_KEY_XY[r.centerIndex] ?? [0, 0];
        const dx = kx - cx;
        const dy = ky - cy;
        const d2 = dx * dx + dy * dy;
        if (d2 >= r2) continue;
        const add = ((r.amp * (r2 - d2)) / r2) * ((lifeMs - age) / lifeMs);
        val += add;
        added += add;
      }
      val = Math.min(peakV, Math.round(val));
      pixels[i] = firmwareHsvToRgb(
        added > peakV * 0.125 ? shiftedHue : draft.hue,
        draft.saturation,
        val
      );
    }
  } else if (mode === 13 || mode === 14) {
    // 8 段物理锚点频谱：mode 13 渐进，mode 14 翻转（与 `user_controls.c` 一致）
    const flip = mode === 14;
    const base = flip ? Math.round((peakV * basePct) / 100) : 0;
    const shiftedHue =
      Math.floor(((((draft.hue * 360) / 256 + hueShiftDeg) % 360) * 256) / 360) & 255;
    const ringBaseRgb = firmwareHsvToRgb(draft.hue, draft.saturation, base);

    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      if (i >= 80) {
        pixels[i] = ringBaseRgb;
        continue;
      }
      const [kx, ky] = FIRMWARE_KEY_XY[i] ?? [0, 0];
      const band = nearestAnchorBand(kx, spectrumDir);
      const level = liveActive
        ? Math.max(0, Math.min(255, options?.liveMusic?.bands[band] ?? 0))
        : syntheticSpectrumBand(band, nowMs);
      const rows = Math.floor((level * 11) / 255);
      const lit = ky >= 11 - rows && rows > 0;
      let hue = draft.hue;
      let val = base;
      if (flip) {
        if (lit && level > 64) hue = shiftedHue;
        val = base + (lit ? Math.round((level * (peakV - base)) / 255) : 0);
      } else {
        if (lit) hue = shiftedHue;
        val = lit ? Math.round((level * peakV) / 255) : 0;
      }
      pixels[i] = firmwareHsvToRgb(hue, draft.saturation, Math.min(peakV, val));
    }
  } else if (mode >= 15 && mode <= 18) {
    // 交互式打字特效演示（15 余晖 / 16 2D 涟漪 / 17 十字激光 / 18 糖果霓虹）
    const lifeMs = Math.max(260, 1400 - speed * 11);
    const stepMs = 240;
    const baseV = Math.round(peakV / (mode === 15 || mode === 18 ? 6 : 7));
    const accentH = (draft.hue + 72) & 255;
    const demoKeys = [52, 51, 50, 49, 46, 45, 44, 30, 31, 35, 36, 70, 58, 60];
    const curStep = Math.floor(nowMs / stepMs);
    const waves: Array<{ led: number; x: number; y: number; hue: number; age: number }> = [];
    for (let s = curStep - 5; s <= curStep; s += 1) {
      const age = nowMs - s * stepMs;
      if (age < 0 || age >= lifeMs) continue;
      const led = demoKeys[((s % demoKeys.length) + demoKeys.length) % demoKeys.length];
      const [wx, wy] = FIRMWARE_KEY_XY[led] ?? [10, 4];
      waves.push({ led, x: wx, y: wy, hue: (s * 47 + 24) & 255, age });
    }
    const ringBaseRgb = firmwareHsvToRgb(draft.hue, draft.saturation, baseV);
    for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
      if (i >= 80) {
        pixels[i] = ringBaseRgb;
        continue;
      }
      const [kx, ky] = FIRMWARE_KEY_XY[i] ?? [0, 0];
      let val = baseV;
      let hue = draft.hue;
      let sat = draft.saturation;
      if (mode === 15 || mode === 18) {
        for (const w of waves) {
          if (w.led !== i) continue;
          const rem = (lifeMs - w.age) / lifeMs;
          const add = (peakV - baseV) * rem * rem;
          if (baseV + add > val) {
            val = baseV + add;
            hue = mode === 18 ? w.hue : rem > 0.5 ? accentH : draft.hue;
            sat = mode === 18 ? 255 : draft.saturation;
          }
        }
      } else if (mode === 16) {
        let bestAdd = 0;
        let bestH = accentH;
        for (const w of waves) {
          const adx = Math.abs(kx - w.x);
          const ady = Math.abs(ky - w.y);
          const dist10 = adx > ady ? adx * 10 + ady * 4 : ady * 10 + adx * 4;
          const front10 = (w.age * 220) / lifeMs;
          const diff10 = Math.abs(dist10 - front10);
          if (diff10 < 36) {
            const env = (lifeMs - w.age) / lifeMs;
            const add = ((peakV - baseV) * (36 - diff10) * env) / 36;
            val += add;
            if (add > bestAdd) {
              bestAdd = add;
              bestH = (w.hue + Math.floor(front10 / 4)) & 255;
            }
          }
        }
        if (bestAdd > 10) {
          hue = bestH;
          sat = 255;
        }
      } else if (mode === 17) {
        let bestAdd = 0;
        let bestH = accentH;
        for (const w of waves) {
          const adx = Math.abs(kx - w.x);
          const ady = Math.abs(ky - w.y);
          const dist = ady <= 1 ? adx : adx <= 1 ? ady * 2 : -1;
          if (dist < 0) continue;
          const front = (w.age * 28) / lifeMs;
          const diff = Math.abs(dist - front);
          if (diff <= 4) {
            const env = (lifeMs - w.age) / lifeMs;
            const add = ((peakV - baseV) * (5 - diff) * env) / 5;
            val += add;
            if (add > bestAdd) {
              bestAdd = add;
              bestH = w.hue;
            }
          }
        }
        if (bestAdd > 10) {
          hue = bestH;
          sat = 255;
        }
      }
      pixels[i] = firmwareHsvToRgb(hue, sat, Math.min(peakV, Math.round(val)));
    }
  }

  // 2. 状态指示灯叠层 80..82（CAPS / NUM / LINK）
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

  // 3. 环形电量条叠层 85..94（支持 7 色调色板与 <=10% 非充电全灭保护）
  if ((options?.ringOverlayMode ?? "hardware") === "hardware") {
    const pct = options?.batteryPercent ?? 80;
    const charging = Boolean(options?.batteryCharging);
    if (pct <= 10 && !charging) {
      for (let i = 0; i < BOARD_LED_COUNT; i += 1) {
        pixels[i] = [0, 0, 0];
      }
      return { pixels, usesSyntheticAudio, usesLiveAudio };
    }

    const pal = options?.batteryPalette;
    if (pal && pal.length >= 7) {
      if (charging) {
        const chgRgb = boostHardwareLedForScreen(pal[6]);
        for (let step = 0; step < 10; step += 1) {
          pixels[94 - step] = chgRgb;
        }
      } else {
        const band = pct >= 80 ? 0 : pct >= 60 ? 1 : pct >= 40 ? 2 : pct >= 20 ? 3 : 4;
        const activeRgb = boostHardwareLedForScreen(pal[band]);
        const emptyRgb = boostHardwareLedForScreen(pal[5]);
        for (let step = 0; step < 10; step += 1) {
          const threshold = 100 - step * 10;
          pixels[94 - step] = pct >= threshold ? activeRgb : emptyRgb;
        }
      }
    } else {
      const litBars = pct <= 10 ? 0 : Math.min(10, Math.floor((pct + 5) / 10));
      let barColor: RgbTuple = [34, 197, 94];
      if (pct <= 20) barColor = [239, 68, 68];
      else if (pct <= 50) barColor = [59, 130, 246];
      else if (pct <= 80) barColor = [234, 179, 8];
      for (let step = 0; step < 10; step += 1) {
        pixels[94 - step] = step < litBars ? barColor : [0, 0, 0];
      }
    }
  }

  return { pixels, usesSyntheticAudio, usesLiveAudio };
}
