import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import { Link } from "@tanstack/react-router";
import { listen } from "@tauri-apps/api/event";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  FormField,
  Input,
  PageHeader,
  SegmentedControl,
  SelectMenu,
  Switch,
  useToast,
  type SegmentedOption,
  type SelectMenuOption,
} from "@nayaccr/ui";
import {
  AlertTriangle,
  Disc3,
  HardDriveDownload,
  Keyboard,
  Mouse,
  Music2,
  RefreshCw,
  RotateCcw,
  RotateCw,
  Save,
  Sparkles,
  Volume2,
  Zap,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import {
  KNOB_HAPTIC_PROFILES,
  isTauriRuntime,
  knobExecuteAction,
  knobGetState,
  knobPollTelemetry,
  knobReadConfig,
  knobSaveConfig,
  type KnobActionKind,
  type KnobBinding,
  type KnobConfig,
  type KnobPreset,
  type KnobRealtimeEvent,
  type KnobStateSnapshot,
} from "@/lib/tauri";

type TriggerFieldKey = "cw" | "ccw" | "click" | "holdCw" | "holdCcw";

const TRIGGER_META: ReadonlyArray<{
  key: TriggerFieldKey;
  title: string;
  badge: string;
  hint: string;
}> = [
  { key: "cw", title: "顺时针旋转", badge: "↻ CW", hint: "常规向右拧动一格触发" },
  { key: "ccw", title: "逆时针旋转", badge: "↺ CCW", hint: "常规向左拧动一格触发" },
  { key: "click", title: "短按旋钮", badge: "● Click", hint: "垂直按下并松开（未旋转时）触发" },
  {
    key: "holdCw",
    title: "按住 + 顺时针（二层）",
    badge: "⬇+↻ Hold CW",
    hint: "按下旋钮不放并向右拧（设为无动作时继承常规顺时针）",
  },
  {
    key: "holdCcw",
    title: "按住 + 逆时针（二层）",
    badge: "⬇+↺ Hold CCW",
    hint: "按下旋钮不放并向左拧（设为无动作时继承常规逆时针）",
  },
];

const ACTION_KIND_OPTIONS: ReadonlyArray<SegmentedOption<KnobActionKind>> = [
  { value: "key", label: "键盘按键" },
  { value: "consumer", label: "多媒体" },
  { value: "mouse", label: "滚轮/鼠标" },
  { value: "builtin", label: "硬件联动" },
  { value: "none", label: "无动作" },
];

const STRAIN_PRESETS: ReadonlyArray<{
  label: string;
  pressPct: number;
  debounceMs: number;
}> = [
  { label: "极轻 30%", pressPct: 30, debounceMs: 60 },
  { label: "轻盈 50%", pressPct: 50, debounceMs: 80 },
  { label: "均衡 65%", pressPct: 65, debounceMs: 90 },
  { label: "标准 100%", pressPct: 100, debounceMs: 120 },
  { label: "原版 125%", pressPct: 125, debounceMs: 200 },
];

const DOM_CODE_TO_HID: Record<string, { hid: number; label: string }> = {
  KeyA: { hid: 0x04, label: "A" },
  KeyB: { hid: 0x05, label: "B" },
  KeyC: { hid: 0x06, label: "C" },
  KeyD: { hid: 0x07, label: "D" },
  KeyE: { hid: 0x08, label: "E" },
  KeyF: { hid: 0x09, label: "F" },
  KeyG: { hid: 0x0a, label: "G" },
  KeyH: { hid: 0x0b, label: "H" },
  KeyI: { hid: 0x0c, label: "I" },
  KeyJ: { hid: 0x0d, label: "J" },
  KeyK: { hid: 0x0e, label: "K" },
  KeyL: { hid: 0x0f, label: "L" },
  KeyM: { hid: 0x10, label: "M" },
  KeyN: { hid: 0x11, label: "N" },
  KeyO: { hid: 0x12, label: "O" },
  KeyP: { hid: 0x13, label: "P" },
  KeyQ: { hid: 0x14, label: "Q" },
  KeyR: { hid: 0x15, label: "R" },
  KeyS: { hid: 0x16, label: "S" },
  KeyT: { hid: 0x17, label: "T" },
  KeyU: { hid: 0x18, label: "U" },
  KeyV: { hid: 0x19, label: "V" },
  KeyW: { hid: 0x1a, label: "W" },
  KeyX: { hid: 0x1b, label: "X" },
  KeyY: { hid: 0x1c, label: "Y" },
  KeyZ: { hid: 0x1d, label: "Z" },
  Digit1: { hid: 0x1e, label: "1" },
  Digit2: { hid: 0x1f, label: "2" },
  Digit3: { hid: 0x20, label: "3" },
  Digit4: { hid: 0x21, label: "4" },
  Digit5: { hid: 0x22, label: "5" },
  Digit6: { hid: 0x23, label: "6" },
  Digit7: { hid: 0x24, label: "7" },
  Digit8: { hid: 0x25, label: "8" },
  Digit9: { hid: 0x26, label: "9" },
  Digit0: { hid: 0x27, label: "0" },
  Enter: { hid: 0x28, label: "Enter" },
  Escape: { hid: 0x29, label: "Esc" },
  Backspace: { hid: 0x2a, label: "Backspace" },
  Tab: { hid: 0x2b, label: "Tab" },
  Space: { hid: 0x2c, label: "Space" },
  Minus: { hid: 0x2d, label: "-" },
  Equal: { hid: 0x2e, label: "=" },
  BracketLeft: { hid: 0x2f, label: "[" },
  BracketRight: { hid: 0x30, label: "]" },
  Backslash: { hid: 0x31, label: "\\" },
  Semicolon: { hid: 0x33, label: ";" },
  Quote: { hid: 0x34, label: "'" },
  Backquote: { hid: 0x35, label: "`" },
  Comma: { hid: 0x36, label: "," },
  Period: { hid: 0x37, label: "." },
  Slash: { hid: 0x38, label: "/" },
  CapsLock: { hid: 0x39, label: "CapsLock" },
  F1: { hid: 0x3a, label: "F1" },
  F2: { hid: 0x3b, label: "F2" },
  F3: { hid: 0x3c, label: "F3" },
  F4: { hid: 0x3d, label: "F4" },
  F5: { hid: 0x3e, label: "F5" },
  F6: { hid: 0x3f, label: "F6" },
  F7: { hid: 0x40, label: "F7" },
  F8: { hid: 0x41, label: "F8" },
  F9: { hid: 0x42, label: "F9" },
  F10: { hid: 0x43, label: "F10" },
  F11: { hid: 0x44, label: "F11" },
  F12: { hid: 0x45, label: "F12" },
  F13: { hid: 0x68, label: "F13" },
  F14: { hid: 0x69, label: "F14" },
  F15: { hid: 0x6a, label: "F15" },
  F16: { hid: 0x6b, label: "F16" },
  F17: { hid: 0x6c, label: "F17" },
  F18: { hid: 0x6d, label: "F18" },
  F19: { hid: 0x6e, label: "F19" },
  F20: { hid: 0x6f, label: "F20" },
  F21: { hid: 0x70, label: "F21" },
  F22: { hid: 0x71, label: "F22" },
  F23: { hid: 0x72, label: "F23" },
  F24: { hid: 0x73, label: "F24" },
  PrintScreen: { hid: 0x46, label: "PrtSc" },
  Insert: { hid: 0x49, label: "Insert" },
  Home: { hid: 0x4a, label: "Home" },
  PageUp: { hid: 0x4b, label: "PageUp" },
  Delete: { hid: 0x4c, label: "Delete" },
  End: { hid: 0x4d, label: "End" },
  PageDown: { hid: 0x4e, label: "PageDown" },
  ArrowRight: { hid: 0x4f, label: "→ 右方向" },
  ArrowLeft: { hid: 0x50, label: "← 左方向" },
  ArrowDown: { hid: 0x51, label: "↓ 下方向" },
  ArrowUp: { hid: 0x52, label: "↑ 上方向" },
  NumpadDivide: { hid: 0x54, label: "Num /" },
  NumpadMultiply: { hid: 0x55, label: "Num *" },
  NumpadSubtract: { hid: 0x56, label: "Num -" },
  NumpadAdd: { hid: 0x57, label: "Num +" },
  NumpadEnter: { hid: 0x58, label: "Num Enter" },
  Numpad1: { hid: 0x59, label: "Num 1" },
  Numpad2: { hid: 0x5a, label: "Num 2" },
  Numpad3: { hid: 0x5b, label: "Num 3" },
  Numpad4: { hid: 0x5c, label: "Num 4" },
  Numpad5: { hid: 0x5d, label: "Num 5" },
  Numpad6: { hid: 0x5e, label: "Num 6" },
  Numpad7: { hid: 0x5f, label: "Num 7" },
  Numpad8: { hid: 0x60, label: "Num 8" },
  Numpad9: { hid: 0x61, label: "Num 9" },
  Numpad0: { hid: 0x62, label: "Num 0" },
};

const HID_KEY_OPTIONS: SelectMenuOption<string>[] = Object.values(DOM_CODE_TO_HID).map((item) => ({
  value: String(item.hid),
  label: `${item.label} (0x${item.hid.toString(16).toUpperCase().padStart(2, "0")})`,
}));

const CONSUMER_OPTIONS: ReadonlyArray<{ usage: number; label: string }> = [
  { usage: 0x00e9, label: "系统音量 + (Volume Up)" },
  { usage: 0x00ea, label: "系统音量 - (Volume Down)" },
  { usage: 0x00e2, label: "系统静音切换 (Mute)" },
  { usage: 0x00cd, label: "媒体播放 / 暂停 (Play/Pause)" },
  { usage: 0x00b5, label: "下一曲 (Next Track)" },
  { usage: 0x00b6, label: "上一曲 (Previous Track)" },
  { usage: 0x00b7, label: "停止播放 (Stop)" },
  { usage: 0x006f, label: "屏幕亮度 + (Brightness Up)" },
  { usage: 0x0070, label: "屏幕亮度 - (Brightness Down)" },
  { usage: 0x0192, label: "启动计算器 (Calculator)" },
  { usage: 0x0224, label: "浏览器后退 (Browser Back)" },
  { usage: 0x0225, label: "浏览器前进 (Browser Forward)" },
];

const BUILTIN_OPTIONS: ReadonlyArray<{ op: number; label: string }> = [
  { op: 7, label: "循环切换下一组旋钮预设 (#1→#4)" },
  { op: 9, label: "电脑系统音量 +1%（CoreAudio 真无极精细微调）" },
  { op: 10, label: "电脑系统音量 -1%（CoreAudio 真无极精细微调）" },
  { op: 1, label: "键盘背光亮度 +" },
  { op: 2, label: "键盘背光亮度 -" },
  { op: 3, label: "键盘背光色相顺时针偏移" },
  { op: 4, label: "键盘背光色相逆时针偏移" },
  { op: 5, label: "切换下一个键盘 RGB 灯效模式" },
  { op: 6, label: "切换键盘语音音频静音" },
  { op: 8, label: "旋钮圆屏闪现电压/电流电量页" },
];

function emptyBinding(kind: KnobActionKind = "none"): KnobBinding {
  return {
    kind,
    modifier: 0,
    keycode: kind === "key" ? 0x4f : 0,
    pulses: 1,
    consumerUsage: kind === "consumer" ? 0x00e9 : 0,
    mouseSubkind: 0,
    mouseAmount: kind === "mouse" ? -2 : 0,
    builtinOp: kind === "builtin" ? 7 : 0,
  };
}

const SCENE_TEMPLATES: ReadonlyArray<{
  label: string;
  preset: KnobPreset;
}> = [
  {
    label: "🎵 媒体与音量",
    preset: {
      name: "MEDIA",
      hapticProfile: 7,
      stepMultiplier: 1,
      cw: { ...emptyBinding("consumer"), consumerUsage: 0x00e9 },
      ccw: { ...emptyBinding("consumer"), consumerUsage: 0x00ea },
      click: { ...emptyBinding("consumer"), consumerUsage: 0x00cd },
      holdCw: { ...emptyBinding("consumer"), consumerUsage: 0x00b5 },
      holdCcw: { ...emptyBinding("consumer"), consumerUsage: 0x00b6 },
    },
  },
  {
    label: "🎬 剪辑逐帧飞梭",
    preset: {
      name: "TIMELINE",
      hapticProfile: 4,
      stepMultiplier: 1,
      cw: { ...emptyBinding("key"), keycode: 0x4f },
      ccw: { ...emptyBinding("key"), keycode: 0x50 },
      click: { ...emptyBinding("key"), keycode: 0x2c },
      holdCw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x2e },
      holdCcw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x2d },
    },
  },
  {
    label: "🎨 画笔与撤销拨杆",
    preset: {
      name: "BRUSH",
      hapticProfile: 8,
      stepMultiplier: 1,
      cw: { ...emptyBinding("key"), keycode: 0x30 },
      ccw: { ...emptyBinding("key"), keycode: 0x2f },
      click: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x27 },
      holdCw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x1c },
      holdCcw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x1d },
    },
  },
  {
    label: "🖱 极速滚轮与标签",
    preset: {
      name: "SCROLL",
      hapticProfile: 0,
      stepMultiplier: 1,
      cw: { ...emptyBinding("mouse"), mouseSubkind: 0, mouseAmount: -2 },
      ccw: { ...emptyBinding("mouse"), mouseSubkind: 0, mouseAmount: 2 },
      click: { ...emptyBinding("builtin"), builtinOp: 7 },
      holdCw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x2b },
      holdCcw: { ...emptyBinding("key"), modifier: 0x03, keycode: 0x2b },
    },
  },
  {
    label: "📊 横向轨道/表格平移",
    preset: {
      name: "PAN_VIEW",
      hapticProfile: 4,
      stepMultiplier: 1,
      cw: { ...emptyBinding("mouse"), mouseSubkind: 1, mouseAmount: 2 },
      ccw: { ...emptyBinding("mouse"), mouseSubkind: 1, mouseAmount: -2 },
      click: { ...emptyBinding("mouse"), mouseSubkind: 2, mouseAmount: 4 },
      holdCw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x4e },
      holdCcw: { ...emptyBinding("key"), modifier: 0x01, keycode: 0x4b },
    },
  },
];

function formatHidBindingSummary(b: KnobBinding): string {
  if (b.kind === "none") return "无动作";
  if (b.kind === "key") {
    const mods: string[] = [];
    if (b.modifier & 0x11) mods.push("Ctrl");
    if (b.modifier & 0x22) mods.push("Shift");
    if (b.modifier & 0x44) mods.push("Alt");
    if (b.modifier & 0x88) mods.push("Win");
    const keyEntry = Object.values(DOM_CODE_TO_HID).find((x) => x.hid === b.keycode);
    const keyName = keyEntry
      ? keyEntry.label.split(" ")[0]
      : b.keycode
        ? `0x${b.keycode.toString(16).toUpperCase()}`
        : "(仅修饰键)";
    const combo = [...mods, keyName].join(" + ");
    return b.pulses > 1 ? `${combo} ×${b.pulses}` : combo;
  }
  if (b.kind === "consumer") {
    return (
      CONSUMER_OPTIONS.find((c) => c.usage === b.consumerUsage)?.label.split(" (")[0] ??
      `Consumer 0x${b.consumerUsage.toString(16)}`
    );
  }
  if (b.kind === "mouse") {
    if (b.mouseSubkind === 0) {
      return b.mouseAmount >= 0
        ? `滚轮向上 (${b.mouseAmount})`
        : `滚轮向下 (${Math.abs(b.mouseAmount)})`;
    }
    if (b.mouseSubkind === 1) {
      return b.mouseAmount >= 0
        ? `横向右移 (+${b.mouseAmount})`
        : `横向左移 (${b.mouseAmount})`;
    }
    return b.mouseAmount === 2 ? "鼠标右键" : b.mouseAmount === 4 ? "鼠标中键" : "鼠标左键";
  }
  return BUILTIN_OPTIONS.find((x) => x.op === b.builtinOp)?.label ?? "键盘联动";
}

function playDetentTick(audioCtxRef: React.MutableRefObject<AudioContext | null>, accent = false) {
  try {
    if (!audioCtxRef.current) {
      audioCtxRef.current = new AudioContext();
    }
    const ctx = audioCtxRef.current;
    if (ctx.state === "suspended") {
      void ctx.resume();
    }
    const now = ctx.currentTime;
    const osc = ctx.createOscillator();
    const gain = ctx.createGain();
    osc.type = "triangle";
    osc.frequency.setValueAtTime(accent ? 420 : 280, now);
    osc.frequency.exponentialRampToValueAtTime(95, now + 0.022);
    gain.gain.setValueAtTime(accent ? 0.12 : 0.065, now);
    gain.gain.exponentialRampToValueAtTime(0.001, now + 0.024);
    osc.connect(gain);
    gain.connect(ctx.destination);
    osc.start(now);
    osc.stop(now + 0.026);
  } catch {
    /* ignore WebAudio autoplay restrictions */
  }
}

export function KnobPage() {
  const { toast } = useToast();
  const { resolvedTarget, overview, capabilities } = useDeviceConnection();

  const [snapshot, setSnapshot] = useState<KnobStateSnapshot | null>(null);
  const [draft, setDraft] = useState<KnobConfig | null>(null);
  const [editingPresetIdx, setEditingPresetIdx] = useState<number>(0);
  const [capturingTrigger, setCapturingTrigger] = useState<TriggerFieldKey | null>(null);
  const [simHoldDown, setSimHoldDown] = useState(false);
  const [saving, setSaving] = useState(false);
  const [loading, setLoading] = useState(false);
  const [draggingWheel, setDraggingWheel] = useState(false);
  const [liveDragAngleDeg, setLiveDragAngleDeg] = useState<number | null>(null);
  const [strainPctDraft, setStrainPctDraft] = useState<number>(65);
  const [strainDbDraft, setStrainDbDraft] = useState<number>(90);
  const [strainSaving, setStrainSaving] = useState<boolean>(false);

  const svgRef = useRef<SVGSVGElement | null>(null);
  const lastDragDegRef = useRef<number | null>(null);
  const dragResidueDegRef = useRef<number>(0);
  const wheelResidueRef = useRef<number>(0);
  const audioCtxRef = useRef<AudioContext | null>(null);
  const actionBusyRef = useRef(false);
  const editingStrainUntilRef = useRef<number>(0);
  const dragStartInfoRef = useRef<{
    x: number;
    y: number;
    inCenterScreen: boolean;
    movedPx: number;
    movedDeg: number;
  } | null>(null);
  const liveAngleValRef = useRef<number>(0);
  const pendingServoRef = useRef<{ angleDeg: number; release: boolean } | null>(null);
  const servoPumpRunningRef = useRef<boolean>(false);

  const applyBackendSnapshot = useCallback((snap: KnobStateSnapshot, syncDraft = false) => {
    setSnapshot(snap);
    setDraft((prev) => {
      if (!prev || syncDraft) {
        setEditingPresetIdx(snap.config.activePreset);
        return structuredClone(snap.config);
      }
      return prev;
    });
  }, []);

  const refreshFromDevice = useCallback(
    async (forceDraft = false) => {
      if (!isTauriRuntime()) return;
      setLoading(true);
      try {
        const snap = await knobReadConfig(resolvedTarget);
        applyBackendSnapshot(snap, forceDraft);
      } catch {
        const fallback = await knobGetState();
        applyBackendSnapshot(fallback, forceDraft);
      } finally {
        setLoading(false);
      }
    },
    [applyBackendSnapshot, resolvedTarget]
  );

  useEffect(() => {
    void refreshFromDevice(true);
  }, [refreshFromDevice]);

  // 实物旋钮 -> 键盘 -> 上位机实时 0.1° 轴角轮询（仅当已连接支持 CAP_KNOB_CTRL 的新版固件键盘时运行）
  useEffect(() => {
    if (!isTauriRuntime() || !resolvedTarget || !capabilities.knobCtrl) return;
    const timer = window.setInterval(() => {
      if (draggingWheel || saving || actionBusyRef.current) return;
      void knobPollTelemetry(resolvedTarget)
        .then((snap) => setSnapshot(snap))
        .catch(() => {
          /* ignore transient serial busy */
        });
    }, 90);
    return () => window.clearInterval(timer);
  }, [capabilities.knobCtrl, draggingWheel, resolvedTarget, saving]);

  useEffect(() => {
    if (!isTauriRuntime()) return;
    let unlisten: (() => void) | undefined;
    void listen<KnobRealtimeEvent>("lx://knob-event", (ev) => {
      const p = ev.payload;
      setSnapshot((prev) => {
        if (!prev) return prev;
        return {
          ...prev,
          virtualAngleDeg: p.virtualAngleDeg,
          stepCounter: p.stepCounter,
          liveHapticProfile: p.liveHapticProfile,
          lastAction: p.summary,
          config: {
            ...prev.config,
            activePreset: p.activePreset,
            customModeEnabled: p.customModeEnabled,
          },
        };
      });
    }).then((fn) => {
      unlisten = fn;
    });
    return () => {
      if (unlisten) unlisten();
    };
  }, []);

  const liveProfileMeta = useMemo(() => {
    const id = snapshot?.liveHapticProfile ?? 7;
    return KNOB_HAPTIC_PROFILES.find((p) => p.id === id) ?? KNOB_HAPTIC_PROFILES[6];
  }, [snapshot?.liveHapticProfile]);

  useEffect(() => {
    if (!snapshot) return;
    if (Date.now() < editingStrainUntilRef.current) return;
    if (typeof snapshot.strainPressPct === "number" && snapshot.strainPressPct >= 15) {
      setStrainPctDraft(snapshot.strainPressPct);
    }
    if (typeof snapshot.strainDebounceMs === "number" && snapshot.strainDebounceMs >= 40) {
      setStrainDbDraft(snapshot.strainDebounceMs);
    }
  }, [snapshot]);

  const runKnobAction = useCallback(
    async (
      action: Parameters<typeof knobExecuteAction>[0]["action"],
      playSound = true
    ) => {
      if (playSound) {
        playDetentTick(audioCtxRef, action.kind === "virtualPress" || action.kind === "hapticPulse");
      }
      try {
        const next = await knobExecuteAction({ target: resolvedTarget, action });
        setSnapshot(next);
        if (action.kind === "selectPreset") {
          setDraft((prev) =>
            prev
              ? {
                  ...prev,
                  activePreset: next.config.activePreset,
                  customModeEnabled: next.config.customModeEnabled,
                }
              : prev
          );
          if (typeof action.presetIndex === "number") {
            setEditingPresetIdx(action.presetIndex);
          }
        }
      } catch (err) {
        toast({
          title: "执行旋钮操作失败",
          description: err instanceof Error ? err.message : String(err),
          variant: "error",
        });
      }
    },
    [resolvedTarget, toast]
  );

  const applyStrainTuning = useCallback(
    async (opts: {
      pressPct?: number;
      debounceMs?: number;
      saveNvs?: boolean;
      tareZero?: boolean;
    }) => {
      const nextPct = opts.pressPct ?? strainPctDraft;
      const nextDb = opts.debounceMs ?? strainDbDraft;
      setStrainPctDraft(nextPct);
      setStrainDbDraft(nextDb);
      editingStrainUntilRef.current = Date.now() + 1400;
      if (opts.saveNvs || opts.tareZero) {
        setStrainSaving(true);
      }
      actionBusyRef.current = true;
      try {
        await runKnobAction(
          {
            kind: "setStrainTuning",
            pressPct: opts.tareZero && opts.pressPct === undefined ? null : nextPct,
            debounceMs: opts.tareZero && opts.debounceMs === undefined ? null : nextDb,
            saveNvs: Boolean(opts.saveNvs),
            tareZero: Boolean(opts.tareZero),
          },
          Boolean(opts.saveNvs || opts.tareZero)
        );
        if (opts.tareZero) {
          toast({
            title: "应变片已空载去皮归零",
            description: "已在保留校准量程跨度的前提下对齐当前松开零点，并写入旋钮 NVS。",
            variant: "success",
          });
        } else if (opts.saveNvs) {
          toast({
            title: "应变片按压力度已保存至旋钮 NVS",
            description: `触发阈值 ${nextPct}% · 防抖 ${nextDb} ms（原版为 125% · 200 ms），断电永久生效。`,
            variant: "success",
          });
        }
      } finally {
        actionBusyRef.current = false;
        setStrainSaving(false);
      }
    },
    [runKnobAction, strainDbDraft, strainPctDraft, toast]
  );

  // Keyboard shortcut live capture listener
  useEffect(() => {
    if (!capturingTrigger) return;
    const onKeyDown = (e: KeyboardEvent) => {
      e.preventDefault();
      e.stopPropagation();
      if (
        e.key === "Control" ||
        e.key === "Shift" ||
        e.key === "Alt" ||
        e.key === "Meta"
      ) {
        return;
      }
      const mapped = DOM_CODE_TO_HID[e.code];
      if (!mapped) {
        toast({
          title: `暂未收录键位 ${e.code}`,
          description: "可在下方下拉框手动选择标准 HID 键码。",
          variant: "warning",
        });
        setCapturingTrigger(null);
        return;
      }
      let mod = 0;
      if (e.ctrlKey) mod |= 0x01;
      if (e.shiftKey) mod |= 0x02;
      if (e.altKey) mod |= 0x04;
      if (e.metaKey) mod |= 0x08;

      setDraft((prev) => {
        if (!prev) return prev;
        const next = structuredClone(prev);
        next.presets[editingPresetIdx][capturingTrigger] = {
          ...emptyBinding("key"),
          modifier: mod,
          keycode: mapped.hid,
          pulses: 1,
        };
        return next;
      });
      setCapturingTrigger(null);
    };
    window.addEventListener("keydown", onKeyDown, true);
    return () => window.removeEventListener("keydown", onKeyDown, true);
  }, [capturingTrigger, editingPresetIdx, toast]);

  // Interactive pointer drag on 360° virtual motorized dial (1:1 real-time motor servo)
  const computePointerPolar = (
    clientX: number,
    clientY: number
  ): { deg: number; radiusSvg: number } | null => {
    const svg = svgRef.current;
    if (!svg) return null;
    const rect = svg.getBoundingClientRect();
    if (rect.width <= 0 || rect.height <= 0) return null;
    const cx = rect.left + rect.width / 2;
    const cy = rect.top + rect.height / 2;
    const dx = clientX - cx;
    const dy = clientY - cy;
    const radiusSvg = (Math.hypot(dx, dy) / (rect.width / 2)) * 130;
    const rad = Math.atan2(dy, dx);
    const deg = ((rad * 180) / Math.PI + 90 + 360) % 360;
    return { deg, radiusSvg };
  };

  const pumpServoQueue = useCallback(async () => {
    if (servoPumpRunningRef.current) return;
    servoPumpRunningRef.current = true;
    actionBusyRef.current = true;
    try {
      while (pendingServoRef.current !== null) {
        const job = pendingServoRef.current;
        pendingServoRef.current = null;
        const next = await knobExecuteAction({
          target: resolvedTarget,
          action: {
            kind: "servoAngle",
            angleDeg: job.angleDeg,
            triggerAction: true,
            release: job.release,
            holdDown: simHoldDown,
          },
        });
        setSnapshot(next);
        const queuedAfterAwait = pendingServoRef.current as {
          angleDeg: number;
          release: boolean;
        } | null;
        if (job.release && queuedAfterAwait === null) {
          setLiveDragAngleDeg(null);
        }
        if (queuedAfterAwait !== null && !queuedAfterAwait.release) {
          await new Promise((r) => window.setTimeout(r, 18));
        }
      }
    } catch {
      if (pendingServoRef.current === null) {
        setLiveDragAngleDeg(null);
      }
    } finally {
      servoPumpRunningRef.current = false;
      actionBusyRef.current = false;
    }
  }, [resolvedTarget, simHoldDown]);

  const handleWheelPointerDown = (e: React.PointerEvent<SVGCircleElement>) => {
    const polar = computePointerPolar(e.clientX, e.clientY);
    if (!polar) return;
    e.currentTarget.setPointerCapture(e.pointerId);
    const startAngle = liveDragAngleDeg ?? snapshot?.virtualAngleDeg ?? 0;
    liveAngleValRef.current = startAngle;
    lastDragDegRef.current = polar.radiusSvg >= 16 ? polar.deg : null;
    dragResidueDegRef.current = 0;
    dragStartInfoRef.current = {
      x: e.clientX,
      y: e.clientY,
      inCenterScreen: polar.radiusSvg <= 76,
      movedPx: 0,
      movedDeg: 0,
    };
    setLiveDragAngleDeg(startAngle);
    setDraggingWheel(true);
  };

  const handleWheelPointerMove = (e: React.PointerEvent<SVGCircleElement>) => {
    if (!draggingWheel) return;
    const polar = computePointerPolar(e.clientX, e.clientY);
    if (!polar) return;

    if (dragStartInfoRef.current) {
      const dist = Math.hypot(
        e.clientX - dragStartInfoRef.current.x,
        e.clientY - dragStartInfoRef.current.y
      );
      dragStartInfoRef.current.movedPx = Math.max(dragStartInfoRef.current.movedPx, dist);
    }

    // 靠近绝对圆心 (<16px) 时仅更新起始锚点，防止 atan2 在圆心奇点跳变
    if (polar.radiusSvg < 16) {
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
    if (Math.abs(delta) < 0.05) return;

    if (dragStartInfoRef.current) {
      dragStartInfoRef.current.movedDeg += Math.abs(delta);
    }

    const nextAngle = liveAngleValRef.current + delta;
    liveAngleValRef.current = nextAngle;
    setLiveDragAngleDeg(nextAngle);

    dragResidueDegRef.current += delta;
    const stepDeg = Math.max(2, liveProfileMeta.stepDeg);
    if (Math.abs(dragResidueDegRef.current) >= stepDeg) {
      const ticks = Math.trunc(dragResidueDegRef.current / stepDeg);
      dragResidueDegRef.current -= ticks * stepDeg;
      playDetentTick(audioCtxRef, false);
    }

    pendingServoRef.current = { angleDeg: nextAngle, release: false };
    void pumpServoQueue();
  };

  const handleWheelPointerUp = (e: React.PointerEvent<SVGCircleElement>) => {
    if (draggingWheel) {
      try {
        e.currentTarget.releasePointerCapture(e.pointerId);
      } catch {
        /* ignore */
      }
    }
    const info = dragStartInfoRef.current;
    dragStartInfoRef.current = null;
    setDraggingWheel(false);
    lastDragDegRef.current = null;
    dragResidueDegRef.current = 0;

    if (info && info.inCenterScreen && info.movedPx < 6 && info.movedDeg < 3.5) {
      setLiveDragAngleDeg(null);
      void runKnobAction({ kind: "virtualPress", longPress: false });
      return;
    }

    if (info && info.movedDeg >= 0.2) {
      pendingServoRef.current = { angleDeg: liveAngleValRef.current, release: true };
      void pumpServoQueue();
    } else {
      setLiveDragAngleDeg(null);
    }
  };

  const dirty = useMemo(() => {
    if (!draft || !snapshot) return false;
    return JSON.stringify(draft) !== JSON.stringify(snapshot.config);
  }, [draft, snapshot]);

  const handleSaveConfig = async () => {
    if (!draft) return;
    setSaving(true);
    try {
      const saved = await knobSaveConfig({
        target: resolvedTarget,
        config: draft,
      });
      applyBackendSnapshot(saved, true);
      toast({
        title: saved.hardwareSynced
          ? "旋钮 4 组自定义按键预设已写入键盘 NVS"
          : "旋钮预设已保存在上位机本地",
        description: saved.hardwareSynced
          ? "脱机或连接蓝牙/2.4G/USB 时均可直接旋转旋钮触发。"
          : "当前未连接支持 CAP_KNOB_CTRL 的新版固件键盘，已在本地生效。",
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "保存旋钮预设失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setSaving(false);
    }
  };

  const activePresetObj = draft?.presets[editingPresetIdx] ?? null;

  const updateEditingPreset = (updater: (preset: KnobPreset) => KnobPreset) => {
    setDraft((prev) => {
      if (!prev) return prev;
      const next = structuredClone(prev);
      next.presets[editingPresetIdx] = updater(next.presets[editingPresetIdx]);
      return next;
    });
  };

  const angleDeg = liveDragAngleDeg ?? snapshot?.virtualAngleDeg ?? 0;
  const normalizedDeg = ((angleDeg % 360) + 360) % 360;
  const activeRunPresetIdx = snapshot?.config.activePreset ?? 0;
  const activeRunPresetName =
    draft?.presets[activeRunPresetIdx]?.name ??
    snapshot?.config.presets[activeRunPresetIdx]?.name ??
    "MEDIA";

  const hapticSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      KNOB_HAPTIC_PROFILES.map((p) => ({
        value: String(p.id),
        label: `#${p.id} · ${p.label}`,
        description: p.description,
      })),
    []
  );

  return (
    <div className="mx-auto flex w-full max-w-6xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="SimpleFOC BLDC Motor · Custom HID Key & Wheel Mapper"
        title="智能电机旋钮操控与自定义按键"
        description="上位机可直接驱动旋钮内置无刷 FOC 电机物理旋转与切换力反馈阻尼，并为顺时针、逆时针、短按及「按住旋转」二层绑定任意键盘组合键、多媒体与横向/垂直滚轮。"
        actions={
          <div className="flex flex-wrap items-center gap-2">
            {snapshot?.hardwareSynced ? (
              <Badge variant="success">
                硬件已同步 · {resolvedTarget?.transport === "ble" ? "BLE v3 无线" : "USB CDC"}
              </Badge>
            ) : capabilities.knobCtrl ? (
              <Badge variant="secondary">支持 CAP_KNOB_CTRL</Badge>
            ) : (
              <Badge variant="outline">上位机本地飞梭模式</Badge>
            )}
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={loading}
              onClick={() => void refreshFromDevice(true)}
            >
              <RefreshCw className={`mr-1.5 h-3.5 w-3.5 ${loading ? "animate-spin" : ""}`} />
              读取配置
            </Button>
            <Button
              type="button"
              size="sm"
              disabled={!dirty || saving}
              onClick={() => void handleSaveConfig()}
            >
              <Save className="mr-1.5 h-3.5 w-3.5" />
              {saving ? "保存中…" : "保存全部预设"}
            </Button>
          </div>
        }
      />

      {resolvedTarget && !capabilities.knobCtrl && (
        <div className="flex flex-wrap items-center justify-between gap-3 rounded-2xl border border-amber-500/40 bg-amber-500/10 px-4 py-3 text-xs">
          <div className="flex items-start gap-2.5">
            <AlertTriangle className="mt-0.5 h-4 w-4 shrink-0 text-amber-500" />
            <div className="space-y-0.5 leading-relaxed">
              <div className="font-semibold text-foreground">
                检测到已连接键盘（当前固件{" "}
                <span className="font-mono">{overview?.info?.fwVersion ?? "旧版"}</span>
                ）尚未烧录新版电机旋钮双向联动协议
              </div>
              <div className="text-muted-foreground">
                当前所有旋转仅作为「上位机本地桌面飞梭」运行，因此拧动实体旋钮或上位机转盘暂时不会驱动实体电机。请前往「固件烧录」将最新编译的{" "}
                <span className="font-mono text-foreground">主键盘固件 (keyboard)</span> 与{" "}
                <span className="font-mono text-foreground">旋钮固件 (knob)</span>{" "}
                烧录进硬件，即可激活实体电机自动旋转与 0.1° 双向实时联动！
              </div>
            </div>
          </div>
          <Link to="/firmware">
            <Button type="button" variant="secondary" size="sm">
              <HardDriveDownload className="mr-1.5 h-3.5 w-3.5" />
              前往固件烧录升级
            </Button>
          </Link>
        </div>
      )}

      <div className="grid grid-cols-1 gap-6 lg:grid-cols-12">
        {/* 左栏：交互式 360° FOC 电机旋钮远程驾驶舱 */}
        <Card className="lg:col-span-5">
          <CardHeader className="pb-3">
            <div className="flex items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <Disc3 className="h-4 w-4 text-primary" />
                <CardTitle className="text-base">FOC 电机远程旋转与力反馈台</CardTitle>
              </div>
              <Badge variant={snapshot?.config.customModeEnabled ? "success" : "secondary"}>
                {snapshot?.config.customModeEnabled ? "自定义键模式" : "原厂菜单模式"}
              </Badge>
            </div>
            <CardDescription>
              鼠标拖动金属滚花外圈、在表盘上滚轮滚动，或点击下方伺服按钮，即可实时驱动桌面实体旋钮旋转并触发快捷键。
            </CardDescription>
          </CardHeader>

          <CardContent className="space-y-4">
            {/* 1:1 240x240 GC9A01 圆屏 + CNC 滚花金属环 */}
            <div
              className="relative mx-auto flex max-w-[276px] flex-col items-center justify-center select-none"
              onWheel={(e) => {
                e.preventDefault();
                // 高精度滚轮/触控板防连跳累积器（满 100 单位才步进 1 格，告别轻轻一拨连跳 5 格）
                wheelResidueRef.current += -e.deltaY;
                if (Math.abs(wheelResidueRef.current) < 95) return;
                const dir = wheelResidueRef.current > 0 ? 1 : -1;
                wheelResidueRef.current = 0;
                void runKnobAction({
                  kind: "rotateSteps",
                  steps: dir,
                  triggerAction: true,
                  holdDown: simHoldDown,
                });
              }}
            >
              <svg
                ref={svgRef}
                viewBox="0 0 260 260"
                className="h-[256px] w-[256px] drop-shadow-md"
              >
                <defs>
                  <radialGradient id="lx-foc-knob-metal" cx="35%" cy="30%" r="70%">
                    <stop offset="0%" stopColor="#334155" />
                    <stop offset="55%" stopColor="#1e293b" />
                    <stop offset="100%" stopColor="#090d16" />
                  </radialGradient>
                </defs>

                {/* 外围 12 段氛围光环 */}
                <circle
                  cx={130}
                  cy={130}
                  r={122}
                  fill="none"
                  stroke="#0f172a"
                  strokeWidth={8}
                />
                <circle
                  cx={130}
                  cy={130}
                  r={122}
                  fill="none"
                  stroke={simHoldDown ? "#fbbf24" : "#38bdf8"}
                  strokeOpacity={0.55}
                  strokeWidth={5}
                  strokeDasharray="18 6"
                />

                {/* 可拖拽旋转的 CNC 金属外圈 */}
                <circle
                  cx={130}
                  cy={130}
                  r={108}
                  fill="url(#lx-foc-knob-metal)"
                  stroke={draggingWheel ? "#38bdf8" : "#475569"}
                  strokeWidth={draggingWheel ? 2.5 : 1.5}
                  className="cursor-grab active:cursor-grabbing"
                  onPointerDown={handleWheelPointerDown}
                  onPointerMove={handleWheelPointerMove}
                  onPointerUp={handleWheelPointerUp}
                  onPointerCancel={handleWheelPointerUp}
                />

                {/* 随电机实时轴角 1:1 无极转动的 36 道 CNC 滚花纹与荧光定位针（去除 CSS matrix 回弹过渡） */}
                <g
                  transform={`rotate(${angleDeg.toFixed(2)} 130 130)`}
                  className="pointer-events-none"
                >
                  {Array.from({ length: 36 }, (_, idx) => {
                    const rad = ((idx * 10 - 90) * Math.PI) / 180;
                    const x1 = 130 + 95 * Math.cos(rad);
                    const y1 = 130 + 95 * Math.sin(rad);
                    const x2 = 130 + 104 * Math.cos(rad);
                    const y2 = 130 + 104 * Math.sin(rad);
                    return (
                      <line
                        key={idx}
                        x1={x1}
                        y1={y1}
                        x2={x2}
                        y2={y2}
                        stroke={idx === 0 ? "#38bdf8" : idx % 3 === 0 ? "#94a3b8" : "#475569"}
                        strokeWidth={idx === 0 ? 3 : idx % 3 === 0 ? 1.5 : 0.9}
                        strokeLinecap="round"
                      />
                    );
                  })}
                  <circle cx={130} cy={38} r={4.2} fill={simHoldDown ? "#fbbf24" : "#38bdf8"} />
                </g>

                {/* 中央 GC9A01 240x240 圆形屏幕（单击模拟短按，按住拖动同样支持 1:1 伺服旋转） */}
                <circle
                  cx={130}
                  cy={130}
                  r={76}
                  fill="#050811"
                  stroke="#1e293b"
                  strokeWidth={2}
                  className="cursor-grab active:cursor-grabbing"
                  onPointerDown={handleWheelPointerDown}
                  onPointerMove={handleWheelPointerMove}
                  onPointerUp={handleWheelPointerUp}
                  onPointerCancel={handleWheelPointerUp}
                />
                <circle
                  cx={130}
                  cy={130}
                  r={69}
                  fill="none"
                  stroke={simHoldDown ? "#fbbf24" : "#38bdf8"}
                  strokeOpacity={0.32}
                  strokeWidth={3}
                  className="pointer-events-none"
                />

                {/* 圆屏实时信息 */}
                <text
                  x={130}
                  y={96}
                  textAnchor="middle"
                  fill={simHoldDown ? "#fbbf24" : "#38bdf8"}
                  fontSize={10}
                  fontWeight={700}
                  fontFamily="ui-monospace, SFMono-Regular, monospace"
                  className="pointer-events-none"
                >
                  {simHoldDown
                    ? `HOLD LAYER #${activeRunPresetIdx + 1}`
                    : snapshot?.config.customModeEnabled
                      ? `CUSTOM #${activeRunPresetIdx + 1}`
                      : `MENU · #${activeRunPresetIdx + 1}`}
                </text>
                <text
                  x={130}
                  y={118}
                  textAnchor="middle"
                  fill="#f8fafc"
                  fontSize={15}
                  fontWeight={700}
                  fontFamily="ui-monospace, SFMono-Regular, monospace"
                  className="pointer-events-none"
                >
                  {activeRunPresetName}
                </text>
                <text
                  x={130}
                  y={146}
                  textAnchor="middle"
                  fill="#e2e8f0"
                  fontSize={22}
                  fontWeight={700}
                  fontFamily="ui-monospace, SFMono-Regular, monospace"
                  className="pointer-events-none"
                >
                  {(snapshot?.stepCounter ?? 0) >= 0
                    ? `+${snapshot?.stepCounter ?? 0}`
                    : snapshot?.stepCounter ?? 0}
                </text>
                <text
                  x={130}
                  y={168}
                  textAnchor="middle"
                  fill="#64748b"
                  fontSize={9.5}
                  fontFamily="ui-monospace, SFMono-Regular, monospace"
                  className="pointer-events-none"
                >
                  {normalizedDeg.toFixed(1)}° · {liveProfileMeta.shortLabel}
                </text>
              </svg>
            </div>

            {/* 步进旋转与短按按钮组 */}
            <div className="grid grid-cols-5 gap-1.5">
              <Button
                type="button"
                variant="outline"
                size="sm"
                onClick={() =>
                  void runKnobAction({
                    kind: "rotateSteps",
                    steps: -5,
                    triggerAction: true,
                    holdDown: simHoldDown,
                  })
                }
              >
                -5格
              </Button>
              <Button
                type="button"
                variant="secondary"
                size="sm"
                onClick={() =>
                  void runKnobAction({
                    kind: "rotateSteps",
                    steps: -1,
                    triggerAction: true,
                    holdDown: simHoldDown,
                  })
                }
              >
                <RotateCcw className="mr-1 h-3.5 w-3.5" />
                左转
              </Button>
              <Button
                type="button"
                variant="default"
                size="sm"
                onClick={() =>
                  void runKnobAction({ kind: "virtualPress", longPress: false })
                }
              >
                短按
              </Button>
              <Button
                type="button"
                variant="secondary"
                size="sm"
                onClick={() =>
                  void runKnobAction({
                    kind: "rotateSteps",
                    steps: 1,
                    triggerAction: true,
                    holdDown: simHoldDown,
                  })
                }
              >
                右转
                <RotateCw className="ml-1 h-3.5 w-3.5" />
              </Button>
              <Button
                type="button"
                variant="outline"
                size="sm"
                onClick={() =>
                  void runKnobAction({
                    kind: "rotateSteps",
                    steps: 5,
                    triggerAction: true,
                    holdDown: simHoldDown,
                  })
                }
              >
                +5格
              </Button>
            </div>

            {/* 精确角度伺服与触觉脉冲控制 */}
            <div className="space-y-2 rounded-xl border border-border/75 bg-muted/25 p-3">
              <div className="flex items-center justify-between text-xs">
                <span className="font-semibold">FOC 精确角度伺服 & 触觉脉冲</span>
                <button
                  type="button"
                  onClick={() =>
                    void runKnobAction({ kind: "resetCounter" }, false)
                  }
                  className="text-[11px] font-medium text-primary hover:underline"
                >
                  计数归零
                </button>
              </div>
              <div className="grid grid-cols-4 gap-1.5">
                {([-90, -30, 30, 90] as const).map((deg) => (
                  <Button
                    key={deg}
                    type="button"
                    variant="outline"
                    size="sm"
                    onClick={() =>
                      void runKnobAction({
                        kind: "rotateDegrees",
                        degrees: deg,
                        triggerAction: false,
                      })
                    }
                  >
                    {deg > 0 ? `+${deg}°` : `${deg}°`}
                  </Button>
                ))}
              </div>
              <div className="grid grid-cols-3 gap-1.5 pt-1">
                <Button
                  type="button"
                  variant="outline"
                  size="sm"
                  onClick={() =>
                    void runKnobAction({ kind: "hapticPulse", strength: 1 })
                  }
                >
                  <Zap className="mr-1 h-3.5 w-3.5 text-primary" />
                  咔哒脉冲
                </Button>
                <Button
                  type="button"
                  variant="outline"
                  size="sm"
                  onClick={() =>
                    void runKnobAction({ kind: "hapticPulse", strength: 3 })
                  }
                >
                  <Zap className="mr-1 h-3.5 w-3.5 text-amber-500" />
                  强震确认
                </Button>
                <Button
                  type="button"
                  variant={simHoldDown ? "default" : "outline"}
                  size="sm"
                  onClick={() => setSimHoldDown((v) => !v)}
                >
                  {simHoldDown ? "按住二层: 开" : "模拟按住二层"}
                </Button>
              </div>
            </div>

            {/* 实时切换电机触觉阻尼 & 模式开关 */}
            <div className="space-y-3 rounded-xl border border-border/75 bg-muted/20 p-3.5">
              <FormField
                label="实时体验 FOC 电机阻尼手感（即刻下发实体旋钮）"
                hint={liveProfileMeta.description}
              >
                <SelectMenu
                  fullWidth
                  size="sm"
                  searchable={false}
                  ariaLabel="选择 FOC 电机触觉阻尼"
                  value={String(snapshot?.liveHapticProfile ?? 7)}
                  options={hapticSelectOptions}
                  onValueChange={(val) =>
                    void runKnobAction({
                      kind: "setHapticProfile",
                      profileId: Number(val),
                    })
                  }
                />
              </FormField>

              <div className="flex items-center justify-between gap-3 border-t border-border/60 pt-2.5 text-xs">
                <div>
                  <div className="font-semibold text-foreground">实体旋钮启用「自定义快捷键模式」</div>
                  <div className="text-[11px] text-muted-foreground">
                    开启后实体旋钮切入 Custom 界面，拧动直接经键盘发送下方绑定的按键（长按 1.4s 可退回菜单）
                  </div>
                </div>
                <Switch
                  checked={Boolean(snapshot?.config.customModeEnabled)}
                  onCheckedChange={(checked) =>
                    void runKnobAction({
                      kind: "selectPreset",
                      presetIndex: editingPresetIdx,
                      customMode: checked,
                    })
                  }
                  aria-label="切换实体旋钮自定义快捷键模式"
                />
              </div>

              <div className="flex items-center justify-between gap-3 border-t border-border/60 pt-2.5 text-xs">
                <div>
                  <div className="font-semibold text-foreground">上位机旋转时同步触发电脑快捷键</div>
                  <div className="text-[11px] text-muted-foreground">
                    无硬件时也可直接拖动上方虚拟表盘或通过 HTTP API 当作桌面飞梭使用
                  </div>
                </div>
                <Switch
                  checked={snapshot?.hostInjectOnRotate ?? true}
                  onCheckedChange={(checked) =>
                    void runKnobAction(
                      { kind: "setHostInject", enabled: checked },
                      false
                    )
                  }
                  aria-label="上位机旋转同步触发电脑快捷键"
                />
              </div>
            </div>

            {/* 应变片 (HX711) 按压触发力度、防抖与空载去皮调参 */}
            {(() => {
              const liveLoad = snapshot?.strainLiveLoadPct ?? 0;
              const isTriggered = Boolean(snapshot?.knobPressed) || liveLoad >= strainPctDraft;
              const spanCounts = snapshot?.strainSpanCounts ?? 0;
              const barScaleMax = 160;
              const fillPct = Math.min(100, Math.max(0, (liveLoad / barScaleMax) * 100));
              const markerPct = Math.min(100, Math.max(0, (strainPctDraft / barScaleMax) * 100));
              const strainDirty =
                snapshot?.strainSupported &&
                (snapshot.strainPressPct !== strainPctDraft ||
                  snapshot.strainDebounceMs !== strainDbDraft);

              return (
                <div className="space-y-3 rounded-xl border border-primary/25 bg-primary/[0.04] p-3.5">
                  <div className="flex flex-wrap items-center justify-between gap-1.5">
                    <div>
                      <div className="text-xs font-semibold text-foreground">
                        应变片按压力度与防抖灵敏度 (HX711)
                      </div>
                      <div className="text-[11px] text-muted-foreground">
                        数值越小按压越轻快省力（原版固件固定为 125% · 200ms）
                      </div>
                    </div>
                    <Badge variant={isTriggered ? "success" : "secondary"} className="font-mono text-[11px]">
                      {isTriggered
                        ? `● 已触发 (${liveLoad}%)`
                        : `${strainPctDraft}% · ${strainDbDraft}ms`}
                    </Badge>
                  </div>

                  {/* 实时手指按压力度进度条 + 阈值标尺线 */}
                  <div className="space-y-1">
                    <div className="flex items-center justify-between text-[11px] text-muted-foreground">
                      <span>
                        实时按压负载：<strong className="font-mono text-foreground">{liveLoad}%</strong>
                        <span className="ml-1.5 text-[10px]">
                          （触发线 {strainPctDraft}%）
                        </span>
                      </span>
                      <span className="font-mono text-[10px]">
                        {spanCounts > 0
                          ? `HX711 跨度 ${spanCounts.toLocaleString()}`
                          : snapshot?.strainSupported
                            ? "未校准跨度"
                            : "升级双端固件后实时回读"}
                      </span>
                    </div>
                    <div className="relative h-2.5 w-full overflow-hidden rounded-full bg-muted/80">
                      <div
                        className={`h-full transition-all duration-75 ${
                          isTriggered ? "bg-emerald-500" : "bg-primary"
                        }`}
                        style={{ width: `${fillPct}%` }}
                      />
                      <div
                        title={`触发阈值 ${strainPctDraft}%`}
                        className="pointer-events-none absolute top-0 bottom-0 w-0.5 bg-amber-500 shadow-[0_0_4px_rgba(245,158,11,0.9)]"
                        style={{ left: `${markerPct}%` }}
                      />
                    </div>
                  </div>

                  {/* 5 档快捷力度预设（点击即刻生效并写入旋钮 NVS） */}
                  <div className="grid grid-cols-5 gap-1">
                    {STRAIN_PRESETS.map((p) => {
                      const active =
                        strainPctDraft === p.pressPct && strainDbDraft === p.debounceMs;
                      return (
                        <Button
                          key={p.label}
                          type="button"
                          size="sm"
                          variant={active ? "default" : "outline"}
                          className="px-1.5 text-[11px]"
                          disabled={strainSaving}
                          onClick={() =>
                            void applyStrainTuning({
                              pressPct: p.pressPct,
                              debounceMs: p.debounceMs,
                              saveNvs: true,
                            })
                          }
                        >
                          {p.label}
                        </Button>
                      );
                    })}
                  </div>

                  {/* 精细滑块：按压触发阈值 & 防抖时长 */}
                  <div className="space-y-2.5 pt-0.5">
                    <div className="space-y-1">
                      <div className="flex items-center justify-between text-xs">
                        <span className="font-medium">按压触发阈值（15% ~ 160%）</span>
                        <span className="font-mono font-semibold text-primary">
                          {strainPctDraft}%
                        </span>
                      </div>
                      <input
                        type="range"
                        min={15}
                        max={160}
                        step={5}
                        aria-label="应变片按压触发阈值百分比"
                        value={strainPctDraft}
                        onChange={(e) => {
                          editingStrainUntilRef.current = Date.now() + 2500;
                          setStrainPctDraft(Number(e.target.value));
                        }}
                        onPointerUp={() =>
                          void applyStrainTuning({
                            pressPct: strainPctDraft,
                            debounceMs: strainDbDraft,
                            saveNvs: false,
                          })
                        }
                        onKeyUp={() =>
                          void applyStrainTuning({
                            pressPct: strainPctDraft,
                            debounceMs: strainDbDraft,
                            saveNvs: false,
                          })
                        }
                        className="h-1.5 w-full cursor-pointer accent-primary"
                      />
                    </div>

                    <div className="space-y-1">
                      <div className="flex items-center justify-between text-xs">
                        <span className="font-medium">按压确认防抖（40 ~ 240 ms）</span>
                        <span className="font-mono font-semibold text-primary">
                          {strainDbDraft} ms
                        </span>
                      </div>
                      <input
                        type="range"
                        min={40}
                        max={240}
                        step={10}
                        aria-label="应变片按压确认防抖毫秒数"
                        value={strainDbDraft}
                        onChange={(e) => {
                          editingStrainUntilRef.current = Date.now() + 2500;
                          setStrainDbDraft(Number(e.target.value));
                        }}
                        onPointerUp={() =>
                          void applyStrainTuning({
                            pressPct: strainPctDraft,
                            debounceMs: strainDbDraft,
                            saveNvs: false,
                          })
                        }
                        onKeyUp={() =>
                          void applyStrainTuning({
                            pressPct: strainPctDraft,
                            debounceMs: strainDbDraft,
                            saveNvs: false,
                          })
                        }
                        className="h-1.5 w-full cursor-pointer accent-primary"
                      />
                    </div>
                  </div>

                  {/* 去皮归零 & 写入旋钮 NVS */}
                  <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/60 pt-2.5">
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      disabled={strainSaving}
                      title="手指完全松开不碰旋钮时点击，消除装配应力或温度引起的零点漂移"
                      onClick={() =>
                        void applyStrainTuning({
                          tareZero: true,
                          saveNvs: true,
                        })
                      }
                    >
                      <RotateCcw className="mr-1 h-3.5 w-3.5" />
                      空载去皮归零
                    </Button>
                    <Button
                      type="button"
                      variant={strainDirty ? "default" : "secondary"}
                      size="sm"
                      disabled={strainSaving}
                      onClick={() =>
                        void applyStrainTuning({
                          pressPct: strainPctDraft,
                          debounceMs: strainDbDraft,
                          saveNvs: true,
                        })
                      }
                    >
                      <Save className="mr-1 h-3.5 w-3.5" />
                      {strainSaving ? "写入中…" : "保存力度至旋钮 NVS"}
                    </Button>
                  </div>

                  {capabilities.knobCtrl &&
                    snapshot?.knobUartOnline &&
                    !snapshot?.strainSupported && (
                      <div className="rounded-lg border border-amber-500/30 bg-amber-500/10 px-2.5 py-1.5 text-[11px] text-amber-600 dark:text-amber-300">
                        检测到当前连接的旋钮/键盘固件尚未上报应变片扩展遥测：请烧录最新编译的旋钮固件（COM7 SERIAL-B）与键盘固件（COM4 SERIAL-A）即可实时调节。
                      </div>
                    )}
                </div>
              );
            })()}

            <div className="rounded-lg bg-muted/35 px-3 py-2 font-mono text-[11px] text-muted-foreground">
              最近动作：{snapshot?.lastAction ?? "就绪"}
            </div>
          </CardContent>
        </Card>

        {/* 右栏：4 组预设全键盘自定义按键 / 多媒体 / 滚轮映射工作台 */}
        <Card className="lg:col-span-7">
          <CardHeader className="pb-3">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <Keyboard className="h-4 w-4 text-primary" />
                <CardTitle className="text-base">4 组旋钮自定义功能与键盘按键绑定</CardTitle>
              </div>
              {dirty && <Badge variant="warning">有未保存修改</Badge>}
            </div>
            <CardDescription>
              所有预设写入主键盘 NVS 持久化保存，支持 USB 有线、蓝牙 BLE、2.4G ESP-NOW、Wi-Fi 接收器及星闪全通道脱机输出。
            </CardDescription>
          </CardHeader>

          <CardContent className="space-y-5">
            {/* 4 组预设槽位切换条 */}
            {draft && (
              <>
                <div className="grid grid-cols-2 gap-2 sm:grid-cols-4">
                  {draft.presets.map((pr, idx) => {
                    const isEditing = idx === editingPresetIdx;
                    const isRunning = idx === (snapshot?.config.activePreset ?? 0);
                    return (
                      <button
                        key={idx}
                        type="button"
                        onClick={() => {
                          setEditingPresetIdx(idx);
                          setDraft((prev) =>
                            prev ? { ...prev, activePreset: idx } : prev
                          );
                          void runKnobAction(
                            { kind: "selectPreset", presetIndex: idx },
                            false
                          );
                        }}
                        className={`flex flex-col items-start rounded-xl border p-2.5 text-left transition ${
                          isEditing
                            ? "border-primary bg-primary/10 shadow-sm"
                            : "border-border/75 bg-muted/20 hover:bg-muted/40"
                        }`}
                      >
                        <div className="flex w-full items-center justify-between text-[11px]">
                          <span className="font-mono font-semibold text-primary">
                            预设 #{idx + 1}
                          </span>
                          {isRunning && (
                            <span className="rounded bg-emerald-500/20 px-1.5 py-0.2 text-[10px] font-semibold text-emerald-500">
                              当前生效
                            </span>
                          )}
                        </div>
                        <div className="mt-1 truncate text-xs font-bold text-foreground">
                          {pr.name || `PRESET${idx + 1}`}
                        </div>
                        <div className="mt-0.5 truncate text-[10px] text-muted-foreground">
                          ↻ {formatHidBindingSummary(pr.cw)}
                        </div>
                      </button>
                    );
                  })}
                </div>

                {/* 一键套用经典旋钮场景模板 */}
                <div className="flex flex-wrap items-center gap-1.5 rounded-xl border border-primary/25 bg-primary/5 px-3 py-2">
                  <span className="mr-1 inline-flex items-center gap-1 text-xs font-medium">
                    <Sparkles className="h-3.5 w-3.5 text-primary" />
                    套用模板到预设 #{editingPresetIdx + 1}：
                  </span>
                  {SCENE_TEMPLATES.map((tpl) => (
                    <Button
                      key={tpl.label}
                      type="button"
                      variant="outline"
                      size="sm"
                      onClick={() =>
                        updateEditingPreset(() => structuredClone(tpl.preset))
                      }
                    >
                      {tpl.label}
                    </Button>
                  ))}
                </div>

                {/* 当前预设基础参数：英文短标题 + 专属 FOC 触觉阻尼 + 步进倍率 */}
                {activePresetObj && (
                  <div className="grid grid-cols-1 gap-3 rounded-xl border border-border/75 bg-muted/20 p-3.5 sm:grid-cols-12">
                    <div className="sm:col-span-4">
                      <FormField label="圆屏显示名称 (ASCII ≤12)">
                        <Input
                          maxLength={12}
                          value={activePresetObj.name}
                          onChange={(e) => {
                            const val = e.target.value.replace(/[^\x20-\x7E]/g, "");
                            updateEditingPreset((pr) => ({ ...pr, name: val }));
                          }}
                          placeholder="如 TIMELINE"
                        />
                      </FormField>
                    </div>
                    <div className="sm:col-span-6">
                      <FormField label="该预设绑定的 FOC 电机手感">
                        <SelectMenu
                          fullWidth
                          searchable={false}
                          ariaLabel="预设绑定的 FOC 电机阻尼"
                          value={String(activePresetObj.hapticProfile)}
                          options={hapticSelectOptions}
                          onValueChange={(val) =>
                            updateEditingPreset((pr) => ({
                              ...pr,
                              hapticProfile: Number(val),
                            }))
                          }
                        />
                      </FormField>
                    </div>
                    <div className="sm:col-span-2">
                      <FormField label="单格倍率">
                        <Input
                          type="number"
                          min={1}
                          max={8}
                          value={activePresetObj.stepMultiplier}
                          onChange={(e) =>
                            updateEditingPreset((pr) => ({
                              ...pr,
                              stepMultiplier: Math.max(
                                1,
                                Math.min(8, Number(e.target.value) || 1)
                              ),
                            }))
                          }
                        />
                      </FormField>
                    </div>
                  </div>
                )}

                {/* 5 大物理动作触发器详细配置列表 */}
                {activePresetObj && (
                  <div className="space-y-3">
                    {TRIGGER_META.map((meta) => {
                      const binding = activePresetObj[meta.key];
                      const isCapturing = capturingTrigger === meta.key;

                      const setBinding = (nextB: KnobBinding) => {
                        updateEditingPreset((pr) => ({
                          ...pr,
                          [meta.key]: nextB,
                        }));
                      };

                      return (
                        <div
                          key={meta.key}
                          className="space-y-2.5 rounded-xl border border-border/80 bg-background/65 p-3.5"
                        >
                          <div className="flex flex-wrap items-center justify-between gap-2">
                            <div className="flex items-center gap-2">
                              <Badge variant="outline" className="font-mono">
                                {meta.badge}
                              </Badge>
                              <span className="text-sm font-semibold">{meta.title}</span>
                              <span className="hidden text-xs text-muted-foreground sm:inline">
                                · {meta.hint}
                              </span>
                            </div>
                            <Badge variant="secondary" className="font-mono text-[11px]">
                              {formatHidBindingSummary(binding)}
                            </Badge>
                          </div>

                          <SegmentedControl
                            fullWidth
                            size="sm"
                            ariaLabel={`${meta.title}动作类别`}
                            value={binding.kind}
                            options={ACTION_KIND_OPTIONS}
                            onValueChange={(newKind) => {
                              setCapturingTrigger(null);
                              setBinding(emptyBinding(newKind));
                            }}
                          />

                          {/* 1. 键盘按键 / 组合快捷键编辑器 */}
                          {binding.kind === "key" && (
                            <div className="grid grid-cols-1 items-end gap-2.5 pt-1 sm:grid-cols-12">
                              <div className="sm:col-span-5">
                                <FormField label="主键位 (USB HID)">
                                  <SelectMenu
                                    fullWidth
                                    size="sm"
                                    ariaLabel="选择键盘按键"
                                    value={String(binding.keycode || 0x4f)}
                                    options={HID_KEY_OPTIONS}
                                    onValueChange={(val) =>
                                      setBinding({ ...binding, keycode: Number(val) })
                                    }
                                  />
                                </FormField>
                              </div>

                              <div className="flex flex-wrap items-center gap-1 sm:col-span-4">
                                {(
                                  [
                                    { bit: 0x01, label: "Ctrl" },
                                    { bit: 0x02, label: "Shift" },
                                    { bit: 0x04, label: "Alt" },
                                    { bit: 0x08, label: "Win" },
                                  ] as const
                                ).map((m) => {
                                  const on = (binding.modifier & m.bit) !== 0;
                                  return (
                                    <Button
                                      key={m.label}
                                      type="button"
                                      size="sm"
                                      variant={on ? "default" : "outline"}
                                      onClick={() =>
                                        setBinding({
                                          ...binding,
                                          modifier: on
                                            ? binding.modifier & ~m.bit
                                            : binding.modifier | m.bit,
                                        })
                                      }
                                    >
                                      {m.label}
                                    </Button>
                                  );
                                })}
                              </div>

                              <div className="sm:col-span-3">
                                <Button
                                  type="button"
                                  size="sm"
                                  variant={isCapturing ? "destructive" : "secondary"}
                                  className="w-full"
                                  onClick={() =>
                                    setCapturingTrigger(isCapturing ? null : meta.key)
                                  }
                                >
                                  {isCapturing ? "请按下键盘按键…" : "🎯 按键录制"}
                                </Button>
                              </div>
                            </div>
                          )}

                          {/* 2. 多媒体与系统控制编辑器 */}
                          {binding.kind === "consumer" && (
                            <div className="flex items-center gap-2 pt-1">
                              <Volume2 className="h-4 w-4 shrink-0 text-primary" />
                              <SelectMenu
                                fullWidth
                                size="sm"
                                searchable={false}
                                ariaLabel="选择多媒体控制功能"
                                value={String(binding.consumerUsage || 0x00e9)}
                                options={CONSUMER_OPTIONS.map((c) => ({
                                  value: String(c.usage),
                                  label: c.label,
                                }))}
                                onValueChange={(val) =>
                                  setBinding({ ...binding, consumerUsage: Number(val) })
                                }
                              />
                            </div>
                          )}

                          {/* 3. 鼠标垂直滚轮 / 横向滚轮平移 / 点击编辑器 */}
                          {binding.kind === "mouse" && (
                            <div className="grid grid-cols-1 items-end gap-2.5 pt-1 sm:grid-cols-12">
                              <div className="sm:col-span-7">
                                <FormField label="鼠标动作子类型">
                                  <SelectMenu
                                    fullWidth
                                    size="sm"
                                    searchable={false}
                                    ariaLabel="选择鼠标动作"
                                    value={`${binding.mouseSubkind}:${
                                      binding.mouseSubkind === 2
                                        ? binding.mouseAmount || 1
                                        : binding.mouseAmount >= 0
                                          ? "pos"
                                          : "neg"
                                    }`}
                                    options={[
                                      { value: "0:neg", label: "🖱 垂直滚轮向下滚动（浏览长网页/代码）" },
                                      { value: "0:pos", label: "🖱 垂直滚轮向上滚动" },
                                      { value: "1:pos", label: "↔ 横向滚轮向右平移（Excel / Figma / 剪辑轨道）" },
                                      { value: "1:neg", label: "↔ 横向滚轮向左平移" },
                                      { value: "2:4", label: "鼠标中键点击" },
                                      { value: "2:1", label: "鼠标左键点击" },
                                      { value: "2:2", label: "鼠标右键点击" },
                                    ]}
                                    onValueChange={(val) => {
                                      const [skStr, dirStr] = val.split(":");
                                      const sk = Number(skStr);
                                      if (sk === 2) {
                                        setBinding({
                                          ...binding,
                                          mouseSubkind: 2,
                                          mouseAmount: Number(dirStr) || 1,
                                        });
                                      } else {
                                        const mag = Math.max(
                                          1,
                                          Math.abs(binding.mouseAmount) || 2
                                        );
                                        setBinding({
                                          ...binding,
                                          mouseSubkind: sk,
                                          mouseAmount: dirStr === "neg" ? -mag : mag,
                                        });
                                      }
                                    }}
                                  />
                                </FormField>
                              </div>
                              {binding.mouseSubkind !== 2 && (
                                <div className="sm:col-span-5">
                                  <FormField label="每格滚动步幅 (1..8)">
                                    <Input
                                      type="number"
                                      min={1}
                                      max={8}
                                      value={Math.max(1, Math.abs(binding.mouseAmount) || 2)}
                                      onChange={(e) => {
                                        const mag = Math.max(
                                          1,
                                          Math.min(8, Number(e.target.value) || 1)
                                        );
                                        const sign = binding.mouseAmount < 0 ? -1 : 1;
                                        setBinding({
                                          ...binding,
                                          mouseAmount: sign * mag,
                                        });
                                      }}
                                    />
                                  </FormField>
                                </div>
                              )}
                            </div>
                          )}

                          {/* 4. 键盘内置硬件联动编辑器 */}
                          {binding.kind === "builtin" && (
                            <div className="flex items-center gap-2 pt-1">
                              <Music2 className="h-4 w-4 shrink-0 text-primary" />
                              <SelectMenu
                                fullWidth
                                size="sm"
                                searchable={false}
                                ariaLabel="选择键盘内置联动功能"
                                value={String(binding.builtinOp || 7)}
                                options={BUILTIN_OPTIONS.map((b) => ({
                                  value: String(b.op),
                                  label: b.label,
                                }))}
                                onValueChange={(val) =>
                                  setBinding({ ...binding, builtinOp: Number(val) })
                                }
                              />
                            </div>
                          )}
                        </div>
                      );
                    })}
                  </div>
                )}

                <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/70 pt-3">
                  <span className="inline-flex items-center gap-1.5 text-xs text-muted-foreground">
                    <Mouse className="h-3.5 w-3.5 text-primary" />
                    提示：可将「短按旋钮」设为「循环切换下一组旋钮预设」，一拧一按即可在音量、剪辑飞梭、画笔与滚轮间无缝切换。
                  </span>
                  <div className="flex items-center gap-2">
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      disabled={!dirty || saving}
                      onClick={() =>
                        snapshot && setDraft(structuredClone(snapshot.config))
                      }
                    >
                      撤销修改
                    </Button>
                    <Button
                      type="button"
                      size="sm"
                      disabled={!dirty || saving}
                      onClick={() => void handleSaveConfig()}
                    >
                      <Save className="mr-1.5 h-3.5 w-3.5" />
                      {saving ? "正在写入…" : "保存到键盘 NVS"}
                    </Button>
                  </div>
                </div>
              </>
            )}
          </CardContent>
        </Card>
      </div>
    </div>
  );
}
