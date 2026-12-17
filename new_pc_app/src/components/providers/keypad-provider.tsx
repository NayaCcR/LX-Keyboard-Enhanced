import React, {
  createContext,
  useCallback,
  useContext,
  useEffect,
  useMemo,
  useRef,
  useState,
} from "react";
import { listen } from "@tauri-apps/api/event";
import { useDeviceConnection } from "@/components/providers/device-provider";
import {
  isTauriRuntime,
  keypadConnect,
  keypadDisconnect,
  keypadGetHubState,
  keypadSetHubOptions,
  keypadSimTrigger,
  type KeypadActiveModule,
  type KeypadDockSide,
  type KeypadHubSnapshot,
  type KeypadRealtimeEvent,
  type KeypadSimAction,
} from "@/lib/tauri";

export type MagneticPreviewDock = "auto" | "left" | "right" | "detached";
export type MagneticPreviewModule = "auto" | "screen" | "matrix";

export interface MagneticSnapPopupState {
  id: number;
  kind: "attach" | "detach" | "swap";
  side: KeypadDockSide;
  module: KeypadActiveModule;
  isSimulated: boolean;
  hostLabel: string;
  title: string;
  subtitle: string;
}

export interface KeypadHubContextValue {
  hub: KeypadHubSnapshot;
  refreshHub: () => Promise<KeypadHubSnapshot>;
  connectToHost: (host: string, port?: number) => Promise<void>;
  disconnectHub: () => Promise<void>;
  updateHubOptions: (opts: {
    autoConnect?: boolean;
    pushStats?: boolean;
    injectKeys?: boolean;
  }) => Promise<void>;

  /** 实机是否已检测到磁吸或无线连接（I2C 0x50 或 HUBKB WebSocket） */
  hardwareAttached: boolean;
  hardwareSide: KeypadDockSide;
  hardwareModule: KeypadActiveModule;

  /** 当前工作台/灯光画布生效的磁吸状态（支持实机自动驱动与手动预览体验） */
  previewDock: MagneticPreviewDock;
  previewModule: MagneticPreviewModule;
  effectiveAttached: boolean;
  effectiveSide: KeypadDockSide;
  effectiveModule: KeypadActiveModule;

  /** 吸附接缝冲击波计数（每次吸合或热更换递增，驱动灯光画布接缝光波） */
  seamWaveEpoch: number;
  /** 全局磁吸飞入浮窗状态 */
  snapPopup: MagneticSnapPopupState | null;
  dismissSnapPopup: () => void;

  /** 触发预览或实机侧向/模块切换，并播放磁吸飞入弹窗与接缝冲击波 */
  triggerMagneticPreview: (
    dock: MagneticPreviewDock,
    moduleOverride?: MagneticPreviewModule
  ) => void;
  replaySnapPopup: () => void;

  /** 无硬件全功能后端仿真触发（模拟左吸/右吸/分离/热插拔换盖板/插拔虚拟U盘/按下轴座按键） */
  triggerHardwareSim: (action: KeypadSimAction, keyIndex?: number) => Promise<void>;
  /** 延时触发模拟吸附（便于关闭抽屉或切到任意页面体验自动吸合弹窗） */
  scheduleDelayedSimSnap: (side: KeypadDockSide, delaySeconds?: number) => void;
  delayedSnapSecondsLeft: number | null;

  /** 磁吸机械咔哒音效开关 */
  snapSoundEnabled: boolean;
  setSnapSoundEnabled: (enabled: boolean) => void;

  /** 最近一次在上位机裁剪预览的 480×854 壁纸 DataURL（同步渲染到虚拟 5 寸副屏） */
  wallpaperPreviewUrl: string | null;
  setWallpaperPreviewUrl: (url: string | null) => void;
}

const SOUND_STORAGE_KEY = "lx_magnetic_snap_sound_v1";
const WALLPAPER_PREVIEW_KEY = "lx_keypad_wallpaper_thumb_v1";

const INITIAL_HUB_STATE: KeypadHubSnapshot = {
  connected: false,
  connecting: false,
  simulated: false,
  host: "",
  port: 80,
  autoConnect: true,
  pushStats: true,
  injectKeys: true,
  lastError: null,
  discovered: [],
  status: null,
  pcTelemetry: {
    cpu: 12,
    mem: 46,
    memUsedMb: 15000,
    memTotalMb: 32768,
    netUpKbps: 8.5,
    netDownKbps: 124.0,
    title: "",
    artist: "",
    playing: false,
  },
  voiceLogs: [],
  pressedMask: 0,
};

const KeypadHubContext = createContext<KeypadHubContextValue | null>(null);

/** WebAudio 合成清脆双瞬态磁吸金属触点吸合音效（无需外部音频资源） */
function playMagneticSnapAudio(kind: "attach" | "detach" | "swap") {
  if (typeof window === "undefined") return;
  try {
    const AudioCtx =
      window.AudioContext ||
      (window as unknown as { webkitAudioContext?: typeof AudioContext }).webkitAudioContext;
    if (!AudioCtx) return;
    const ctx = new AudioCtx();
    const now = ctx.currentTime;

    if (kind === "attach") {
      // 1) 低频磁吸沉稳吸附声 (110Hz -> 58Hz)
      const sub = ctx.createOscillator();
      const subGain = ctx.createGain();
      sub.type = "sine";
      sub.frequency.setValueAtTime(125, now);
      sub.frequency.exponentialRampToValueAtTime(56, now + 0.09);
      subGain.gain.setValueAtTime(0.001, now);
      subGain.gain.linearRampToValueAtTime(0.18, now + 0.008);
      subGain.gain.exponentialRampToValueAtTime(0.001, now + 0.11);
      sub.connect(subGain).connect(ctx.destination);
      sub.start(now);
      sub.stop(now + 0.12);

      // 2) Pogo 镀金顶针金属清脆叩击声 + 科技感双音和弦
      const click = ctx.createOscillator();
      const clickGain = ctx.createGain();
      click.type = "triangle";
      click.frequency.setValueAtTime(1320, now + 0.014);
      click.frequency.exponentialRampToValueAtTime(1760, now + 0.085);
      clickGain.gain.setValueAtTime(0.001, now + 0.014);
      clickGain.gain.linearRampToValueAtTime(0.11, now + 0.02);
      clickGain.gain.exponentialRampToValueAtTime(0.001, now + 0.13);
      click.connect(clickGain).connect(ctx.destination);
      click.start(now + 0.014);
      click.stop(now + 0.14);
    } else if (kind === "swap") {
      const osc = ctx.createOscillator();
      const gain = ctx.createGain();
      osc.type = "triangle";
      osc.frequency.setValueAtTime(880, now);
      osc.frequency.exponentialRampToValueAtTime(1480, now + 0.09);
      gain.gain.setValueAtTime(0.09, now);
      gain.gain.exponentialRampToValueAtTime(0.001, now + 0.11);
      osc.connect(gain).connect(ctx.destination);
      osc.start(now);
      osc.stop(now + 0.12);
    } else {
      const osc = ctx.createOscillator();
      const gain = ctx.createGain();
      osc.type = "sine";
      osc.frequency.setValueAtTime(520, now);
      osc.frequency.exponentialRampToValueAtTime(220, now + 0.09);
      gain.gain.setValueAtTime(0.09, now);
      gain.gain.exponentialRampToValueAtTime(0.001, now + 0.1);
      osc.connect(gain).connect(ctx.destination);
      osc.start(now);
      osc.stop(now + 0.11);
    }

    window.setTimeout(() => {
      void ctx.close().catch(() => {});
    }, 260);
  } catch {
    // 浏览器自动播放策略未解锁时静默忽略
  }
}

export function KeypadHubProvider({ children }: { children: React.ReactNode }) {
  const desktopReady = isTauriRuntime();
  const { overview } = useDeviceConnection();

  const [hub, setHub] = useState<KeypadHubSnapshot>(INITIAL_HUB_STATE);
  const [previewDock, setPreviewDock] = useState<MagneticPreviewDock>("auto");
  const [previewModule, setPreviewModule] = useState<MagneticPreviewModule>("auto");
  const [seamWaveEpoch, setSeamWaveEpoch] = useState<number>(0);
  const [snapPopup, setSnapPopup] = useState<MagneticSnapPopupState | null>(null);
  const [delayedSnapSecondsLeft, setDelayedSnapSecondsLeft] = useState<number | null>(null);
  const delayedTimerRef = useRef<number | null>(null);

  const [snapSoundEnabled, setSnapSoundEnabledState] = useState<boolean>(() => {
    try {
      const v = window.localStorage.getItem(SOUND_STORAGE_KEY);
      return v === null ? true : v === "1";
    } catch {
      return true;
    }
  });

  const [wallpaperPreviewUrl, setWallpaperPreviewUrlState] = useState<string | null>(() => {
    try {
      return window.localStorage.getItem(WALLPAPER_PREVIEW_KEY);
    } catch {
      return null;
    }
  });

  const setSnapSoundEnabled = useCallback((enabled: boolean) => {
    setSnapSoundEnabledState(enabled);
    try {
      window.localStorage.setItem(SOUND_STORAGE_KEY, enabled ? "1" : "0");
    } catch {
      // ignore
    }
  }, []);

  const setWallpaperPreviewUrl = useCallback((url: string | null) => {
    setWallpaperPreviewUrlState(url);
    try {
      if (url) {
        window.localStorage.setItem(WALLPAPER_PREVIEW_KEY, url);
      } else {
        window.localStorage.removeItem(WALLPAPER_PREVIEW_KEY);
      }
    } catch {
      // ignore quota errors
    }
  }, []);

  const soundRef = useRef(snapSoundEnabled);
  soundRef.current = snapSoundEnabled;
  const popupSeqRef = useRef(1);

  const refreshHub = useCallback(async () => {
    const next = await keypadGetHubState();
    setHub(next);
    return next;
  }, []);

  const hardwareAttached = Boolean(hub.connected || overview?.status?.keypadAttached);
  const hardwareSide: KeypadDockSide =
    hub.status?.side === "left" ? "left" : "right";
  const hardwareModule: KeypadActiveModule =
    hub.status?.module === "matrix" ? "matrix" : "screen";

  const effectiveAttached =
    previewDock === "auto" ? hardwareAttached : previewDock !== "detached";
  const effectiveSide: KeypadDockSide =
    previewDock === "left"
      ? "left"
      : previewDock === "right"
        ? "right"
        : hardwareSide;
  const effectiveModule: KeypadActiveModule =
    previewModule === "auto" ? hardwareModule : previewModule;

  const fireSnapPopup = useCallback(
    (params: {
      kind: "attach" | "detach" | "swap";
      side: KeypadDockSide;
      module: KeypadActiveModule;
      isSimulated: boolean;
      hostLabel?: string;
    }) => {
      const sideText = params.side === "left" ? "左侧磁吸触点" : "右侧磁吸触点";
      const modText =
        params.module === "matrix" ? "74HC165D 机械轴座" : "5.0\" IPS 触控副屏";

      let title = `小键盘已从${sideText}吸合`;
      let subtitle = `当前模块：${modText} · 灯效与无线中枢已同步就绪`;
      if (params.kind === "swap") {
        title = `磁吸模块已热更换为「${modText}」`;
        subtitle = `位置：主键盘${sideText} · 免重启自适应切换完成`;
      } else if (params.kind === "detach") {
        title = "磁吸小键盘已分离";
        subtitle = "主键盘边缘灯效与按键矩阵已恢复独立 80 键形态";
      }

      if (soundRef.current) {
        playMagneticSnapAudio(params.kind);
      }
      if (params.kind === "attach" || params.kind === "swap") {
        setSeamWaveEpoch((n) => n + 1);
      }

      popupSeqRef.current += 1;
      setSnapPopup({
        id: popupSeqRef.current,
        kind: params.kind,
        side: params.side,
        module: params.module,
        isSimulated: params.isSimulated,
        hostLabel:
          params.hostLabel ||
          (hub.connected && hub.host
            ? `Wi-Fi ${hub.host}`
            : overview?.status?.keypadAttached
              ? "I2C 0x50 触点直连"
              : "交互动效预览"),
        title,
        subtitle,
      });
    },
    [hub.connected, hub.host, overview?.status?.keypadAttached]
  );

  // 监听实机热插拔与模块热更换边沿，自动弹出磁吸飞入卡片！
  const prevHwRef = useRef<{
    initialized: boolean;
    attached: boolean;
    side: KeypadDockSide;
    module: KeypadActiveModule;
  }>({
    initialized: false,
    attached: false,
    side: "right",
    module: "screen",
  });

  useEffect(() => {
    const prev = prevHwRef.current;
    if (!prev.initialized) {
      prevHwRef.current = {
        initialized: true,
        attached: hardwareAttached,
        side: hardwareSide,
        module: hardwareModule,
      };
      if (hardwareAttached) {
        fireSnapPopup({
          kind: "attach",
          side: hardwareSide,
          module: hardwareModule,
          isSimulated: false,
        });
      }
      return;
    }

    if (hardwareAttached !== prev.attached) {
      prevHwRef.current = {
        initialized: true,
        attached: hardwareAttached,
        side: hardwareSide,
        module: hardwareModule,
      };
      // 实机发生插拔时自动切回 auto 跟随实机
      setPreviewDock("auto");
      setPreviewModule("auto");
      fireSnapPopup({
        kind: hardwareAttached ? "attach" : "detach",
        side: hardwareSide,
        module: hardwareModule,
        isSimulated: false,
      });
      return;
    }

    if (hardwareAttached && (hardwareModule !== prev.module || hardwareSide !== prev.side)) {
      const sideChanged = hardwareSide !== prev.side;
      prevHwRef.current = {
        initialized: true,
        attached: hardwareAttached,
        side: hardwareSide,
        module: hardwareModule,
      };
      fireSnapPopup({
        kind: sideChanged ? "attach" : "swap",
        side: hardwareSide,
        module: hardwareModule,
        isSimulated: false,
      });
    }
  }, [fireSnapPopup, hardwareAttached, hardwareModule, hardwareSide]);

  // 订阅 Tauri 实时 WebSocket 事件（< 50ms 响应）与后台轮询
  useEffect(() => {
    void refreshHub();
    const timer = window.setInterval(() => {
      void refreshHub();
    }, 2200);

    let unlisten: (() => void) | undefined;
    if (desktopReady) {
      void listen<KeypadRealtimeEvent>("lx://keypad-event", (ev) => {
        const p = ev.payload;
        if (p.kind === "matrix_key" && p.keyIndex !== null && p.keyPressed !== null) {
          const bit = p.keyIndex;
          const down = p.keyPressed;
          setHub((prev) => {
            const nextMask =
              bit < 31
                ? down
                  ? prev.pressedMask | (1 << bit)
                  : prev.pressedMask & ~(1 << bit)
                : prev.pressedMask;
            return { ...prev, pressedMask: nextMask };
          });
          return;
        }
        void refreshHub();
      }).then((fn) => {
        unlisten = fn;
      });
    }

    return () => {
      window.clearInterval(timer);
      unlisten?.();
    };
  }, [desktopReady, refreshHub]);

  const triggerMagneticPreview = useCallback(
    (dock: MagneticPreviewDock, moduleOverride?: MagneticPreviewModule) => {
      const nextModPref = moduleOverride ?? previewModule;
      const resolvedMod: KeypadActiveModule =
        nextModPref === "auto" ? hardwareModule : nextModPref;

      setPreviewDock(dock);
      if (moduleOverride !== undefined) {
        setPreviewModule(moduleOverride);
      }

      if (dock === "detached") {
        fireSnapPopup({
          kind: "detach",
          side: effectiveSide,
          module: resolvedMod,
          isSimulated: !hardwareAttached,
        });
      } else if (dock === "auto") {
        if (hardwareAttached) {
          fireSnapPopup({
            kind: "attach",
            side: hardwareSide,
            module: resolvedMod,
            isSimulated: false,
          });
        }
      } else {
        const isJustModuleSwap =
          effectiveAttached && dock === effectiveSide && moduleOverride !== undefined;
        fireSnapPopup({
          kind: isJustModuleSwap ? "swap" : "attach",
          side: dock,
          module: resolvedMod,
          isSimulated: !hardwareAttached,
        });
      }
    },
    [
      effectiveAttached,
      effectiveSide,
      fireSnapPopup,
      hardwareAttached,
      hardwareModule,
      hardwareSide,
      previewModule,
    ]
  );

  const replaySnapPopup = useCallback(() => {
    const side = effectiveAttached ? effectiveSide : "right";
    const mod = effectiveModule;
    if (!effectiveAttached) {
      setPreviewDock("right");
    }
    fireSnapPopup({
      kind: "attach",
      side,
      module: mod,
      isSimulated: !hardwareAttached,
    });
  }, [effectiveAttached, effectiveModule, effectiveSide, fireSnapPopup, hardwareAttached]);

  const dismissSnapPopup = useCallback(() => {
    setSnapPopup(null);
  }, []);

  const connectToHost = useCallback(async (host: string, port = 80) => {
    const next = await keypadConnect(host, port);
    setHub(next);
  }, []);

  const disconnectHub = useCallback(async () => {
    const next = await keypadDisconnect();
    setHub(next);
  }, []);

  const triggerHardwareSim = useCallback(
    async (action: KeypadSimAction, keyIndex?: number) => {
      if (!desktopReady) {
        if (action === "snap_left") triggerMagneticPreview("left");
        else if (action === "snap_right") triggerMagneticPreview("right");
        else if (action === "detach") triggerMagneticPreview("detached");
        else if (action === "swap_screen") triggerMagneticPreview(effectiveSide, "screen");
        else if (action === "swap_matrix") triggerMagneticPreview(effectiveSide, "matrix");
        return;
      }
      setPreviewDock("auto");
      setPreviewModule("auto");
      const next = await keypadSimTrigger(action, keyIndex);
      setHub(next);
    },
    [desktopReady, effectiveSide, triggerMagneticPreview]
  );

  const scheduleDelayedSimSnap = useCallback(
    (side: KeypadDockSide, delaySeconds = 3) => {
      if (delayedTimerRef.current !== null) {
        window.clearInterval(delayedTimerRef.current);
      }
      // 先确保处于分离态，这样倒计时结束吸合时能完整触发 0 -> 1 磁吸边沿动效！
      if (hub.simulated && hub.connected) {
        void keypadDisconnect().then(setHub).catch(() => {});
      }
      setPreviewDock("auto");
      let left = Math.max(1, Math.round(delaySeconds));
      setDelayedSnapSecondsLeft(left);
      delayedTimerRef.current = window.setInterval(() => {
        left -= 1;
        if (left <= 0) {
          if (delayedTimerRef.current !== null) {
            window.clearInterval(delayedTimerRef.current);
            delayedTimerRef.current = null;
          }
          setDelayedSnapSecondsLeft(null);
          void triggerHardwareSim(side === "left" ? "snap_left" : "snap_right");
        } else {
          setDelayedSnapSecondsLeft(left);
        }
      }, 1000);
    },
    [hub.connected, hub.simulated, triggerHardwareSim]
  );

  useEffect(() => {
    return () => {
      if (delayedTimerRef.current !== null) {
        window.clearInterval(delayedTimerRef.current);
      }
    };
  }, []);

  const updateHubOptions = useCallback(
    async (opts: { autoConnect?: boolean; pushStats?: boolean; injectKeys?: boolean }) => {
      const next = await keypadSetHubOptions(opts);
      setHub(next);
    },
    []
  );

  const value = useMemo<KeypadHubContextValue>(
    () => ({
      hub,
      refreshHub,
      connectToHost,
      disconnectHub,
      updateHubOptions,
      hardwareAttached,
      hardwareSide,
      hardwareModule,
      previewDock,
      previewModule,
      effectiveAttached,
      effectiveSide,
      effectiveModule,
      seamWaveEpoch,
      snapPopup,
      dismissSnapPopup,
      triggerMagneticPreview,
      replaySnapPopup,
      triggerHardwareSim,
      scheduleDelayedSimSnap,
      delayedSnapSecondsLeft,
      snapSoundEnabled,
      setSnapSoundEnabled,
      wallpaperPreviewUrl,
      setWallpaperPreviewUrl,
    }),
    [
      connectToHost,
      disconnectHub,
      dismissSnapPopup,
      effectiveAttached,
      effectiveModule,
      effectiveSide,
      hardwareAttached,
      hardwareModule,
      hardwareSide,
      hub,
      previewDock,
      previewModule,
      refreshHub,
      replaySnapPopup,
      scheduleDelayedSimSnap,
      seamWaveEpoch,
      setSnapSoundEnabled,
      setWallpaperPreviewUrl,
      snapPopup,
      snapSoundEnabled,
      delayedSnapSecondsLeft,
      triggerHardwareSim,
      triggerMagneticPreview,
      updateHubOptions,
      wallpaperPreviewUrl,
    ]
  );

  return <KeypadHubContext.Provider value={value}>{children}</KeypadHubContext.Provider>;
}

export function useKeypadHub(): KeypadHubContextValue {
  const ctx = useContext(KeypadHubContext);
  if (!ctx) {
    throw new Error("useKeypadHub 必须在 KeypadHubProvider 内部调用");
  }
  return ctx;
}
