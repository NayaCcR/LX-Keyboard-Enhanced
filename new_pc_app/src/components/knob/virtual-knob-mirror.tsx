import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Badge, Button, Input, SegmentedControl, type SegmentedOption } from "@nayaccr/ui";
import {
  BellRing,
  CheckCircle2,
  Clock,
  Cpu,
  Disc3,
  Gauge,
  Moon,
  Pause,
  Play,
  Radio,
  RotateCcw,
  RotateCw,
  SlidersHorizontal,
  Sparkles,
  Sun,
  Timer,
  Volume2,
  VolumeX,
  Wifi,
  Zap,
} from "lucide-react";
import type {
  KnobActionInput,
  KnobConfig,
  KnobNotifyCardState,
  KnobStateSnapshot,
} from "@/lib/tauri";

export interface VirtualKnobMirrorProps {
  snapshot: KnobStateSnapshot | null;
  draft: KnobConfig | null;
  liveProfileShortLabel: string;
  liveStepDeg: number;
  simHoldDown: boolean;
  onToggleSimHoldDown: () => void;
  onRunAction: (action: KnobActionInput, playSound?: boolean) => Promise<void>;
  onPlayTick: (accent?: boolean) => void;
  onLiveAngleDrag?: (angleDeg: number, release: boolean) => void;
  onDraggingChange?: (dragging: boolean) => void;
}

type MirrorMode = "simulator" | "hardware";

interface MenuMeta {
  id: number;
  label: string;
  en: string;
  accent: string;
  targetScreen: number;
}

const MAIN_MENU_ITEMS: ReadonlyArray<MenuMeta> = [
  { id: 0, label: "连接通道", en: "CONNECT", accent: "#38bdf8", targetScreen: 1 },
  { id: 1, label: "键盘灯效", en: "RGB LED", accent: "#c084fc", targetScreen: 2 },
  { id: 2, label: "语音音频", en: "AUDIO", accent: "#fb7185", targetScreen: 4 },
  { id: 3, label: "待机表盘", en: "STANDBY", accent: "#60a5fa", targetScreen: 5 },
  { id: 4, label: "自定义键", en: "CUSTOM", accent: "#34d399", targetScreen: 13 },
  { id: 5, label: "蓝牙拨盘", en: "DIAL", accent: "#818cf8", targetScreen: 14 },
  { id: 6, label: "版本信息", en: "ABOUT", accent: "#94a3b8", targetScreen: 10 },
  { id: 7, label: "按压校准", en: "STRAIN", accent: "#fbbf24", targetScreen: 9 },
  { id: 8, label: "番茄专注", en: "POMODORO", accent: "#f97316", targetScreen: 11 },
  { id: 9, label: "网络时钟", en: "CLOCK", accent: "#22d3ee", targetScreen: 12 },
];

const CONNECTION_ITEMS: ReadonlyArray<{
  idx: number;
  label: string;
  sub: string;
  accent: string;
}> = [
  { idx: 0, label: "USB", sub: "有线 1000Hz HID", accent: "#38bdf8" },
  { idx: 1, label: "BLE #1", sub: "蓝牙 KVM 槽位 1", accent: "#60a5fa" },
  { idx: 2, label: "BLE #2", sub: "蓝牙 KVM 槽位 2", accent: "#818cf8" },
  { idx: 3, label: "BLE #3", sub: "蓝牙 KVM 槽位 3", accent: "#a78bfa" },
  { idx: 4, label: "Wi-Fi", sub: "UDP 局域网接收器", accent: "#34d399" },
  { idx: 5, label: "ESP-NOW", sub: "2.4G 超低延迟直连", accent: "#fbbf24" },
  { idx: 6, label: "SLE", sub: "星闪外置模组通道", accent: "#f472b6" },
];

const LED_ITEMS: ReadonlyArray<{
  idx: number;
  modeId: number;
  label: string;
  sub: string;
  accent: string;
}> = [
  { idx: 0, modeId: 0, label: "常亮 / HSV", sub: "按下进入色环微调", accent: "#38bdf8" },
  { idx: 1, modeId: 1, label: "柔和呼吸", sub: "Mode 1 · 全键呼吸", accent: "#60a5fa" },
  { idx: 2, modeId: 2, label: "音乐律动", sub: "Mode 2 · 节奏律动", accent: "#a78bfa" },
  { idx: 3, modeId: 15, label: "按键余晖", sub: "Mode 15 · 交互打字", accent: "#34d399" },
  { idx: 4, modeId: 16, label: "2D 涟漪", sub: "Mode 16 · 波纹扩散", accent: "#22d3ee" },
  { idx: 5, modeId: 17, label: "十字激光", sub: "Mode 17 · 行列扫描", accent: "#fb7185" },
  { idx: 6, modeId: 18, label: "糖果霓虹", sub: "Mode 18 · 随机幻彩", accent: "#f472b6" },
];

const STANDBY_ITEMS: ReadonlyArray<{
  idx: number;
  label: string;
  sub: string;
  targetScreen: number;
}> = [
  { idx: 0, label: "宇航员", sub: "星空漂浮表盘", targetScreen: 7 },
  { idx: 1, label: "性能/手速", sub: "CPU/GPU/RAM · WPM", targetScreen: 6 },
  { idx: 2, label: "电源监测", sub: "电压 / 电流 / 策略", targetScreen: 8 },
];

const QUICK_SCREENS: ReadonlyArray<{ id: number; label: string }> = [
  { id: 0, label: "主菜单" },
  { id: 1, label: "连接(SLE/BLE3)" },
  { id: 2, label: "灯效(15-18)" },
  { id: 11, label: "番茄钟" },
  { id: 12, label: "网络时钟" },
  { id: 6, label: "仪表/WPM" },
  { id: 13, label: "Custom" },
  { id: 14, label: "Dial" },
];

const NOTIFY_PRESETS: ReadonlyArray<{
  label: string;
  iconId: number;
  r: number;
  g: number;
  b: number;
  pulseLevel: number;
  title: string;
  body: string;
}> = [
  {
    label: "编译通过",
    iconId: 2,
    r: 52,
    g: 211,
    b: 153,
    pulseLevel: 2,
    title: "Build Passed",
    body: "Nova + Knob 0 errors",
  },
  {
    label: "即时消息",
    iconId: 3,
    r: 56,
    g: 189,
    b: 248,
    pulseLevel: 1,
    title: "New Message",
    body: "@NayaCcR PR approved",
  },
  {
    label: "重要告警",
    iconId: 4,
    r: 248,
    g: 113,
    b: 113,
    pulseLevel: 3,
    title: "Server Alert",
    body: "CPU > 92% on prod-01",
  },
  {
    label: "日程提醒",
    iconId: 5,
    r: 251,
    g: 191,
    b: 36,
    pulseLevel: 2,
    title: "Daily Standup",
    body: "Starts in 5 minutes",
  },
];

const NOTIFY_ICON_LABELS: Record<number, { tag: string; glyph: string }> = {
  1: { tag: "NOTIFY", glyph: "🔔" },
  2: { tag: "CI / CODE", glyph: "✓" },
  3: { tag: "CHAT", glyph: "💬" },
  4: { tag: "ALERT", glyph: "⚠" },
  5: { tag: "CALENDAR", glyph: "⏰" },
};

const MODE_OPTIONS: ReadonlyArray<SegmentedOption<MirrorMode>> = [
  { value: "simulator", label: "交互模拟器 (离线调试)" },
  { value: "hardware", label: "实物双向镜像 (0x53/0x50)" },
];

function formatMmSs(sec: number): string {
  const safe = Math.max(0, Math.floor(sec));
  const mm = Math.floor(safe / 60);
  const ss = safe % 60;
  return `${String(mm).padStart(2, "0")}:${String(ss).padStart(2, "0")}`;
}

function rgbCss(r: number, g: number, b: number): string {
  return `rgb(${r}, ${g}, ${b})`;
}

interface SimLocalState {
  screenId: number;
  menuFocus: number;
  connFocus: number;
  ledFocus: number;
  standbyFocus: number;
  instSubView: number; // 0 = CPU/GPU/RAM, 1 = WPM
  clockSubView: number; // 0 = digital SNTP, 1 = desk HUD
  audioMuted: boolean;
  hsvStage: number; // 0=H, 1=S, 2=V
  hsvH: number;
  hsvS: number;
  hsvV: number;
  pomoTargetMin: number;
  pomoState: number; // 0=idle, 1=run, 2=pause, 3=done
  pomoRemSec: number;
  standaloneRf: boolean;
  knobBattPct: number;
  powerState: "active" | "dim" | "sleep";
  idleSeconds: number;
  notifyCard: KnobNotifyCardState | null;
  notifyRemainMs: number;
  angleDeg: number;
  stepCounter: number;
  ringColorHex: string;
  simLog: string;
}

export function VirtualKnobMirror({
  snapshot,
  draft,
  liveProfileShortLabel,
  liveStepDeg,
  simHoldDown,
  onToggleSimHoldDown,
  onRunAction,
  onPlayTick,
  onLiveAngleDrag,
  onDraggingChange,
}: VirtualKnobMirrorProps) {
  const hwOnline = Boolean(snapshot?.knobUartOnline);
  const [mirrorMode, setMirrorMode] = useState<MirrorMode>(
    hwOnline ? "hardware" : "simulator"
  );
  const userToggledModeRef = useRef(false);

  // 自动跟随硬件连线状态，除非用户手动锁定了模式
  useEffect(() => {
    if (!userToggledModeRef.current) {
      setMirrorMode(hwOnline ? "hardware" : "simulator");
    }
  }, [hwOnline]);

  // 本地全功能固件状态机（与 knob/components/ui/ui_screens.c + ui_phase_b.c 1:1 对齐）
  const [sim, setSim] = useState<SimLocalState>({
    screenId: 0,
    menuFocus: 0,
    connFocus: 0,
    ledFocus: 3,
    standbyFocus: 1,
    instSubView: 1,
    clockSubView: 0,
    audioMuted: false,
    hsvStage: 0,
    hsvH: 198,
    hsvS: 88,
    hsvV: 92,
    pomoTargetMin: 25,
    pomoState: 0,
    pomoRemSec: 25 * 60,
    standaloneRf: false,
    knobBattPct: 86,
    powerState: "active",
    idleSeconds: 0,
    notifyCard: null,
    notifyRemainMs: 0,
    angleDeg: 0,
    stepCounter: 0,
    ringColorHex: "#38bdf8",
    simLog: "模拟器就绪：拖动滚花环 / 滚轮 / 点击圆屏体验 Phase B 全功能",
  });

  // 实时时钟（1s 更新） & 模拟 WPM / 仪表数据波动
  const [nowDate, setNowDate] = useState<Date>(() => new Date());
  const [hapticShake, setHapticShake] = useState(false);
  const [notifyTitleInput, setNotifyTitleInput] = useState("Build Passed");
  const [notifyBodyInput, setNotifyBodyInput] = useState("Phase B simulator OK");
  const [notifyIconInput, setNotifyIconInput] = useState(2);
  const [notifyColorHex, setNotifyColorHex] = useState("#34D399");

  const svgRef = useRef<SVGSVGElement | null>(null);
  const [draggingWheel, setDraggingWheel] = useState(false);
  const lastDragDegRef = useRef<number | null>(null);
  const dragResidueDegRef = useRef<number>(0);
  const wheelResidueRef = useRef<number>(0);
  const liveAngleRef = useRef<number>(0);
  const dragInfoRef = useRef<{
    x: number;
    y: number;
    inCenter: boolean;
    movedPx: number;
    movedDeg: number;
    downAt: number;
  } | null>(null);

  const triggerVisualPulse = useCallback(
    (strength = 2) => {
      onPlayTick(strength >= 2);
      setHapticShake(true);
      window.setTimeout(() => setHapticShake(false), strength >= 3 ? 340 : 180);
    },
    [onPlayTick]
  );

  // 1 秒主节拍：时钟更新 + 番茄钟倒计时 + 离座 30s 半暗 / 60s 息屏模拟
  useEffect(() => {
    const id = window.setInterval(() => {
      setNowDate(new Date());
      setSim((prev) => {
        let next = prev;
        let changed = false;

        // 番茄钟倒计时
        if (prev.pomoState === 1 && prev.pomoRemSec > 0) {
          const rem = prev.pomoRemSec - 1;
          changed = true;
          if (rem === 0) {
            // 番茄钟完成：切到番茄页 + 三连脉冲 + 触发完成提示卡片 + 绿光波日志
            triggerVisualPulse(3);
            next = {
              ...next,
              screenId: 11,
              pomoState: 3,
              pomoRemSec: 0,
              powerState: "active",
              idleSeconds: 0,
              ringColorHex: "#34d399",
              notifyCard: {
                iconId: 5,
                r: 52,
                g: 211,
                b: 153,
                color: "#34D399",
                pulseLevel: 3,
                durationSecs: 8,
                title: "Pomodoro Done!",
                body: "0x14 -> KB emerald wave",
                expiresAtMs: Date.now() + 8000,
              },
              notifyRemainMs: 8000,
              simLog:
                "🍅 番茄专注完成！触发 FOC 三连脉冲并上报 0x14 驱动主键盘翠绿光波",
            };
          } else {
            next = { ...next, pomoRemSec: rem };
          }
        }

        // 离座电池 30s 半暗 -> 60s 息屏节能自动演进（仅在无通知、非运行番茄钟时计数）
        if (next.standaloneRf && !next.notifyCard) {
          const nextIdle = next.idleSeconds + 1;
          let nextPower = next.powerState;
          if (nextIdle >= 60) {
            nextPower = "sleep";
          } else if (nextIdle >= 30) {
            nextPower = "dim";
          }
          if (nextIdle !== next.idleSeconds || nextPower !== next.powerState) {
            changed = true;
            next = {
              ...next,
              idleSeconds: nextIdle,
              powerState: nextPower,
              simLog:
                nextPower === "sleep" && prev.powerState !== "sleep"
                  ? "🌙 离座 60s 无操作：GC9A01 息屏 + FOC 刹车释放省电（旋转/按压/来信瞬醒）"
                  : nextPower === "dim" && prev.powerState !== "dim"
                    ? "🔅 离座 30s 无操作：进入柔和半暗护眼模式"
                    : next.simLog,
            };
          }
        }

        return changed ? next : prev;
      });
    }, 1000);
    return () => window.clearInterval(id);
  }, [triggerVisualPulse]);

  // 100ms 通知倒计时流畅进度环
  useEffect(() => {
    if (!sim.notifyCard) return;
    const id = window.setInterval(() => {
      setSim((prev) => {
        if (!prev.notifyCard) return prev;
        const rem = prev.notifyRemainMs - 100;
        if (rem <= 0) {
          return {
            ...prev,
            notifyCard: null,
            notifyRemainMs: 0,
            simLog: "通知卡倒计时结束，自动恢复原界面",
          };
        }
        return { ...prev, notifyRemainMs: rem };
      });
    }, 100);
    return () => window.clearInterval(id);
  }, [sim.notifyCard]);

  // ========== 统一显示状态（实物镜像模式 vs 本地模拟器模式） ==========
  const isSim = mirrorMode === "simulator";
  const uiFlags = isSim
    ? (sim.standaloneRf ? 1 : 0) |
      (sim.notifyCard ? 1 << 1 : 0) |
      (sim.pomoState === 1 ? 1 << 2 : 0) |
      (sim.powerState === "dim" ? 1 << 3 : 0) |
      (sim.powerState === "sleep" ? 1 << 4 : 0)
    : (snapshot?.mirrorUiFlags ?? 0);

  const activeScreenId = isSim
    ? sim.screenId
    : (snapshot?.mirrorScreenId ?? (snapshot?.config.customModeEnabled ? 13 : 0));

  const activeFocusIdx = isSim
    ? (() => {
        switch (sim.screenId) {
          case 0:
            return sim.menuFocus;
          case 1:
            return sim.connFocus;
          case 2:
            return sim.ledFocus;
          case 5:
            return sim.standbyFocus;
          case 6:
            return sim.instSubView;
          case 11:
            return sim.pomoTargetMin;
          case 12:
            return sim.clockSubView;
          default:
            return 0;
        }
      })()
    : (snapshot?.mirrorFocusIdx ?? 0);

  const activeSubValue = isSim
    ? (() => {
        switch (sim.screenId) {
          case 3:
            return sim.hsvStage;
          case 4:
            return sim.audioMuted ? 1 : 0;
          case 11:
            return sim.pomoState;
          default:
            return 0;
        }
      })()
    : (snapshot?.mirrorSubValue ?? 0);

  const activePomoRemSec = isSim ? sim.pomoRemSec : (snapshot?.pomoRemSec ?? 0);
  const activeKnobBattPct = isSim ? sim.knobBattPct : (snapshot?.knobBattPct ?? null);
  const activeNotifyCard = isSim ? sim.notifyCard : (snapshot?.activeNotifyCard ?? null);
  const isStandaloneRf = (uiFlags & 1) !== 0 || (!isSim && Boolean(snapshot?.wirelessRf));
  const isPomoRunning = (uiFlags & (1 << 2)) !== 0;
  const isScreenDim = (uiFlags & (1 << 3)) !== 0;
  const isScreenSleep = (uiFlags & (1 << 4)) !== 0;

  const displayAngleDeg = isSim ? sim.angleDeg : (snapshot?.virtualAngleDeg ?? 0);
  const normalizedDeg = ((displayAngleDeg % 360) + 360) % 360;
  const displayStepCounter = isSim ? sim.stepCounter : (snapshot?.stepCounter ?? 0);

  const activePresetIdx = snapshot?.config.activePreset ?? draft?.activePreset ?? 0;
  const activePresetObj =
    draft?.presets[activePresetIdx] ?? snapshot?.config.presets[activePresetIdx];
  const activePresetName = activePresetObj?.name || "CUSTOM";

  // 外圈 50 颗 RGB LED 主题色
  const ringAccentColor = useMemo(() => {
    if (isScreenSleep) return "#1e293b";
    if (activeNotifyCard) {
      return rgbCss(activeNotifyCard.r, activeNotifyCard.g, activeNotifyCard.b);
    }
    if (simHoldDown && activeScreenId === 13) return "#fbbf24";
    switch (activeScreenId) {
      case 0:
        return MAIN_MENU_ITEMS[activeFocusIdx % MAIN_MENU_ITEMS.length]?.accent ?? "#38bdf8";
      case 1:
        return CONNECTION_ITEMS[activeFocusIdx % CONNECTION_ITEMS.length]?.accent ?? "#38bdf8";
      case 2:
        return LED_ITEMS[activeFocusIdx % LED_ITEMS.length]?.accent ?? "#c084fc";
      case 3:
        return `hsl(${sim.hsvH}, ${sim.hsvS}%, ${Math.max(35, sim.hsvV * 0.6)}%)`;
      case 4:
        return activeSubValue === 1 ? "#ef4444" : "#34d399";
      case 11:
        return activeSubValue === 3
          ? "#34d399"
          : activeSubValue === 1
            ? "#f97316"
            : "#fbbf24";
      case 12:
        return "#22d3ee";
      case 13:
        return "#34d399";
      case 14:
        return "#818cf8";
      default:
        return sim.ringColorHex;
    }
  }, [
    activeFocusIdx,
    activeNotifyCard,
    activeScreenId,
    activeSubValue,
    isScreenSleep,
    sim.hsvH,
    sim.hsvS,
    sim.hsvV,
    sim.ringColorHex,
    simHoldDown,
  ]);

  // ========== 本地模拟器旋转 / 短按 / 长按状态机 ==========
  const simApplySteps = useCallback(
    (steps: number) => {
      if (steps === 0) return;
      onPlayTick(false);
      setSim((prev) => {
        const nextAngle = prev.angleDeg + steps * Math.max(3, liveStepDeg);
        const woke = prev.powerState !== "active";
        const base: SimLocalState = {
          ...prev,
          angleDeg: nextAngle,
          powerState: "active",
          idleSeconds: 0,
        };
        if (woke) {
          return {
            ...base,
            simLog: "⚡ 旋转瞬醒：点亮 GC9A01 圆屏并恢复 FOC 力反馈",
          };
        }
        if (prev.notifyCard) {
          return { ...base, simLog: "通知卡展示中（短按旋钮关闭）" };
        }
        switch (prev.screenId) {
          case 0: {
            const len = MAIN_MENU_ITEMS.length;
            const nextFocus = (((prev.menuFocus + steps) % len) + len) % len;
            const item = MAIN_MENU_ITEMS[nextFocus];
            return {
              ...base,
              menuFocus: nextFocus,
              ringColorHex: item.accent,
              simLog: `主菜单焦点 → [${nextFocus + 1}/${len}] ${item.label} (${item.en})`,
            };
          }
          case 1: {
            const len = CONNECTION_ITEMS.length;
            const nextFocus = (((prev.connFocus + steps) % len) + len) % len;
            const item = CONNECTION_ITEMS[nextFocus];
            return {
              ...base,
              connFocus: nextFocus,
              ringColorHex: item.accent,
              simLog: `连接通道预览 → ${item.label} (${item.sub})，短按确认下发 0x10`,
            };
          }
          case 2: {
            const len = LED_ITEMS.length;
            const nextFocus = (((prev.ledFocus + steps) % len) + len) % len;
            const item = LED_ITEMS[nextFocus];
            return {
              ...base,
              ledFocus: nextFocus,
              ringColorHex: item.accent,
              simLog: `灯效模式预览 → ${item.label} (${item.sub})，短按确认下发 0x21`,
            };
          }
          case 3: {
            if (prev.hsvStage === 0) {
              const h = (((prev.hsvH + steps * 8) % 360) + 360) % 360;
              return { ...base, hsvH: h, simLog: `HSV 色相 H = ${h}°` };
            }
            if (prev.hsvStage === 1) {
              const s = Math.max(0, Math.min(100, prev.hsvS + steps * 4));
              return { ...base, hsvS: s, simLog: `HSV 饱和度 S = ${s}%` };
            }
            const v = Math.max(10, Math.min(100, prev.hsvV + steps * 4));
            return { ...base, hsvV: v, simLog: `HSV 亮度 V = ${v}%` };
          }
          case 4: {
            const muted = steps < 0 ? true : false;
            return {
              ...base,
              audioMuted: muted,
              simLog: muted ? "语音音频：已静音 (0x20)" : "语音音频：已恢复开启 (0x20)",
            };
          }
          case 5: {
            const len = STANDBY_ITEMS.length;
            const nextFocus = (((prev.standbyFocus + steps) % len) + len) % len;
            return {
              ...base,
              standbyFocus: nextFocus,
              simLog: `待机表盘预览 → ${STANDBY_ITEMS[nextFocus].label}`,
            };
          }
          case 6: {
            const nextView = prev.instSubView === 0 ? 1 : 0;
            return {
              ...base,
              instSubView: nextView,
              simLog:
                nextView === 1
                  ? "仪表盘切换 → 实时手速 WPM 270° 指针表"
                  : "仪表盘切换 → CPU / GPU / RAM 三环监控",
            };
          }
          case 11: {
            if (prev.pomoState === 0 || prev.pomoState === 3) {
              const nextMin = Math.max(1, Math.min(60, prev.pomoTargetMin + steps));
              return {
                ...base,
                pomoTargetMin: nextMin,
                pomoState: 0,
                pomoRemSec: nextMin * 60,
                simLog: `番茄钟时长设定 → ${nextMin} 分钟（1~60 格棘轮）`,
              };
            }
            return {
              ...base,
              simLog: "番茄钟运行中（短按暂停/继续，长按后台运行并返回主菜单）",
            };
          }
          case 12: {
            const nextView = prev.clockSubView === 0 ? 1 : 0;
            return {
              ...base,
              clockSubView: nextView,
              simLog:
                nextView === 0
                  ? "时钟切换 → SNTP 网络数字时钟（60s 光弧）"
                  : "时钟切换 → 桌搭双电量与手速 HUD",
            };
          }
          case 13: {
            const nextCounter = prev.stepCounter + steps;
            return {
              ...base,
              stepCounter: nextCounter,
              simLog: `Custom [${activePresetName}] ${simHoldDown ? "按住二层 " : ""}${steps > 0 ? "CW" : "CCW"} ${steps > 0 ? `+${steps}` : steps} 格（累计 ${nextCounter >= 0 ? `+${nextCounter}` : nextCounter}）`,
            };
          }
          case 14: {
            const nextCounter = prev.stepCounter + steps;
            return {
              ...base,
              stepCounter: nextCounter,
              simLog: `Surface Dial 精细步进 ${steps > 0 ? `+${steps * 3}°` : `${steps * 3}°`}`,
            };
          }
          default:
            return { ...base, stepCounter: prev.stepCounter + steps };
        }
      });
    },
    [activePresetName, liveStepDeg, onPlayTick, simHoldDown]
  );

  const simApplyPress = useCallback(
    (longPress: boolean) => {
      triggerVisualPulse(longPress ? 2 : 1);
      setSim((prev) => {
        if (prev.powerState !== "active") {
          return {
            ...prev,
            powerState: "active",
            idleSeconds: 0,
            simLog: "⚡ 按压瞬醒：已点亮旋钮圆屏",
          };
        }
        if (prev.notifyCard) {
          return {
            ...prev,
            notifyCard: null,
            notifyRemainMs: 0,
            idleSeconds: 0,
            simLog: "✓ 已通过短按清除圆屏通知卡片",
          };
        }
        if (longPress) {
          if (prev.screenId === 0) {
            return {
              ...prev,
              screenId: 12,
              idleSeconds: 0,
              simLog: "主菜单长按 → 进入网络时钟屏保",
            };
          }
          return {
            ...prev,
            screenId: 0,
            idleSeconds: 0,
            simLog:
              prev.pomoState === 1
                ? "长按返回主菜单（番茄钟仍在后台计时，顶部胶囊常驻显示）"
                : "长按返回主菜单 (UI_SCR_MENU)",
          };
        }

        // 短按分屏动作
        switch (prev.screenId) {
          case 0: {
            const item = MAIN_MENU_ITEMS[prev.menuFocus];
            return {
              ...prev,
              screenId: item.targetScreen,
              ringColorHex: item.accent,
              idleSeconds: 0,
              simLog: `短按进入 → ${item.label} (Screen #${item.targetScreen})`,
            };
          }
          case 1: {
            const item = CONNECTION_ITEMS[prev.connFocus];
            return {
              ...prev,
              idleSeconds: 0,
              simLog: `✓ 已向主键盘下发 0x10 切换通道 → ${item.label} (${item.sub})`,
            };
          }
          case 2: {
            const item = LED_ITEMS[prev.ledFocus];
            if (item.idx === 0) {
              return {
                ...prev,
                screenId: 3,
                idleSeconds: 0,
                simLog: "进入 HSV 三环调色盘（短按切换 H/S/V，旋转调节）",
              };
            }
            return {
              ...prev,
              idleSeconds: 0,
              simLog: `✓ 已下发 0x21 [0x10, ${item.modeId}, 0] → 键盘切至 ${item.label}`,
            };
          }
          case 3: {
            const nextStage = (prev.hsvStage + 1) % 3;
            const names = ["色相 H", "饱和度 S", "亮度 V"];
            return {
              ...prev,
              hsvStage: nextStage,
              idleSeconds: 0,
              simLog: `HSV 调节焦点切换 → ${names[nextStage]}`,
            };
          }
          case 4: {
            const nextMuted = !prev.audioMuted;
            return {
              ...prev,
              audioMuted: nextMuted,
              idleSeconds: 0,
              simLog: nextMuted ? "🔇 音频已静音" : "🔊 音频已取消静音",
            };
          }
          case 5: {
            const item = STANDBY_ITEMS[prev.standbyFocus];
            return {
              ...prev,
              screenId: item.targetScreen,
              idleSeconds: 0,
              simLog: `进入待机子表盘 → ${item.label}`,
            };
          }
          case 6: {
            const nextView = prev.instSubView === 0 ? 1 : 0;
            return {
              ...prev,
              instSubView: nextView,
              idleSeconds: 0,
              simLog: `切换仪表盘视图 → ${nextView === 1 ? "WPM 实时手速表" : "CPU/GPU/RAM"}`,
            };
          }
          case 11: {
            if (prev.pomoState === 1) {
              return {
                ...prev,
                pomoState: 2,
                idleSeconds: 0,
                simLog: `⏸ 番茄钟已暂停（剩余 ${formatMmSs(prev.pomoRemSec)}）`,
              };
            }
            if (prev.pomoState === 2) {
              return {
                ...prev,
                pomoState: 1,
                idleSeconds: 0,
                simLog: `▶ 番茄钟继续倒计时（剩余 ${formatMmSs(prev.pomoRemSec)}）`,
              };
            }
            if (prev.pomoState === 3) {
              return {
                ...prev,
                pomoState: 0,
                pomoRemSec: prev.pomoTargetMin * 60,
                idleSeconds: 0,
                simLog: `番茄钟已重置为 ${prev.pomoTargetMin} 分钟`,
              };
            }
            return {
              ...prev,
              pomoState: 1,
              pomoRemSec: Math.max(10, prev.pomoRemSec || prev.pomoTargetMin * 60),
              idleSeconds: 0,
              simLog: `🍅 番茄专注开始：${prev.pomoTargetMin} 分钟`,
            };
          }
          case 12: {
            const nextView = prev.clockSubView === 0 ? 1 : 0;
            return {
              ...prev,
              clockSubView: nextView,
              idleSeconds: 0,
              simLog: `时钟视图切换 → ${nextView === 0 ? "数字 SNTP" : "桌搭双电量 HUD"}`,
            };
          }
          case 13: {
            return {
              ...prev,
              idleSeconds: 0,
              simLog: `Custom [${activePresetName}] 触发短按主动作！`,
            };
          }
          default:
            return {
              ...prev,
              idleSeconds: 0,
              simLog: `Screen #${prev.screenId} 短按确认`,
            };
        }
      });
    },
    [activePresetName, triggerVisualPulse]
  );

  // ========== 统一操作入口（分发至 Simulator 或 Hardware Mirror） ==========
  const handleSteps = useCallback(
    (steps: number) => {
      if (isSim) {
        simApplySteps(steps);
      } else {
        void onRunAction({
          kind: "rotateSteps",
          steps,
          triggerAction: true,
          holdDown: simHoldDown,
        });
      }
    },
    [isSim, onRunAction, simApplySteps, simHoldDown]
  );

  const handlePress = useCallback(
    (longPress: boolean) => {
      if (isSim) {
        simApplyPress(longPress);
      } else if (!longPress && activeNotifyCard) {
        void onRunAction({ kind: "dismissNotify" });
      } else {
        void onRunAction({ kind: "virtualPress", longPress });
      }
    },
    [activeNotifyCard, isSim, onRunAction, simApplyPress]
  );

  const handleJumpScreen = useCallback(
    (screenId: number, focusIdx?: number, subValue?: number) => {
      onPlayTick(false);
      if (isSim) {
        setSim((prev) => {
          const next: SimLocalState = {
            ...prev,
            screenId,
            powerState: "active",
            idleSeconds: 0,
            simLog: `跳转至页面 #${screenId}`,
          };
          if (screenId === 0 && typeof focusIdx === "number") next.menuFocus = focusIdx;
          if (screenId === 1 && typeof focusIdx === "number") next.connFocus = focusIdx;
          if (screenId === 2 && typeof focusIdx === "number") next.ledFocus = focusIdx;
          if (screenId === 6 && typeof focusIdx === "number") next.instSubView = focusIdx;
          if (screenId === 12 && typeof focusIdx === "number") next.clockSubView = focusIdx;
          if (screenId === 4 && typeof subValue === "number") next.audioMuted = subValue !== 0;
          return next;
        });
      } else {
        void onRunAction({
          kind: "mirrorNavigate",
          screenId,
          focusIdx: focusIdx ?? null,
          subValue: subValue ?? null,
        });
      }
    },
    [isSim, onPlayTick, onRunAction]
  );

  const handlePomodoro = useCallback(
    (cmd: number, minutes?: number, demoSeconds?: number) => {
      triggerVisualPulse(cmd === 1 ? 2 : 1);
      if (isSim) {
        setSim((prev) => {
          const mins = minutes ?? prev.pomoTargetMin;
          if (typeof demoSeconds === "number") {
            return {
              ...prev,
              screenId: 11,
              pomoTargetMin: 1,
              pomoState: 1,
              pomoRemSec: demoSeconds,
              powerState: "active",
              idleSeconds: 0,
              simLog: `⚡ 启动 ${demoSeconds} 秒极速番茄钟演示（倒计时归零自动触发三连震动 + 翠绿光波）`,
            };
          }
          if (cmd === 1) {
            const rem =
              prev.pomoState === 2 && prev.pomoRemSec > 0 ? prev.pomoRemSec : mins * 60;
            return {
              ...prev,
              screenId: 11,
              pomoTargetMin: mins,
              pomoState: 1,
              pomoRemSec: rem,
              powerState: "active",
              idleSeconds: 0,
              simLog: `🍅 番茄专注运行中：${formatMmSs(rem)}`,
            };
          }
          if (cmd === 2) {
            return {
              ...prev,
              screenId: 11,
              pomoState: 2,
              simLog: `⏸ 番茄钟暂停于 ${formatMmSs(prev.pomoRemSec)}`,
            };
          }
          if (cmd === 3) {
            return {
              ...prev,
              screenId: 11,
              pomoTargetMin: mins,
              pomoState: 0,
              pomoRemSec: mins * 60,
              simLog: `番茄钟设为 ${mins} 分钟`,
            };
          }
          return {
            ...prev,
            screenId: 11,
            pomoState: 0,
            pomoRemSec: mins * 60,
            simLog: `番茄钟已重置为 ${mins} 分钟`,
          };
        });
      } else {
        void onRunAction({
          kind: "pomodoroControl",
          cmd,
          minutes: minutes ?? null,
        });
      }
    },
    [isSim, onRunAction, triggerVisualPulse]
  );

  const handlePushNotify = useCallback(
    (payload: {
      iconId: number;
      r: number;
      g: number;
      b: number;
      pulseLevel: number;
      durationSecs?: number;
      title: string;
      body: string;
    }) => {
      const dur = payload.durationSecs ?? 7;
      triggerVisualPulse(payload.pulseLevel);
      if (isSim) {
        setSim((prev) => ({
          ...prev,
          powerState: "active",
          idleSeconds: 0,
          notifyCard: {
            iconId: payload.iconId,
            r: payload.r,
            g: payload.g,
            b: payload.b,
            color: `#${payload.r.toString(16).padStart(2, "0")}${payload.g
              .toString(16)
              .padStart(2, "0")}${payload.b.toString(16).padStart(2, "0")}`.toUpperCase(),
            pulseLevel: payload.pulseLevel,
            durationSecs: dur,
            title: payload.title,
            body: payload.body,
            expiresAtMs: Date.now() + dur * 1000,
          },
          notifyRemainMs: dur * 1000,
          simLog: `🔔 推送圆屏通知卡（0x89）：${payload.title} · 震动 ${payload.pulseLevel} 级`,
        }));
      } else {
        void onRunAction({
          kind: "pushNotifyCard",
          iconId: payload.iconId,
          r: payload.r,
          g: payload.g,
          b: payload.b,
          pulseLevel: payload.pulseLevel,
          durationSecs: dur,
          title: payload.title,
          body: payload.body,
        });
      }
    },
    [isSim, onRunAction, triggerVisualPulse]
  );

  const handleDismissNotify = useCallback(() => {
    onPlayTick(false);
    if (isSim) {
      setSim((prev) => ({
        ...prev,
        notifyCard: null,
        notifyRemainMs: 0,
        simLog: "✓ 已关闭圆屏通知卡",
      }));
    } else {
      void onRunAction({ kind: "dismissNotify" });
    }
  }, [isSim, onPlayTick, onRunAction]);

  // ========== 360° CNC 滚花外圈拖拽与中央按压手势 ==========
  const computePolar = (clientX: number, clientY: number) => {
    const svg = svgRef.current;
    if (!svg) return null;
    const rect = svg.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return null;
    const cx = rect.left + rect.width / 2;
    const cy = rect.top + rect.height / 2;
    const dx = clientX - cx;
    const dy = clientY - cy;
    const radiusSvg = (Math.hypot(dx, dy) / (rect.width / 2)) * 150;
    const deg = ((Math.atan2(dy, dx) * 180) / Math.PI + 90 + 360) % 360;
    return { deg, radiusSvg };
  };

  const handlePointerDown = (e: React.PointerEvent<SVGCircleElement>) => {
    const polar = computePolar(e.clientX, e.clientY);
    if (!polar) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    liveAngleRef.current = displayAngleDeg;
    lastDragDegRef.current = polar.radiusSvg >= 18 ? polar.deg : null;
    dragResidueDegRef.current = 0;
    dragInfoRef.current = {
      x: e.clientX,
      y: e.clientY,
      inCenter: polar.radiusSvg <= 94,
      movedPx: 0,
      movedDeg: 0,
      downAt: Date.now(),
    };
    setDraggingWheel(true);
    onDraggingChange?.(true);
  };

  const handlePointerMove = (e: React.PointerEvent<SVGCircleElement>) => {
    if (!draggingWheel) return;
    const polar = computePolar(e.clientX, e.clientY);
    if (!polar) return;
    if (dragInfoRef.current) {
      const dist = Math.hypot(
        e.clientX - dragInfoRef.current.x,
        e.clientY - dragInfoRef.current.y
      );
      dragInfoRef.current.movedPx = Math.max(dragInfoRef.current.movedPx, dist);
    }
    if (polar.radiusSvg < 18) {
      lastDragDegRef.current = null;
      return;
    }
    if (lastDragDegRef.current === null) {
      lastDragDegRef.current = polar.deg;
      return;
    }
    let delta = polar.deg - lastDragDegRef.current;
    if (delta > 180) delta -= 360;
    if (delta < -180) delta += 360;
    lastDragDegRef.current = polar.deg;
    if (Math.abs(delta) < 0.08) return;

    if (dragInfoRef.current) {
      dragInfoRef.current.movedDeg += Math.abs(delta);
    }
    const nextAngle = liveAngleRef.current + delta;
    liveAngleRef.current = nextAngle;
    dragResidueDegRef.current += delta;

    const stepDeg = isSim ? 14 : Math.max(3, liveStepDeg);
    if (Math.abs(dragResidueDegRef.current) >= stepDeg) {
      const ticks = Math.trunc(dragResidueDegRef.current / stepDeg);
      dragResidueDegRef.current -= ticks * stepDeg;
      if (isSim) {
        simApplySteps(ticks);
      } else {
        onPlayTick(false);
      }
    } else if (isSim) {
      setSim((prev) => ({ ...prev, angleDeg: nextAngle }));
    }

    if (!isSim) {
      onLiveAngleDrag?.(nextAngle, false);
    }
  };

  const handlePointerUp = (e: React.PointerEvent<SVGCircleElement>) => {
    if (draggingWheel) {
      try {
        e.currentTarget.releasePointerCapture(e.pointerId);
      } catch {
        /* ignore */
      }
    }
    const info = dragInfoRef.current;
    dragInfoRef.current = null;
    setDraggingWheel(false);
    onDraggingChange?.(false);
    lastDragDegRef.current = null;
    dragResidueDegRef.current = 0;

    if (info && info.inCenter && info.movedPx < 7 && info.movedDeg < 4) {
      const heldMs = Date.now() - info.downAt;
      handlePress(heldMs >= 520);
      return;
    }
    if (!isSim && info && info.movedDeg >= 0.25) {
      onLiveAngleDrag?.(liveAngleRef.current, true);
    }
  };

  // ========== 1:1 240×240 圆屏内部画面渲染（居中于 SVG 150,150 半径 96） ==========
  const renderRoundScreenContent = () => {
    if (isScreenSleep) {
      return (
        <g className="pointer-events-none">
          <circle cx={150} cy={150} r={96} fill="#020409" />
          <text
            x={150}
            y={146}
            textAnchor="middle"
            fill="#334155"
            fontSize={10}
            fontFamily="ui-monospace, monospace"
          >
            DISPLAY SLEEP
          </text>
          <text
            x={150}
            y={162}
            textAnchor="middle"
            fill="#1e293b"
            fontSize={8.5}
            fontFamily="ui-monospace, monospace"
          >
            旋转 / 按压 / 通知瞬醒
          </text>
        </g>
      );
    }

    const timeHhMm = `${String(nowDate.getHours()).padStart(2, "0")}:${String(
      nowDate.getMinutes()
    ).padStart(2, "0")}`;
    const timeSec = nowDate.getSeconds();
    const dateStr = `${nowDate.getFullYear()}-${String(nowDate.getMonth() + 1).padStart(
      2,
      "0"
    )}-${String(nowDate.getDate()).padStart(2, "0")}`;

    let bodyNode: React.ReactNode = null;

    switch (activeScreenId) {
      case 0: {
        // 主菜单 10 项环形旋转木马
        const idx = activeFocusIdx % MAIN_MENU_ITEMS.length;
        const cur = MAIN_MENU_ITEMS[idx];
        const prevItem = MAIN_MENU_ITEMS[(idx - 1 + MAIN_MENU_ITEMS.length) % MAIN_MENU_ITEMS.length];
        const nextItem = MAIN_MENU_ITEMS[(idx + 1) % MAIN_MENU_ITEMS.length];
        bodyNode = (
          <g className="pointer-events-none">
            {/* 10 个环形导航点 */}
            {MAIN_MENU_ITEMS.map((m, i) => {
              const rad = ((-90 + (i * 360) / MAIN_MENU_ITEMS.length) * Math.PI) / 180;
              const x = 150 + 84 * Math.cos(rad);
              const y = 150 + 84 * Math.sin(rad);
              const active = i === idx;
              return (
                <circle
                  key={m.id}
                  cx={x}
                  cy={y}
                  r={active ? 4.2 : 2}
                  fill={active ? cur.accent : "#334155"}
                />
              );
            })}
            <text
              x={150}
              y={110}
              textAnchor="middle"
              fill="#64748b"
              fontSize={9.5}
            >
              {prevItem.label}
            </text>
            <rect
              x={84}
              y={122}
              width={132}
              height={54}
              rx={14}
              fill={cur.accent}
              fillOpacity={0.14}
              stroke={cur.accent}
              strokeWidth={1.6}
            />
            <text
              x={150}
              y={147}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={18}
              fontWeight={700}
            >
              {cur.label}
            </text>
            <text
              x={150}
              y={166}
              textAnchor="middle"
              fill={cur.accent}
              fontSize={9.5}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              {cur.en} · {idx + 1}/{MAIN_MENU_ITEMS.length}
            </text>
            <text
              x={150}
              y={196}
              textAnchor="middle"
              fill="#64748b"
              fontSize={9.5}
            >
              {nextItem.label}
            </text>
            <text
              x={150}
              y={216}
              textAnchor="middle"
              fill="#475569"
              fontSize={8.5}
            >
              旋转切换 · 点击进入
            </text>
          </g>
        );
        break;
      }

      case 1: {
        // 连接通道 7 项（USB / BLE #1..3 / Wi-Fi / ESP-NOW / SLE）
        const idx = activeFocusIdx % CONNECTION_ITEMS.length;
        const cur = CONNECTION_ITEMS[idx];
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={104}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
              fontFamily="ui-monospace, monospace"
            >
              KVM LINK · {idx + 1}/{CONNECTION_ITEMS.length}
            </text>
            <circle
              cx={150}
              cy={150}
              r={54}
              fill={cur.accent}
              fillOpacity={0.12}
              stroke={cur.accent}
              strokeWidth={2}
            />
            <text
              x={150}
              y={150}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={21}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {cur.label}
            </text>
            <text
              x={150}
              y={170}
              textAnchor="middle"
              fill={cur.accent}
              fontSize={9.5}
            >
              {cur.sub}
            </text>
            <text
              x={150}
              y={220}
              textAnchor="middle"
              fill="#64748b"
              fontSize={8.5}
            >
              短按确认切换 (0x10)
            </text>
          </g>
        );
        break;
      }

      case 2: {
        // 灯光 7 项（含 Mode 15~18 交互打字灯效）
        const idx = activeFocusIdx % LED_ITEMS.length;
        const cur = LED_ITEMS[idx];
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={104}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
              fontFamily="ui-monospace, monospace"
            >
              RGB EFFECT · {idx + 1}/{LED_ITEMS.length}
            </text>
            <circle
              cx={150}
              cy={150}
              r={56}
              fill={cur.accent}
              fillOpacity={0.13}
              stroke={cur.accent}
              strokeWidth={2.2}
              strokeDasharray={cur.modeId >= 15 ? "8 4" : undefined}
            />
            <text
              x={150}
              y={148}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={18}
              fontWeight={700}
            >
              {cur.label}
            </text>
            <text
              x={150}
              y={168}
              textAnchor="middle"
              fill={cur.accent}
              fontSize={9.5}
            >
              {cur.sub}
            </text>
            <text
              x={150}
              y={220}
              textAnchor="middle"
              fill="#64748b"
              fontSize={8.5}
            >
              短按下发 (0x21)
            </text>
          </g>
        );
        break;
      }

      case 3: {
        // LED HSV 三环调色
        const stageNames = ["H 色相", "S 饱和", "V 亮度"];
        const stageVals = [`${sim.hsvH}°`, `${sim.hsvS}%`, `${sim.hsvV}%`];
        bodyNode = (
          <g className="pointer-events-none">
            <circle
              cx={150}
              cy={150}
              r={68}
              fill="none"
              stroke={`hsl(${sim.hsvH}, 90%, 58%)`}
              strokeWidth={activeSubValue === 0 ? 7 : 3}
              strokeOpacity={activeSubValue === 0 ? 0.95 : 0.35}
            />
            <circle
              cx={150}
              cy={150}
              r={55}
              fill="none"
              stroke={`hsl(${sim.hsvH}, ${sim.hsvS}%, 55%)`}
              strokeWidth={activeSubValue === 1 ? 7 : 3}
              strokeOpacity={activeSubValue === 1 ? 0.95 : 0.35}
            />
            <circle
              cx={150}
              cy={150}
              r={42}
              fill={`hsl(${sim.hsvH}, ${sim.hsvS}%, ${Math.max(20, sim.hsvV * 0.55)}%)`}
              fillOpacity={0.35}
              stroke="#f8fafc"
              strokeWidth={activeSubValue === 2 ? 4 : 1.5}
            />
            <text
              x={150}
              y={145}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={16}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              {stageVals[activeSubValue % 3]}
            </text>
            <text
              x={150}
              y={164}
              textAnchor="middle"
              fill="#cbd5e1"
              fontSize={10}
            >
              {stageNames[activeSubValue % 3]}
            </text>
            <text
              x={150}
              y={224}
              textAnchor="middle"
              fill="#64748b"
              fontSize={8.5}
            >
              旋转调节 · 短按切 H/S/V
            </text>
          </g>
        );
        break;
      }

      case 4: {
        // Audio Mute
        const muted = activeSubValue === 1;
        bodyNode = (
          <g className="pointer-events-none">
            <circle
              cx={150}
              cy={150}
              r={54}
              fill={muted ? "#ef4444" : "#34d399"}
              fillOpacity={0.14}
              stroke={muted ? "#ef4444" : "#34d399"}
              strokeWidth={2.5}
            />
            <text
              x={150}
              y={146}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={20}
              fontWeight={700}
            >
              {muted ? "MUTED" : "AUDIO ON"}
            </text>
            <text
              x={150}
              y={168}
              textAnchor="middle"
              fill={muted ? "#fca5a5" : "#6ee7b7"}
              fontSize={10}
            >
              {muted ? "语音与提示音已静音" : "语音与扬声器正常输出"}
            </text>
          </g>
        );
        break;
      }

      case 5: {
        // Standby 3 items
        const idx = activeFocusIdx % STANDBY_ITEMS.length;
        const cur = STANDBY_ITEMS[idx];
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={108}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
              fontFamily="ui-monospace, monospace"
            >
              STANDBY · {idx + 1}/3
            </text>
            <text
              x={150}
              y={150}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={20}
              fontWeight={700}
            >
              {cur.label}
            </text>
            <text
              x={150}
              y={172}
              textAnchor="middle"
              fill="#60a5fa"
              fontSize={10}
            >
              {cur.sub}
            </text>
            <text
              x={150}
              y={218}
              textAnchor="middle"
              fill="#64748b"
              fontSize={8.5}
            >
              短按进入表盘
            </text>
          </g>
        );
        break;
      }

      case 6: {
        // 仪表盘：0=CPU/GPU/RAM 三环，1=WPM 270° 指针手速表
        if (activeFocusIdx === 1) {
          const wpm = 72 + Math.round(Math.sin(timeSec * 0.6) * 14);
          const ratio = Math.min(1, wpm / 160);
          const arcCirc = 2 * Math.PI * 66;
          const arcMax = arcCirc * 0.75;
          const needleDeg = -135 + ratio * 270;
          bodyNode = (
            <g className="pointer-events-none">
              <circle
                cx={150}
                cy={150}
                r={66}
                fill="none"
                stroke="#1e293b"
                strokeWidth={9}
                strokeDasharray={`${arcMax} ${arcCirc}`}
                transform="rotate(135 150 150)"
                strokeLinecap="round"
              />
              <circle
                cx={150}
                cy={150}
                r={66}
                fill="none"
                stroke={wpm >= 90 ? "#f97316" : "#22d3ee"}
                strokeWidth={9}
                strokeDasharray={`${arcMax * ratio} ${arcCirc}`}
                transform="rotate(135 150 150)"
                strokeLinecap="round"
              />
              <g transform={`rotate(${needleDeg} 150 150)`}>
                <line
                  x1={150}
                  y1={150}
                  x2={150}
                  y2={98}
                  stroke="#f8fafc"
                  strokeWidth={2.5}
                  strokeLinecap="round"
                />
                <circle cx={150} cy={150} r={5} fill="#22d3ee" />
              </g>
              <text
                x={150}
                y={184}
                textAnchor="middle"
                fill="#f8fafc"
                fontSize={22}
                fontWeight={800}
                fontFamily="ui-monospace, monospace"
              >
                {wpm}
              </text>
              <text
                x={150}
                y={200}
                textAnchor="middle"
                fill="#22d3ee"
                fontSize={9.5}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                LIVE WPM
              </text>
              <text
                x={150}
                y={220}
                textAnchor="middle"
                fill="#64748b"
                fontSize={8}
              >
                旋转切 CPU/GPU/RAM
              </text>
            </g>
          );
        } else {
          const cpu = 34 + (timeSec % 9);
          const gpu = 22 + ((timeSec * 2) % 11);
          const ram = 58;
          const ring = (r: number, pct: number, color: string) => {
            const c = 2 * Math.PI * r;
            return (
              <>
                <circle cx={150} cy={150} r={r} fill="none" stroke="#1e293b" strokeWidth={6} />
                <circle
                  cx={150}
                  cy={150}
                  r={r}
                  fill="none"
                  stroke={color}
                  strokeWidth={6}
                  strokeDasharray={`${(c * pct) / 100} ${c}`}
                  transform="rotate(-90 150 150)"
                  strokeLinecap="round"
                />
              </>
            );
          };
          bodyNode = (
            <g className="pointer-events-none">
              {ring(72, cpu, "#38bdf8")}
              {ring(61, gpu, "#34d399")}
              {ring(50, ram, "#c084fc")}
              <text
                x={150}
                y={136}
                textAnchor="middle"
                fill="#38bdf8"
                fontSize={11}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                CPU {cpu}%
              </text>
              <text
                x={150}
                y={152}
                textAnchor="middle"
                fill="#34d399"
                fontSize={11}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                GPU {gpu}%
              </text>
              <text
                x={150}
                y={168}
                textAnchor="middle"
                fill="#c084fc"
                fontSize={11}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                RAM {ram}%
              </text>
            </g>
          );
        }
        break;
      }

      case 7: {
        // 宇航员星空待机
        const bob = Math.sin(timeSec * 1.1) * 4;
        bodyNode = (
          <g className="pointer-events-none">
            {[
              [96, 108],
              [206, 118],
              [112, 198],
              [194, 186],
              [136, 94],
              [184, 100],
            ].map(([sx, sy], i) => (
              <circle
                key={i}
                cx={sx}
                cy={sy}
                r={i % 2 === 0 ? 1.8 : 1.1}
                fill="#e2e8f0"
                fillOpacity={0.7}
              />
            ))}
            <g transform={`translate(0 ${bob.toFixed(1)})`}>
              <circle cx={150} cy={144} r={28} fill="#e2e8f0" stroke="#94a3b8" strokeWidth={2} />
              <ellipse cx={150} cy={144} rx={19} ry={15} fill="#0f172a" stroke="#38bdf8" strokeWidth={1.6} />
              <path d="M138 139 Q146 134 156 137" fill="none" stroke="#38bdf8" strokeWidth={2} strokeLinecap="round" />
              <rect x={136} y={172} width={28} height={22} rx={9} fill="#cbd5e1" />
            </g>
            <text
              x={150}
              y={216}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9}
              fontFamily="ui-monospace, monospace"
            >
              ASTRONAUT · {timeHhMm}
            </text>
          </g>
        );
        break;
      }

      case 8: {
        // Power Monitor
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={108}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
              fontFamily="ui-monospace, monospace"
            >
              SW6224 / POWER
            </text>
            <text
              x={150}
              y={142}
              textAnchor="middle"
              fill="#34d399"
              fontSize={22}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              5.04 V
            </text>
            <text
              x={150}
              y={166}
              textAnchor="middle"
              fill="#38bdf8"
              fontSize={16}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              0.16 A
            </text>
            <text
              x={150}
              y={194}
              textAnchor="middle"
              fill="#cbd5e1"
              fontSize={9.5}
            >
              KB 94% · Knob {activeKnobBattPct ?? 86}%
            </text>
          </g>
        );
        break;
      }

      case 9: {
        // Strain Calib
        const pct = snapshot?.strainPressPct ?? 65;
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={112}
              textAnchor="middle"
              fill="#fbbf24"
              fontSize={10}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              HX711 STRAIN CAL
            </text>
            <text
              x={150}
              y={148}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={24}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {pct}%
            </text>
            <rect x={92} y={164} width={116} height={8} rx={4} fill="#1e293b" />
            <rect x={92} y={164} width={44} height={8} rx={4} fill="#fbbf24" />
            <text
              x={150}
              y={194}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9}
            >
              防抖 {snapshot?.strainDebounceMs ?? 90} ms
            </text>
          </g>
        );
        break;
      }

      case 10: {
        // Version / About
        bodyNode = (
          <g className="pointer-events-none">
            <text
              x={150}
              y={112}
              textAnchor="middle"
              fill="#38bdf8"
              fontSize={10}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              LX SMART KNOB
            </text>
            <text
              x={150}
              y={142}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={18}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              v1.1.0-B
            </text>
            <text
              x={150}
              y={166}
              textAnchor="middle"
              fill={isStandaloneRf ? "#c084fc" : "#34d399"}
              fontSize={10}
              fontFamily="ui-monospace, monospace"
            >
              {isStandaloneRf ? "LINK: ESP-NOW RF" : "LINK: UART 460800"}
            </text>
            <text
              x={150}
              y={188}
              textAnchor="middle"
              fill="#64748b"
              fontSize={9}
              fontFamily="ui-monospace, monospace"
            >
              ESP32-S3 · GC9A01
            </text>
          </g>
        );
        break;
      }

      case 11: {
        // FOC 物理番茄钟 (UI_SCR_POMODORO)
        const targetMin = Math.max(1, Math.min(60, activeFocusIdx || 25));
        const totalSec = targetMin * 60;
        const remSec = activeSubValue === 0 ? totalSec : activePomoRemSec;
        const ratio =
          activeSubValue === 3
            ? 1
            : totalSec > 0
              ? Math.max(0, Math.min(1, remSec / totalSec))
              : 0;
        const arcCirc = 2 * Math.PI * 73;
        const pomoColor =
          activeSubValue === 3
            ? "#34d399"
            : activeSubValue === 1
              ? "#f97316"
              : activeSubValue === 2
                ? "#fbbf24"
                : "#38bdf8";
        const stateText =
          activeSubValue === 3
            ? "COMPLETED!"
            : activeSubValue === 1
              ? "FOCUSING"
              : activeSubValue === 2
                ? "PAUSED"
                : "SET MINUTES";

        bodyNode = (
          <g className="pointer-events-none">
            <circle cx={150} cy={150} r={73} fill="none" stroke="#1e293b" strokeWidth={8} />
            <circle
              cx={150}
              cy={150}
              r={73}
              fill="none"
              stroke={pomoColor}
              strokeWidth={8}
              strokeDasharray={`${arcCirc * ratio} ${arcCirc}`}
              transform="rotate(-90 150 150)"
              strokeLinecap="round"
            />
            <text
              x={150}
              y={118}
              textAnchor="middle"
              fill={pomoColor}
              fontSize={10}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              🍅 {stateText}
            </text>
            <text
              x={150}
              y={162}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={32}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {formatMmSs(remSec)}
            </text>
            <text
              x={150}
              y={186}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
              fontFamily="ui-monospace, monospace"
            >
              TARGET {targetMin} MIN
            </text>
            <text
              x={150}
              y={208}
              textAnchor="middle"
              fill="#64748b"
              fontSize={8.5}
            >
              {activeSubValue === 0
                ? "拧动选 1~60分 · 短按开始"
                : activeSubValue === 1
                  ? "短按暂停 · 长按后台运行"
                  : "短按继续 / 重置"}
            </text>
          </g>
        );
        break;
      }

      case 12: {
        // SNTP 网络时钟 & 桌搭双电量 HUD (UI_SCR_CLOCK)
        const secRatio = timeSec / 60;
        const arcCirc = 2 * Math.PI * 78;
        if (activeFocusIdx === 1) {
          bodyNode = (
            <g className="pointer-events-none">
              <circle cx={150} cy={150} r={78} fill="none" stroke="#1e293b" strokeWidth={4} />
              <circle
                cx={150}
                cy={150}
                r={78}
                fill="none"
                stroke="#22d3ee"
                strokeWidth={4}
                strokeDasharray={`${arcCirc * secRatio} ${arcCirc}`}
                transform="rotate(-90 150 150)"
                strokeLinecap="round"
              />
              <text
                x={150}
                y={114}
                textAnchor="middle"
                fill="#22d3ee"
                fontSize={10}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                DESK HUD · {timeHhMm}
              </text>
              <text
                x={150}
                y={144}
                textAnchor="middle"
                fill="#f8fafc"
                fontSize={15}
                fontWeight={700}
                fontFamily="ui-monospace, monospace"
              >
                KB 94%  |  KNOB {activeKnobBattPct ?? 86}%
              </text>
              <rect x={90} y={156} width={54} height={6} rx={3} fill="#1e293b" />
              <rect x={90} y={156} width={50} height={6} rx={3} fill="#34d399" />
              <rect x={156} y={156} width={54} height={6} rx={3} fill="#1e293b" />
              <rect
                x={156}
                y={156}
                width={Math.round(((activeKnobBattPct ?? 86) / 100) * 54)}
                height={6}
                rx={3}
                fill="#38bdf8"
              />
              <text
                x={150}
                y={186}
                textAnchor="middle"
                fill="#cbd5e1"
                fontSize={11}
                fontFamily="ui-monospace, monospace"
              >
                KEYS 4,280
              </text>
              <text
                x={150}
                y={208}
                textAnchor="middle"
                fill="#64748b"
                fontSize={8.5}
              >
                旋转切换数字时钟
              </text>
            </g>
          );
        } else {
          bodyNode = (
            <g className="pointer-events-none">
              <circle cx={150} cy={150} r={78} fill="none" stroke="#1e293b" strokeWidth={5} />
              <circle
                cx={150}
                cy={150}
                r={78}
                fill="none"
                stroke="#22d3ee"
                strokeWidth={5}
                strokeDasharray={`${arcCirc * secRatio} ${arcCirc}`}
                transform="rotate(-90 150 150)"
                strokeLinecap="round"
              />
              <text
                x={150}
                y={114}
                textAnchor="middle"
                fill="#22d3ee"
                fontSize={9.5}
                fontFamily="ui-monospace, monospace"
              >
                SNTP · UTC+8
              </text>
              <text
                x={150}
                y={160}
                textAnchor="middle"
                fill="#f8fafc"
                fontSize={34}
                fontWeight={800}
                fontFamily="ui-monospace, monospace"
              >
                {timeHhMm}
              </text>
              <text
                x={150}
                y={182}
                textAnchor="middle"
                fill="#94a3b8"
                fontSize={11}
                fontFamily="ui-monospace, monospace"
              >
                :{String(timeSec).padStart(2, "0")} · {dateStr}
              </text>
              <text
                x={150}
                y={206}
                textAnchor="middle"
                fill="#64748b"
                fontSize={8.5}
              >
                旋转切双电量桌搭 HUD
              </text>
            </g>
          );
        }
        break;
      }

      case 14: {
        // Surface Dial Overlay
        bodyNode = (
          <g className="pointer-events-none">
            <circle
              cx={150}
              cy={150}
              r={72}
              fill="none"
              stroke="#818cf8"
              strokeWidth={3}
              strokeDasharray="4 4"
            />
            <text
              x={150}
              y={118}
              textAnchor="middle"
              fill="#a5b4fc"
              fontSize={10}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              SURFACE DIAL
            </text>
            <text
              x={150}
              y={156}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={26}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {normalizedDeg.toFixed(0)}°
            </text>
            <text
              x={150}
              y={182}
              textAnchor="middle"
              fill="#94a3b8"
              fontSize={9.5}
            >
              3° 细腻棘轮 · Win11 径向菜单
            </text>
          </g>
        );
        break;
      }

      case 13:
      default: {
        // Custom HID Mode Overlay
        const color = simHoldDown ? "#fbbf24" : "#34d399";
        bodyNode = (
          <g className="pointer-events-none">
            <circle
              cx={150}
              cy={150}
              r={74}
              fill="none"
              stroke={color}
              strokeOpacity={0.35}
              strokeWidth={3}
            />
            <text
              x={150}
              y={114}
              textAnchor="middle"
              fill={color}
              fontSize={10}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              {simHoldDown
                ? `HOLD LAYER #${activePresetIdx + 1}`
                : `CUSTOM #${activePresetIdx + 1}`}
            </text>
            <text
              x={150}
              y={138}
              textAnchor="middle"
              fill="#f8fafc"
              fontSize={17}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {activePresetName}
            </text>
            <text
              x={150}
              y={170}
              textAnchor="middle"
              fill="#e2e8f0"
              fontSize={26}
              fontWeight={800}
              fontFamily="ui-monospace, monospace"
            >
              {displayStepCounter >= 0 ? `+${displayStepCounter}` : displayStepCounter}
            </text>
            <text
              x={150}
              y={196}
              textAnchor="middle"
              fill="#64748b"
              fontSize={9}
              fontFamily="ui-monospace, monospace"
            >
              {normalizedDeg.toFixed(1)}° · {liveProfileShortLabel}
            </text>
          </g>
        );
        break;
      }
    }

    // 顶部迷你状态胶囊（离座 RF + 后台番茄钟 + 旋钮电量）
    const topPillText = [
      isStandaloneRf ? "RF" : null,
      isPomoRunning && activeScreenId !== 11 ? `🍅${formatMmSs(activePomoRemSec)}` : null,
      activeKnobBattPct !== null ? `${activeKnobBattPct}%` : null,
    ]
      .filter(Boolean)
      .join(" · ");

    // 全局物理通知弹窗浮层 (UI_OVERLAY_NOTIFY)
    const notifyOverlay = activeNotifyCard ? (() => {
      const nc = activeNotifyCard;
      const color = rgbCss(nc.r, nc.g, nc.b);
      const totalMs = Math.max(1000, nc.durationSecs * 1000);
      const ratio = isSim ? Math.max(0, Math.min(1, sim.notifyRemainMs / totalMs)) : 0.75;
      const circ = 2 * Math.PI * 86;
      const iconMeta = NOTIFY_ICON_LABELS[nc.iconId] ?? NOTIFY_ICON_LABELS[1];
      return (
        <g className="pointer-events-none">
          <circle cx={150} cy={150} r={95} fill="#04070f" fillOpacity={0.95} />
          <circle cx={150} cy={150} r={86} fill="none" stroke="#1e293b" strokeWidth={6} />
          <circle
            cx={150}
            cy={150}
            r={86}
            fill="none"
            stroke={color}
            strokeWidth={6}
            strokeDasharray={`${circ * ratio} ${circ}`}
            transform="rotate(-90 150 150)"
            strokeLinecap="round"
          />
          <rect
            x={106}
            y={88}
            width={88}
            height={20}
            rx={10}
            fill={color}
            fillOpacity={0.22}
            stroke={color}
            strokeWidth={1}
          />
          <text
            x={150}
            y={101.5}
            textAnchor="middle"
            fill={color}
            fontSize={9}
            fontWeight={700}
            fontFamily="ui-monospace, monospace"
          >
            {iconMeta.glyph} {iconMeta.tag}
          </text>
          <text
            x={150}
            y={140}
            textAnchor="middle"
            fill="#f8fafc"
            fontSize={16}
            fontWeight={800}
          >
            {nc.title.slice(0, 18)}
          </text>
          <text
            x={150}
            y={162}
            textAnchor="middle"
            fill="#cbd5e1"
            fontSize={10.5}
          >
            {(nc.body || "Physical Notification").slice(0, 26)}
          </text>
          <text
            x={150}
            y={192}
            textAnchor="middle"
            fill={color}
            fontSize={8.5}
            fontFamily="ui-monospace, monospace"
          >
            FOC PULSE LV.{nc.pulseLevel}
          </text>
          <text
            x={150}
            y={212}
            textAnchor="middle"
            fill="#94a3b8"
            fontSize={8.5}
          >
            点击圆屏 / 短按关闭
          </text>
        </g>
      );
    })() : null;

    return (
      <g>
        {bodyNode}
        {topPillText && !activeNotifyCard && (
          <g className="pointer-events-none">
            <rect
              x={102}
              y={66}
              width={96}
              height={17}
              rx={8.5}
              fill="#0f172a"
              fillOpacity={0.9}
              stroke={isStandaloneRf ? "#a855f7" : "#334155"}
              strokeWidth={1}
            />
            <text
              x={150}
              y={77.5}
              textAnchor="middle"
              fill={isStandaloneRf ? "#d8b4fe" : "#94a3b8"}
              fontSize={8.5}
              fontWeight={700}
              fontFamily="ui-monospace, monospace"
            >
              {topPillText}
            </text>
          </g>
        )}
        {notifyOverlay}
        {isScreenDim && !activeNotifyCard && (
          <circle
            cx={150}
            cy={150}
            r={96}
            fill="#000000"
            fillOpacity={0.58}
            className="pointer-events-none"
          />
        )}
      </g>
    );
  };

  return (
    <div className="space-y-4">
      {/* 顶部模式切换：交互模拟器 vs 实物双向镜像 */}
      <div className="space-y-2">
        <SegmentedControl
          fullWidth
          size="sm"
          ariaLabel="旋钮圆屏镜像模式"
          value={mirrorMode}
          options={MODE_OPTIONS}
          onValueChange={(next) => {
            userToggledModeRef.current = true;
            setMirrorMode(next);
          }}
        />
        <div className="flex flex-wrap items-center justify-between gap-1.5 text-[11px] text-muted-foreground">
          <span className="inline-flex items-center gap-1">
            {isSim ? (
              <>
                <Sparkles className="h-3 w-3 text-primary" />
                无需接硬件，1:1 运行 Phase B 固件界面状态机
              </>
            ) : hwOnline ? (
              <>
                <CheckCircle2 className="h-3 w-3 text-emerald-500" />
                实物旋钮在线，90ms 实时同步 0x53 圆屏镜像
              </>
            ) : (
              <>
                <Radio className="h-3 w-3 text-amber-500" />
                实物旋钮未在线（可切回「交互模拟器」离线调试）
              </>
            )}
          </span>
          {activeKnobBattPct !== null && (
            <Badge variant="outline" className="font-mono text-[10px]">
              Knob {activeKnobBattPct}%
            </Badge>
          )}
        </div>
      </div>

      {/* 1:1 240×240 GC9A01 圆屏 + 50 颗 RGB 外环 + CNC 金属滚花转盘 */}
      <div
        className={`relative mx-auto flex max-w-[300px] flex-col items-center justify-center select-none transition-transform duration-75 ${
          hapticShake ? "scale-[0.985] rotate-[1.2deg]" : ""
        }`}
        onWheel={(e) => {
          e.preventDefault();
          wheelResidueRef.current += -e.deltaY;
          if (Math.abs(wheelResidueRef.current) < 85) return;
          const dir = wheelResidueRef.current > 0 ? 1 : -1;
          wheelResidueRef.current = 0;
          handleSteps(dir);
        }}
      >
        <svg
          ref={svgRef}
          viewBox="0 0 300 300"
          className="h-[288px] w-[288px] drop-shadow-lg"
          aria-label="1:1 虚拟旋钮 240x240 圆屏模拟器"
        >
          <defs>
            <radialGradient id="lx-phaseb-metal" cx="34%" cy="28%" r="72%">
              <stop offset="0%" stopColor="#334155" />
              <stop offset="56%" stopColor="#1e293b" />
              <stop offset="100%" stopColor="#090d16" />
            </radialGradient>
            <clipPath id="lx-phaseb-lcd-clip">
              <circle cx={150} cy={150} r={96} />
            </clipPath>
          </defs>

          {/* 50 颗 WS2812 外围 RGB 氛围灯珠 */}
          <circle cx={150} cy={150} r={142} fill="#070b14" stroke="#1e293b" strokeWidth={1.5} />
          {Array.from({ length: 50 }, (_, idx) => {
            const rad = (((idx * 360) / 50 - 90) * Math.PI) / 180;
            const x = 150 + 137 * Math.cos(rad);
            const y = 150 + 137 * Math.sin(rad);
            const lit = !isScreenSleep && (isScreenDim ? idx % 2 === 0 : true);
            return (
              <circle
                key={idx}
                cx={x}
                cy={y}
                r={lit ? 2.4 : 1.5}
                fill={lit ? ringAccentColor : "#1e293b"}
                fillOpacity={isScreenDim ? 0.35 : 0.85}
              />
            );
          })}

          {/* 可拖拽 CNC 金属滚花环 */}
          <circle
            cx={150}
            cy={150}
            r={127}
            fill="url(#lx-phaseb-metal)"
            stroke={draggingWheel ? ringAccentColor : "#475569"}
            strokeWidth={draggingWheel ? 2.5 : 1.5}
            className="cursor-grab active:cursor-grabbing"
            onPointerDown={handlePointerDown}
            onPointerMove={handlePointerMove}
            onPointerUp={handlePointerUp}
            onPointerCancel={handlePointerUp}
          />

          {/* 36 道滚花刻度 + 实时轴角定位灯 */}
          <g
            transform={`rotate(${displayAngleDeg.toFixed(2)} 150 150)`}
            className="pointer-events-none"
          >
            {Array.from({ length: 36 }, (_, idx) => {
              const rad = ((idx * 10 - 90) * Math.PI) / 180;
              const x1 = 150 + 112 * Math.cos(rad);
              const y1 = 150 + 112 * Math.sin(rad);
              const x2 = 150 + 122 * Math.cos(rad);
              const y2 = 150 + 122 * Math.sin(rad);
              return (
                <line
                  key={idx}
                  x1={x1}
                  y1={y1}
                  x2={x2}
                  y2={y2}
                  stroke={idx === 0 ? ringAccentColor : idx % 3 === 0 ? "#94a3b8" : "#475569"}
                  strokeWidth={idx === 0 ? 3.2 : idx % 3 === 0 ? 1.5 : 0.9}
                  strokeLinecap="round"
                />
              );
            })}
            <circle cx={150} cy={43} r={4} fill={ringAccentColor} />
          </g>

          {/* 1:1 GC9A01 240×240 纯黑圆屏玻璃面 */}
          <circle
            cx={150}
            cy={150}
            r={97}
            fill="#050811"
            stroke="#1e293b"
            strokeWidth={2}
            className="cursor-pointer"
            onPointerDown={handlePointerDown}
            onPointerMove={handlePointerMove}
            onPointerUp={handlePointerUp}
            onPointerCancel={handlePointerUp}
          />

          <g clipPath="url(#lx-phaseb-lcd-clip)">{renderRoundScreenContent()}</g>
        </svg>
      </div>

      {/* 核心物理交互按键组：左转 / 短按 / 长按返回 / 右转 */}
      <div className="grid grid-cols-5 gap-1.5">
        <Button
          type="button"
          variant="outline"
          size="sm"
          onClick={() => handleSteps(-1)}
        >
          <RotateCcw className="mr-1 h-3.5 w-3.5" />
          左转
        </Button>
        <Button
          type="button"
          variant="default"
          size="sm"
          onClick={() => handlePress(false)}
        >
          短按确认
        </Button>
        <Button
          type="button"
          variant="secondary"
          size="sm"
          onClick={() => handlePress(true)}
        >
          长按返回
        </Button>
        <Button
          type="button"
          variant="outline"
          size="sm"
          onClick={() => handleSteps(1)}
        >
          右转
          <RotateCw className="ml-1 h-3.5 w-3.5" />
        </Button>
        <Button
          type="button"
          variant={simHoldDown ? "default" : "outline"}
          size="sm"
          onClick={onToggleSimHoldDown}
        >
          {simHoldDown ? "二层:开" : "按住二层"}
        </Button>
      </div>

      {/* 快捷页面直达条（点击直接跳页并反向驱动实体旋钮） */}
      <div className="space-y-2 rounded-xl border border-border/75 bg-muted/20 p-3">
        <div className="flex items-center justify-between text-xs">
          <span className="inline-flex items-center gap-1.5 font-semibold">
            <Disc3 className="h-3.5 w-3.5 text-primary" />
            圆屏页面直达（双向同步）
          </span>
          <span className="font-mono text-[10px] text-muted-foreground">
            SCR #{activeScreenId} · FOCUS {activeFocusIdx}
          </span>
        </div>
        <div className="flex flex-wrap gap-1.5">
          {QUICK_SCREENS.map((s) => (
            <Button
              key={s.id}
              type="button"
              size="sm"
              variant={activeScreenId === s.id ? "default" : "outline"}
              className="h-7 px-2 text-[11px]"
              onClick={() => handleJumpScreen(s.id)}
            >
              {s.label}
            </Button>
          ))}
        </div>
      </div>

      {/* Phase B 番茄钟 & 离座低功耗调试台 */}
      <div className="grid grid-cols-1 gap-3 rounded-xl border border-border/75 bg-muted/20 p-3">
        <div className="space-y-2">
          <div className="flex flex-wrap items-center justify-between gap-1.5 text-xs">
            <span className="inline-flex items-center gap-1.5 font-semibold">
              <Timer className="h-3.5 w-3.5 text-orange-500" />
              FOC 物理番茄钟控制
            </span>
            <Badge
              variant={
                isPomoRunning
                  ? "warning"
                  : activeScreenId === 11 && activeSubValue === 3
                    ? "success"
                    : "outline"
              }
              className="font-mono text-[10px]"
            >
              {formatMmSs(activePomoRemSec)}
            </Badge>
          </div>
          <div className="flex flex-wrap gap-1.5">
            <Button
              type="button"
              size="sm"
              variant="default"
              className="h-7 px-2 text-[11px]"
              onClick={() => handlePomodoro(1, isSim ? sim.pomoTargetMin : 25)}
            >
              <Play className="mr-1 h-3 w-3" />
              开始
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              className="h-7 px-2 text-[11px]"
              onClick={() => handlePomodoro(2)}
            >
              <Pause className="mr-1 h-3 w-3" />
              暂停
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              className="h-7 px-2 text-[11px]"
              onClick={() => handlePomodoro(0, 25)}
            >
              重置 25m
            </Button>
            {isSim && (
              <Button
                type="button"
                size="sm"
                variant="secondary"
                className="h-7 px-2 text-[11px]"
                onClick={() => handlePomodoro(1, 1, 8)}
              >
                <Zap className="mr-1 h-3 w-3 text-orange-500" />
                8秒极速完成演示
              </Button>
            )}
          </div>
        </div>

        {/* 物理通知中心测试器 */}
        <div className="space-y-2 border-t border-border/60 pt-2.5">
          <div className="flex flex-wrap items-center justify-between gap-1.5 text-xs">
            <span className="inline-flex items-center gap-1.5 font-semibold">
              <BellRing className="h-3.5 w-3.5 text-primary" />
              物理通知卡片推送 (0x89)
            </span>
            {activeNotifyCard && (
              <Button
                type="button"
                size="sm"
                variant="destructive"
                className="h-6 px-2 text-[10px]"
                onClick={handleDismissNotify}
              >
                关闭通知卡
              </Button>
            )}
          </div>
          <div className="flex flex-wrap gap-1">
            {NOTIFY_PRESETS.map((np) => (
              <Button
                key={np.label}
                type="button"
                size="sm"
                variant="outline"
                className="h-7 px-2 text-[11px]"
                onClick={() => handlePushNotify(np)}
              >
                {np.label}
              </Button>
            ))}
          </div>
          <div className="grid grid-cols-12 gap-1.5">
            <div className="col-span-2">
              <input
                type="color"
                aria-label="通知卡主色"
                value={notifyColorHex}
                onChange={(e) => setNotifyColorHex(e.target.value)}
                className="h-8 w-full cursor-pointer rounded-lg border border-border bg-background p-0.5"
              />
            </div>
            <div className="col-span-4">
              <Input
                value={notifyTitleInput}
                maxLength={23}
                onChange={(e) => setNotifyTitleInput(e.target.value)}
                placeholder="标题"
                className="h-8 text-xs"
              />
            </div>
            <div className="col-span-4">
              <Input
                value={notifyBodyInput}
                maxLength={47}
                onChange={(e) => setNotifyBodyInput(e.target.value)}
                placeholder="正文"
                className="h-8 text-xs"
              />
            </div>
            <div className="col-span-2">
              <Button
                type="button"
                size="sm"
                className="h-8 w-full px-1 text-[11px]"
                onClick={() => {
                  const clean = notifyColorHex.replace(/^#/, "");
                  const r = parseInt(clean.slice(0, 2), 16) || 52;
                  const g = parseInt(clean.slice(2, 4), 16) || 211;
                  const b = parseInt(clean.slice(4, 6), 16) || 153;
                  handlePushNotify({
                    iconId: notifyIconInput,
                    r,
                    g,
                    b,
                    pulseLevel: 2,
                    durationSecs: 8,
                    title: notifyTitleInput.trim() || "LX Notify",
                    body: notifyBodyInput.trim() || "Pushed from desktop",
                  });
                }}
              >
                推送
              </Button>
            </div>
          </div>
          <div className="flex items-center gap-1 text-[10px] text-muted-foreground">
            <span>图标：</span>
            {([1, 2, 3, 4, 5] as const).map((id) => (
              <button
                key={id}
                type="button"
                onClick={() => setNotifyIconInput(id)}
                className={`rounded px-1.5 py-0.5 font-mono transition ${
                  notifyIconInput === id
                    ? "bg-primary text-primary-foreground"
                    : "bg-muted hover:bg-muted/80"
                }`}
              >
                {NOTIFY_ICON_LABELS[id].glyph}
              </button>
            ))}
          </div>
        </div>

        {/* 离座低功耗模拟开关（仅模拟器模式下显示直接状态触发器） */}
        {isSim && (
          <div className="space-y-2 border-t border-border/60 pt-2.5">
            <div className="flex flex-wrap items-center justify-between gap-1.5 text-xs">
              <span className="inline-flex items-center gap-1.5 font-semibold">
                <Radio className="h-3.5 w-3.5 text-purple-400" />
                离座 2.4G RF & 低功耗省电模拟
              </span>
              <span className="font-mono text-[10px] text-muted-foreground">
                {sim.standaloneRf
                  ? `空闲 ${sim.idleSeconds}s · ${sim.powerState.toUpperCase()}`
                  : "底座 UART 供电"}
              </span>
            </div>
            <div className="flex flex-wrap gap-1.5">
              <Button
                type="button"
                size="sm"
                variant={sim.standaloneRf ? "default" : "outline"}
                className="h-7 px-2 text-[11px]"
                onClick={() =>
                  setSim((prev) => ({
                    ...prev,
                    standaloneRf: !prev.standaloneRf,
                    powerState: "active",
                    idleSeconds: 0,
                    simLog: !prev.standaloneRf
                      ? "📡 模拟拔下旋钮：切入离座 ESP-NOW 电池模式（30s 半暗 / 60s 息屏）"
                      : "🔌 模拟放回底座：恢复有线 UART 供电与常亮",
                  }))
                }
              >
                <Wifi className="mr-1 h-3 w-3" />
                {sim.standaloneRf ? "离座 RF: 开" : "模拟离座 RF"}
              </Button>
              <Button
                type="button"
                size="sm"
                variant={sim.powerState === "active" ? "secondary" : "outline"}
                className="h-7 px-2 text-[11px]"
                onClick={() =>
                  setSim((prev) => ({
                    ...prev,
                    powerState: "active",
                    idleSeconds: 0,
                    simLog: "☀ 已唤醒旋钮屏幕",
                  }))
                }
              >
                <Sun className="mr-1 h-3 w-3" />
                常亮
              </Button>
              <Button
                type="button"
                size="sm"
                variant={sim.powerState === "dim" ? "secondary" : "outline"}
                className="h-7 px-2 text-[11px]"
                onClick={() =>
                  setSim((prev) => ({
                    ...prev,
                    standaloneRf: true,
                    powerState: "dim",
                    idleSeconds: 30,
                    simLog: "🔅 预览 30s 离座半暗护眼状态",
                  }))
                }
              >
                30s 半暗
              </Button>
              <Button
                type="button"
                size="sm"
                variant={sim.powerState === "sleep" ? "secondary" : "outline"}
                className="h-7 px-2 text-[11px]"
                onClick={() =>
                  setSim((prev) => ({
                    ...prev,
                    standaloneRf: true,
                    powerState: "sleep",
                    idleSeconds: 60,
                    simLog: "🌙 预览 60s 息屏 + FOC 休眠（旋转/点击/推送通知可瞬醒）",
                  }))
                }
              >
                <Moon className="mr-1 h-3 w-3" />
                60s 息屏
              </Button>
            </div>
          </div>
        )}
      </div>

      {/* 模拟器 / 硬件实时事件流条 */}
      <div className="flex items-center justify-between gap-2 rounded-lg bg-muted/40 px-3 py-2 font-mono text-[11px] text-muted-foreground">
        <span className="truncate">
          {isSim ? sim.simLog : (snapshot?.lastAction ?? "硬件镜像就绪")}
        </span>
        <span className="shrink-0 text-[10px] text-foreground/70">
          {activeScreenId === 6 ? (
            <Gauge className="inline h-3 w-3" />
          ) : activeScreenId === 12 ? (
            <Clock className="inline h-3 w-3" />
          ) : activeScreenId === 4 ? (
            activeSubValue === 1 ? (
              <VolumeX className="inline h-3 w-3 text-rose-400" />
            ) : (
              <Volume2 className="inline h-3 w-3 text-emerald-400" />
            )
          ) : activeScreenId === 10 ? (
            <Cpu className="inline h-3 w-3" />
          ) : (
            <SlidersHorizontal className="inline h-3 w-3" />
          )}
        </span>
      </div>
    </div>
  );
}
