import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  EmptyState,
  Input,
  PageHeader,
  ProgressBar,
  SegmentedControl,
  Switch,
  Tabs,
  TabsContent,
  TabsList,
  TabsTrigger,
  useToast,
  type SegmentedOption,
} from "@nayaccr/ui";
import {
  Bot,
  ClipboardCopy,
  CloudSun,
  Cpu,
  Download,
  FileText,
  Folder,
  FolderPlus,
  Gauge,
  Grid3X3,
  HardDrive,
  ImagePlus,
  Keyboard,
  Magnet,
  Mic,
  MicOff,
  MonitorSmartphone,
  Music2,
  Play,
  Plus,
  Power,
  RefreshCw,
  RotateCcw,
  Save,
  Send,
  Sparkles,
  Square,
  Trash2,
  Upload,
  Usb,
  Wifi,
} from "lucide-react";
import { useKeypadHub } from "@/components/providers/keypad-provider";
import {
  keypadClearWallpaper,
  keypadFsAction,
  keypadFsDownload,
  keypadFsList,
  keypadFsSpeedTest,
  keypadFsUpload,
  keypadListUsbDevices,
  keypadPlayMacro,
  keypadReadConfig,
  keypadReadKeymap,
  keypadReadMacros,
  keypadSaveConfig,
  keypadSaveKeymap,
  keypadSaveMacros,
  keypadSetLed,
  keypadSetWifi,
  keypadSystemAction,
  keypadUploadWallpaperRgb565,
  keypadVoiceAction,
  type KeypadFsEntry,
  type KeypadFsListResponse,
  type KeypadKeyBinding,
  type KeypadMacroItem,
  type KeypadMacroStep,
  type KeypadRemoteConfig,
  type KeypadSpeedTestResult,
  type KeypadUsbOverview,
} from "@/lib/tauri";

const WALLPAPER_W = 480;
const WALLPAPER_H = 854;

/** 浏览器 KeyboardEvent.code -> 标准 USB HID Usage ID */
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
  Backspace: { hid: 0x2a, label: "Bksp" },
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
  CapsLock: { hid: 0x39, label: "Caps" },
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
  Insert: { hid: 0x49, label: "Ins" },
  Home: { hid: 0x4a, label: "Home" },
  PageUp: { hid: 0x4b, label: "PgUp" },
  Delete: { hid: 0x4c, label: "Del" },
  End: { hid: 0x4d, label: "End" },
  PageDown: { hid: 0x4e, label: "PgDn" },
  ArrowRight: { hid: 0x4f, label: "→" },
  ArrowLeft: { hid: 0x50, label: "←" },
  ArrowDown: { hid: 0x51, label: "↓" },
  ArrowUp: { hid: 0x52, label: "↑" },
  NumLock: { hid: 0x53, label: "Num" },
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
  NumpadDecimal: { hid: 0x63, label: "Num ." },
};

const HID_TO_NAME: Record<number, string> = Object.values(DOM_CODE_TO_HID).reduce(
  (acc, item) => {
    if (!acc[item.hid]) acc[item.hid] = item.label;
    return acc;
  },
  {} as Record<number, string>
);

function formatCombo(mod: number, key: number): string {
  const parts: string[] = [];
  if (mod & 0x11) parts.push("Ctrl");
  if (mod & 0x22) parts.push("Shift");
  if (mod & 0x44) parts.push("Alt");
  if (mod & 0x88) parts.push("Win");
  if (key) parts.push(HID_TO_NAME[key] ?? `0x${key.toString(16).toUpperCase()}`);
  return parts.length > 0 ? parts.join(" + ") : "未绑定";
}

function formatBytes(bytes: number): string {
  if (bytes <= 0) return "0 B";
  if (bytes >= 1024 * 1024 * 1024) return `${(bytes / 1024 ** 3).toFixed(2)} GB`;
  if (bytes >= 1024 * 1024) return `${(bytes / 1024 ** 2).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

const DEFAULT_21_KEYMAP: KeypadKeyBinding[] = [
  { index: 0, label: "Esc", mod: 0, key: 0x29, macroName: "" },
  { index: 1, label: "Tab", mod: 0, key: 0x2b, macroName: "" },
  { index: 2, label: "Bksp", mod: 0, key: 0x2a, macroName: "" },
  { index: 3, label: "复制", mod: 1, key: 0x06, macroName: "复制" },
  { index: 4, label: "Num", mod: 0, key: 0x53, macroName: "" },
  { index: 5, label: "/", mod: 0, key: 0x54, macroName: "" },
  { index: 6, label: "*", mod: 0, key: 0x55, macroName: "" },
  { index: 7, label: "-", mod: 0, key: 0x56, macroName: "" },
  { index: 8, label: "7", mod: 0, key: 0x5f, macroName: "" },
  { index: 9, label: "8", mod: 0, key: 0x60, macroName: "" },
  { index: 10, label: "9", mod: 0, key: 0x61, macroName: "" },
  { index: 11, label: "+", mod: 0, key: 0x57, macroName: "" },
  { index: 12, label: "4", mod: 0, key: 0x5c, macroName: "" },
  { index: 13, label: "5", mod: 0, key: 0x5d, macroName: "" },
  { index: 14, label: "6", mod: 0, key: 0x5e, macroName: "" },
  { index: 15, label: "1", mod: 0, key: 0x59, macroName: "" },
  { index: 16, label: "2", mod: 0, key: 0x5a, macroName: "" },
  { index: 17, label: "3", mod: 0, key: 0x5b, macroName: "" },
  { index: 18, label: "Enter", mod: 0, key: 0x58, macroName: "" },
  { index: 19, label: "0", mod: 0, key: 0x62, macroName: "" },
  { index: 20, label: ".", mod: 0, key: 0x63, macroName: "" },
];

const MATRIX_GRID_SLOTS: ReadonlyArray<{
  index: number;
  colSpan?: string;
  rowSpan?: string;
}> = [
  { index: 0 },
  { index: 1 },
  { index: 2 },
  { index: 3 },
  { index: 4 },
  { index: 5 },
  { index: 6 },
  { index: 7 },
  { index: 8 },
  { index: 9 },
  { index: 10 },
  { index: 11, rowSpan: "row-span-2" },
  { index: 12 },
  { index: 13 },
  { index: 14 },
  { index: 15 },
  { index: 16 },
  { index: 17 },
  { index: 18, rowSpan: "row-span-2" },
  { index: 19, colSpan: "col-span-2" },
  { index: 20 },
];

const SIDE_OPTIONS: ReadonlyArray<SegmentedOption<string>> = [
  { value: "left", label: "◀ 左侧磁吸触点" },
  { value: "right", label: "右侧磁吸触点 ▶" },
];

const MODULE_MODE_OPTIONS: ReadonlyArray<SegmentedOption<string>> = [
  { value: "0", label: "自动热插拔识别" },
  { value: "1", label: "5.0\" 触控副屏" },
  { value: "2", label: "74HC165D 机械轴座" },
];

export function KeypadPage() {
  const { toast } = useToast();
  const {
    hub,
    connectToHost,
    disconnectHub,
    updateHubOptions,
    effectiveSide,
    effectiveModule,
    triggerMagneticPreview,
    replaySnapPopup,
    setWallpaperPreviewUrl,
  } = useKeypadHub();

  const [hostInput, setHostInput] = useState<string>(hub.host || "192.168.4.1");
  const [activeTab, setActiveTab] = useState<string>("wallpaper");

  // 远端完整配置状态
  const [cfg, setCfg] = useState<KeypadRemoteConfig>({
    brightness: 80,
    volume: 70,
    mic_gain_db: 30,
    led_on: 1,
    led_mode: 4,
    led_brightness: 60,
    led_hue: 160,
    led_speed: 50,
    module_mode: 0,
    dock_side: 0,
    stt_base: "https://api.openai.com/v1",
    stt_model: "whisper-1",
    llm_base: "https://api.deepseek.com/v1",
    llm_model: "deepseek-chat",
    tts_base: "https://api.openai.com/v1",
    tts_model: "tts-1",
    tts_voice: "alloy",
    weather_city: "深圳",
    latitude: 22.5431,
    longitude: 114.0579,
  });
  const [cfgLoading, setCfgLoading] = useState(false);

  // Tab 1: 480x854 壁纸交互式裁剪状态
  const canvasRef = useRef<HTMLCanvasElement | null>(null);
  const loadedImageRef = useRef<HTMLImageElement | null>(null);
  const [hasLoadedImage, setHasLoadedImage] = useState(false);
  const [cropZoom, setCropZoom] = useState<number>(1);
  const [cropPan, setCropPan] = useState<{ x: number; y: number }>({ x: 0, y: 0 });
  const dragRef = useRef<{ active: boolean; startX: number; startY: number; panX: number; panY: number }>({
    active: false,
    startX: 0,
    startY: 0,
    panX: 0,
    panY: 0,
  });
  const [uploadingBg, setUploadingBg] = useState(false);

  // Tab 2: 21 键轴座映射 & 可视化按键宏录制器
  const [keymap, setKeymap] = useState<KeypadKeyBinding[]>(DEFAULT_21_KEYMAP);
  const [selectedKeySlot, setSelectedKeySlot] = useState<number>(0);
  const [capturingSingleKey, setCapturingSingleKey] = useState(false);

  const [macros, setMacros] = useState<KeypadMacroItem[]>([
    { name: "复制", steps: [{ mod: 1, key: 0x06, delay: 30 }] },
    { name: "粘贴", steps: [{ mod: 1, key: 0x19, delay: 30 }] },
    { name: "剪切", steps: [{ mod: 1, key: 0x1b, delay: 30 }] },
    { name: "保存", steps: [{ mod: 1, key: 0x16, delay: 30 }] },
  ]);
  const [newMacroName, setNewMacroName] = useState<string>("一键截图");
  const [recordingMacro, setRecordingMacro] = useState(false);
  const [recordedSteps, setRecordedSteps] = useState<KeypadMacroStep[]>([]);

  // Tab 3: 无线 USB HUB 与文件管理器
  const [usbOverview, setUsbOverview] = useState<KeypadUsbOverview | null>(null);
  const [fsRoot, setFsRoot] = useState<"/usb" | "/storage">("/storage");
  const [fsPath, setFsPath] = useState<string>("/storage");
  const [fsData, setFsData] = useState<KeypadFsListResponse | null>(null);
  const [fsLoading, setFsLoading] = useState(false);
  const [clipboardPath, setClipboardPath] = useState<string | null>(null);
  const [newFolderName, setNewFolderName] = useState<string>("");
  const [speedResult, setSpeedResult] = useState<KeypadSpeedTestResult | null>(null);
  const [speedTesting, setSpeedTesting] = useState(false);

  // Tab 4: AI 语音对话与 Wi-Fi
  const [wifiSsid, setWifiSsid] = useState<string>("");
  const [wifiPass, setWifiPass] = useState<string>("");
  const [voicePrompt, setVoicePrompt] = useState<string>("");

  useEffect(() => {
    if (hub.host && (!hostInput || hostInput === "192.168.4.1")) {
      setHostInput(hub.port && hub.port !== 80 ? `${hub.host}:${hub.port}` : hub.host);
    }
  }, [hostInput, hub.host, hub.port]);

  const loadAllRemoteData = useCallback(async () => {
    if (!hub.connected && !hub.host) return;
    setCfgLoading(true);
    try {
      const [remoteCfg, remoteMacros, remoteKeymap, remoteUsb] = await Promise.all([
        keypadReadConfig().catch(() => null),
        keypadReadMacros().catch(() => null),
        keypadReadKeymap().catch(() => null),
        keypadListUsbDevices().catch(() => null),
      ]);
      if (remoteCfg) {
        setCfg((prev) => ({ ...prev, ...remoteCfg }));
        if (remoteCfg.wifi_ssid) setWifiSsid(remoteCfg.wifi_ssid);
      }
      if (remoteMacros && remoteMacros.length > 0) {
        setMacros(remoteMacros);
      }
      if (remoteKeymap && remoteKeymap.length > 0) {
        setKeymap(remoteKeymap);
      }
      if (remoteUsb) {
        setUsbOverview(remoteUsb);
      }
    } finally {
      setCfgLoading(false);
    }
  }, [hub.connected, hub.host]);

  useEffect(() => {
    if (hub.connected) {
      void loadAllRemoteData();
    }
  }, [hub.connected, loadAllRemoteData]);

  // 绘制 480×854 裁剪画布
  const redrawCropCanvas = useCallback(() => {
    const canvas = canvasRef.current;
    if (!canvas) return;
    const ctx = canvas.getContext("2d");
    if (!ctx) return;

    ctx.fillStyle = "#07101e";
    ctx.fillRect(0, 0, WALLPAPER_W, WALLPAPER_H);

    const img = loadedImageRef.current;
    if (!img) {
      const grad = ctx.createLinearGradient(0, 0, WALLPAPER_W, WALLPAPER_H);
      grad.addColorStop(0, "#0b172a");
      grad.addColorStop(0.5, "#0f2942");
      grad.addColorStop(1, "#1e1b4b");
      ctx.fillStyle = grad;
      ctx.fillRect(0, 0, WALLPAPER_W, WALLPAPER_H);
      ctx.fillStyle = "rgba(148, 163, 184, 0.7)";
      ctx.font = "600 22px system-ui, sans-serif";
      ctx.textAlign = "center";
      ctx.fillText("拖入或选择图片 (480 × 854)", WALLPAPER_W / 2, WALLPAPER_H / 2 - 10);
      ctx.font = "16px system-ui, sans-serif";
      ctx.fillText("支持拖动平移、缩放构图并直传 RGB565", WALLPAPER_W / 2, WALLPAPER_H / 2 + 24);
      return;
    }

    const baseScale = Math.max(WALLPAPER_W / img.width, WALLPAPER_H / img.height);
    const scale = baseScale * cropZoom;
    const drawW = img.width * scale;
    const drawH = img.height * scale;
    const dx = (WALLPAPER_W - drawW) / 2 + cropPan.x;
    const dy = (WALLPAPER_H - drawH) / 2 + cropPan.y;

    ctx.imageSmoothingEnabled = true;
    ctx.imageSmoothingQuality = "high";
    ctx.drawImage(img, dx, dy, drawW, drawH);
  }, [cropPan.x, cropPan.y, cropZoom]);

  useEffect(() => {
    redrawCropCanvas();
  }, [redrawCropCanvas]);

  const handleSelectImageFile = (file: File | undefined) => {
    if (!file) return;
    const reader = new FileReader();
    reader.onload = () => {
      const img = new Image();
      img.onload = () => {
        loadedImageRef.current = img;
        setHasLoadedImage(true);
        setCropZoom(1);
        setCropPan({ x: 0, y: 0 });
        redrawCropCanvas();
      };
      img.src = String(reader.result);
    };
    reader.readAsDataURL(file);
  };

  const handleUploadWallpaper = async () => {
    const canvas = canvasRef.current;
    if (!canvas || !loadedImageRef.current) {
      toast({
        title: "请先选择一张图片",
        description: "支持任意 PNG / JPG / WebP / BMP 图片，自动裁剪编码为 480×854 RGB565。",
        variant: "warning",
      });
      return;
    }
    const ctx = canvas.getContext("2d");
    if (!ctx) return;

    const imgData = ctx.getImageData(0, 0, WALLPAPER_W, WALLPAPER_H).data;
    const rgb565 = new Uint8Array(WALLPAPER_W * WALLPAPER_H * 2);
    let dst = 0;
    for (let i = 0; i < imgData.length; i += 4) {
      const r = imgData[i];
      const g = imgData[i + 1];
      const b = imgData[i + 2];
      const px = ((r & 0xf8) << 8) | ((g & 0xfc) << 3) | (b >> 3);
      rgb565[dst++] = px & 0xff;
      rgb565[dst++] = (px >> 8) & 0xff;
    }

    // 同步保存一份轻量缩略图用于灯光工作台的虚拟 5 寸副屏实时渲染！
    setWallpaperPreviewUrl(canvas.toDataURL("image/jpeg", 0.72));

    if (!hub.connected && !hub.host) {
      toast({
        title: "已更新上位机虚拟 5 寸副屏壁纸预览",
        description: "连接实机小键盘后再次点击即可将 800 KB RGB565 壁纸写入 /storage/bg.raw。",
        variant: "default",
      });
      return;
    }

    setUploadingBg(true);
    try {
      await keypadUploadWallpaperRgb565(rgb565);
      toast({
        title: "副屏壁纸上传成功",
        description: "480×854 RGB565 壁纸已写入 /storage/bg.raw 并立即刷新屏幕。",
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "上传副屏壁纸失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setUploadingBg(false);
    }
  };

  // 单键捕获（轴座改键）与连续宏录制监听
  useEffect(() => {
    if (!capturingSingleKey && !recordingMacro) return;

    const onKeyDown = (ev: KeyboardEvent) => {
      if (
        ["ControlLeft", "ControlRight", "ShiftLeft", "ShiftRight", "AltLeft", "AltRight", "MetaLeft", "MetaRight"].includes(
          ev.code
        )
      ) {
        return;
      }
      ev.preventDefault();
      ev.stopPropagation();

      const mapped = DOM_CODE_TO_HID[ev.code];
      if (!mapped) return;

      let mod = 0;
      if (ev.ctrlKey) mod |= 0x01;
      if (ev.shiftKey) mod |= 0x02;
      if (ev.altKey) mod |= 0x04;
      if (ev.metaKey) mod |= 0x08;

      if (capturingSingleKey) {
        setKeymap((prev) =>
          prev.map((item) =>
            item.index === selectedKeySlot
              ? {
                  ...item,
                  mod,
                  key: mapped.hid,
                  macroName: "",
                  label: mod ? formatCombo(mod, mapped.hid).replace(/\s\+\s/g, "+") : mapped.label,
                }
              : item
          )
        );
        setCapturingSingleKey(false);
      } else if (recordingMacro) {
        setRecordedSteps((prev) =>
          prev.length >= 24 ? prev : [...prev, { mod, key: mapped.hid, delay: 35 }]
        );
      }
    };

    window.addEventListener("keydown", onKeyDown, true);
    return () => window.removeEventListener("keydown", onKeyDown, true);
  }, [capturingSingleKey, recordingMacro, selectedKeySlot]);

  // 文件列表刷新
  const refreshFs = useCallback(
    async (targetPath: string) => {
      if (!hub.connected && !hub.host) return;
      setFsLoading(true);
      try {
        const res = await keypadFsList(targetPath);
        setFsData(res);
        setFsPath(res.path || targetPath);
      } catch (err) {
        toast({
          title: "读取目录失败",
          description: err instanceof Error ? err.message : String(err),
          variant: "error",
        });
      } finally {
        setFsLoading(false);
      }
    },
    [hub.connected, hub.host, toast]
  );

  useEffect(() => {
    if (activeTab === "hub" && (hub.connected || hub.host)) {
      void keypadListUsbDevices().then(setUsbOverview).catch(() => {});
      void refreshFs(fsRoot);
    }
  }, [activeTab, fsRoot, hub.connected, hub.host, refreshFs]);

  const handleSaveSideAndModule = async (nextSide: string, nextModuleMode: number) => {
    const sideNum = nextSide === "left" ? 1 : 0;
    const nextCfg: KeypadRemoteConfig = {
      ...cfg,
      dock_side: sideNum,
      module_mode: nextModuleMode,
    };
    setCfg(nextCfg);

    const previewMod =
      nextModuleMode === 1 ? "screen" : nextModuleMode === 2 ? "matrix" : "auto";
    triggerMagneticPreview(nextSide === "left" ? "left" : "right", previewMod);

    if (hub.connected || hub.host) {
      try {
        await keypadSaveConfig(nextCfg);
        toast({
          title: "已同步磁吸方位与模块策略",
          description: `${nextSide === "left" ? "左侧磁吸" : "右侧磁吸"} · ${
            nextModuleMode === 0 ? "自动热更换识别" : nextModuleMode === 1 ? "5寸副屏" : "机械轴座"
          }`,
          variant: "success",
        });
      } catch (err) {
        toast({
          title: "写入小键盘配置失败",
          description: err instanceof Error ? err.message : String(err),
          variant: "error",
        });
      }
    }
  };

  const selectedKeyBinding = useMemo(
    () => keymap.find((k) => k.index === selectedKeySlot) ?? keymap[0] ?? DEFAULT_21_KEYMAP[0],
    [keymap, selectedKeySlot]
  );

  return (
    <div className="mx-auto w-full max-w-6xl space-y-5 p-4 sm:p-6">
      <PageHeader
        title="磁吸小键盘与副屏中枢"
        description="统一接管 ESP32-P4 + C6 模块化磁吸小键盘：支持左右双侧磁吸方位联动、5.0&quot; 触控副屏 / 74HC165D 机械轴座热更换、RGB565 壁纸裁剪、可视化按键宏录制与无线 USB HUB 文件管理。"
        actions={
          <div className="flex flex-wrap items-center gap-2">
            <Button type="button" variant="outline" size="sm" onClick={replaySnapPopup}>
              <Magnet className="mr-1.5 h-3.5 w-3.5 text-primary" />
              演示磁吸飞入动效
            </Button>
            {hub.connected && (
              <Button
                type="button"
                variant="outline"
                size="sm"
                disabled={cfgLoading}
                onClick={() => void loadAllRemoteData()}
              >
                <RefreshCw className={`mr-1.5 h-3.5 w-3.5 ${cfgLoading ? "animate-spin" : ""}`} />
                同步小键盘
              </Button>
            )}
          </div>
        }
      />

      {/* 顶部连接与物理形态总控卡片 */}
      <Card className="border-border/80 bg-card/85 shadow-sm backdrop-blur-md">
        <CardContent className="space-y-4 p-4 sm:p-5">
          <div className="flex flex-wrap items-center justify-between gap-3">
            <div className="flex flex-wrap items-center gap-2">
              <Badge variant={hub.connected ? "success" : "outline"}>
                {hub.connected
                  ? `已无线连接 · ${hub.host}:${hub.port}`
                  : hub.connecting
                    ? `正在握手 ${hub.host}…`
                    : "监听 UDP :3232 自动发现中"}
              </Badge>
              <Badge variant="secondary">
                当前形态：
                {effectiveModule === "matrix"
                  ? "74HC165D 机械轴座"
                  : "5.0\" 480×854 触控副屏"}
              </Badge>
              <Badge variant="outline">
                吸附侧：{effectiveSide === "left" ? "主键盘左侧" : "主键盘右侧"}
              </Badge>
              {hub.status?.usbRole && (
                <Badge variant="outline">
                  RS2227：{hub.status.usbRole === "wired" ? "有线 USB HID" : "无线 USB HUB"}
                </Badge>
              )}
            </div>

            <div className="flex flex-wrap items-center gap-2">
              <Input
                value={hostInput}
                onChange={(e) => setHostInput(e.target.value)}
                placeholder="小键盘 IP（如 192.168.4.1）"
                className="h-8 w-44 font-mono text-xs"
              />
              <Button
                type="button"
                variant={hub.connected ? "outline" : "default"}
                size="sm"
                onClick={() => {
                  if (hub.connected) {
                    void disconnectHub();
                  } else {
                    const trimmed = hostInput.trim();
                    const colonIdx = trimmed.lastIndexOf(":");
                    const parsedHost =
                      colonIdx > 0 ? trimmed.slice(0, colonIdx) : trimmed;
                    const parsedPort =
                      colonIdx > 0 ? Number(trimmed.slice(colonIdx + 1)) || 80 : 80;
                    void connectToHost(parsedHost, parsedPort).catch((err) => {
                      toast({
                        title: "连接小键盘失败",
                        description: err instanceof Error ? err.message : String(err),
                        variant: "error",
                      });
                    });
                  }
                }}
              >
                <Wifi className="mr-1.5 h-3.5 w-3.5" />
                {hub.connected ? "断开连接" : "连接小键盘"}
              </Button>
            </div>
          </div>

          {/* 局域网已发现的 HUBKB 设备一键气泡 */}
          {hub.discovered.length > 0 && (
            <div className="flex flex-wrap items-center gap-2 rounded-xl border border-primary/25 bg-primary/5 px-3 py-2 text-xs">
              <span className="font-medium text-primary">已自动发现磁吸小键盘：</span>
              {hub.discovered.map((d) => (
                <button
                  key={d.ip}
                  type="button"
                  onClick={() => {
                    setHostInput(d.port !== 80 ? `${d.ip}:${d.port}` : d.ip);
                    void connectToHost(d.ip, d.port);
                  }}
                  className="inline-flex items-center gap-1.5 rounded-lg border border-primary/35 bg-background px-2.5 py-1 font-mono text-xs transition-colors hover:bg-primary/10"
                >
                  <span>{d.name}</span>
                  <span className="text-primary">{d.ip}</span>
                  <span className="text-muted-foreground">
                    ({d.module === "matrix" ? "轴座" : "副屏"} · {d.side === "left" ? "左吸" : "右吸"})
                  </span>
                </button>
              ))}
            </div>
          )}

          {/* 物理左右磁吸侧向、热更换模块策略与驻留服务三开关 */}
          <div className="grid gap-3 pt-1 lg:grid-cols-2">
            <div className="space-y-2 rounded-xl border border-border/70 bg-muted/30 p-3">
              <div className="text-xs font-medium text-muted-foreground">
                实物左右磁吸方位 & 顶部热更换模块策略
              </div>
              <div className="flex flex-wrap items-center gap-2">
                <SegmentedControl
                  size="sm"
                  value={effectiveSide}
                  options={SIDE_OPTIONS}
                  onValueChange={(side) =>
                    void handleSaveSideAndModule(side, cfg.module_mode ?? 0)
                  }
                />
                <SegmentedControl
                  size="sm"
                  value={String(cfg.module_mode ?? 0)}
                  options={MODULE_MODE_OPTIONS}
                  onValueChange={(m) =>
                    void handleSaveSideAndModule(effectiveSide, Number(m))
                  }
                />
              </div>
            </div>

            <div className="grid grid-cols-3 gap-2 rounded-xl border border-border/70 bg-muted/30 p-3 text-xs">
              <label className="flex items-center justify-between gap-2 rounded-lg bg-background/70 px-2.5 py-2">
                <span className="font-medium">自动发现吸附</span>
                <Switch
                  checked={hub.autoConnect}
                  onCheckedChange={(v) => void updateHubOptions({ autoConnect: v })}
                />
              </label>
              <label className="flex items-center justify-between gap-2 rounded-lg bg-background/70 px-2.5 py-2">
                <span className="font-medium">推送负载/歌名</span>
                <Switch
                  checked={hub.pushStats}
                  onCheckedChange={(v) => void updateHubOptions({ pushStats: v })}
                />
              </label>
              <label className="flex items-center justify-between gap-2 rounded-lg bg-background/70 px-2.5 py-2">
                <span className="font-medium">无线按键注入</span>
                <Switch
                  checked={hub.injectKeys}
                  onCheckedChange={(v) => void updateHubOptions({ injectKeys: v })}
                />
              </label>
            </div>
          </div>
        </CardContent>
      </Card>

      {/* 四大功能工作台页签 */}
      <Tabs value={activeTab} onValueChange={setActiveTab}>
        <TabsList className="flex flex-wrap">
          <TabsTrigger value="wallpaper">
            <MonitorSmartphone className="mr-1.5 h-4 w-4" />
            副屏壁纸与监控
          </TabsTrigger>
          <TabsTrigger value="matrix">
            <Grid3X3 className="mr-1.5 h-4 w-4" />
            轴座与可视化宏
          </TabsTrigger>
          <TabsTrigger value="hub">
            <Usb className="mr-1.5 h-4 w-4" />
            无线 HUB 与文件
          </TabsTrigger>
          <TabsTrigger value="ai">
            <Bot className="mr-1.5 h-4 w-4" />
            AI 语音与系统
          </TabsTrigger>
        </TabsList>

        {/* ==================== Tab 1: 副屏壁纸裁剪与电脑实时监控 ==================== */}
        <TabsContent value="wallpaper" className="mt-4">
          <div className="grid gap-5 lg:grid-cols-12">
            {/* 左列：480×854 交互式壁纸裁剪与 RGB565 直传 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-6">
              <CardHeader>
                <CardTitle className="flex items-center gap-2 text-base">
                  <ImagePlus className="h-4 w-4 text-primary" />
                  5.0&quot; 副屏壁纸裁剪与 RGB565 直传 (480×854)
                </CardTitle>
                <CardDescription>
                  支持任意 PNG / JPG / WebP 图片，按住预览框可拖动构图，一键编码为 16-bit RGB565 写入小键盘 `/storage/bg.raw`。
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="flex flex-col items-center gap-3 sm:flex-row sm:items-start">
                  <div className="overflow-hidden rounded-2xl border-2 border-slate-700 bg-slate-950 p-1.5 shadow-lg">
                    <canvas
                      ref={canvasRef}
                      width={WALLPAPER_W}
                      height={WALLPAPER_H}
                      onMouseDown={(e) => {
                        dragRef.current = {
                          active: true,
                          startX: e.clientX,
                          startY: e.clientY,
                          panX: cropPan.x,
                          panY: cropPan.y,
                        };
                      }}
                      onMouseMove={(e) => {
                        if (!dragRef.current.active) return;
                        const dx = (e.clientX - dragRef.current.startX) * 2;
                        const dy = (e.clientY - dragRef.current.startY) * 2;
                        setCropPan({
                          x: dragRef.current.panX + dx,
                          y: dragRef.current.panY + dy,
                        });
                      }}
                      onMouseUp={() => {
                        dragRef.current.active = false;
                      }}
                      onMouseLeave={() => {
                        dragRef.current.active = false;
                      }}
                      className="h-[342px] w-[192px] cursor-grab rounded-xl active:cursor-grabbing"
                    />
                  </div>

                  <div className="flex-1 space-y-3">
                    <label className="flex cursor-pointer flex-col items-center justify-center rounded-xl border border-dashed border-primary/45 bg-primary/5 px-4 py-5 text-center transition-colors hover:bg-primary/10">
                      <Upload className="mb-1.5 h-5 w-5 text-primary" />
                      <span className="text-xs font-semibold text-foreground">
                        点击选择本地壁纸图片
                      </span>
                      <span className="mt-0.5 text-[11px] text-muted-foreground">
                        PNG / JPG / WebP / BMP · 自动适配 480×854 竖屏
                      </span>
                      <input
                        type="file"
                        accept="image/*"
                        className="hidden"
                        onChange={(e) => handleSelectImageFile(e.target.files?.[0])}
                      />
                    </label>

                    <div className="space-y-1.5 rounded-xl border border-border/70 bg-muted/30 p-3 text-xs">
                      <div className="flex items-center justify-between">
                        <span>裁剪缩放比例</span>
                        <span className="font-mono font-semibold text-primary">
                          {cropZoom.toFixed(2)}x
                        </span>
                      </div>
                      <input
                        type="range"
                        min={1}
                        max={3}
                        step={0.05}
                        value={cropZoom}
                        disabled={!hasLoadedImage}
                        onChange={(e) => setCropZoom(Number(e.target.value))}
                        className="w-full accent-cyan-500"
                      />
                      <Button
                        type="button"
                        variant="ghost"
                        size="sm"
                        disabled={!hasLoadedImage}
                        onClick={() => {
                          setCropZoom(1);
                          setCropPan({ x: 0, y: 0 });
                        }}
                      >
                        <RotateCcw className="mr-1 h-3.5 w-3.5" />
                        居中重置构图
                      </Button>
                    </div>

                    <div className="flex flex-wrap gap-2">
                      <Button
                        type="button"
                        variant="default"
                        size="sm"
                        disabled={!hasLoadedImage || uploadingBg}
                        onClick={() => void handleUploadWallpaper()}
                      >
                        <Upload className="mr-1.5 h-3.5 w-3.5" />
                        {uploadingBg ? "正在写入副屏…" : "上传到 5 寸副屏"}
                      </Button>
                      <Button
                        type="button"
                        variant="outline"
                        size="sm"
                        onClick={() => {
                          setWallpaperPreviewUrl(null);
                          if (hub.connected || hub.host) {
                            void keypadClearWallpaper()
                              .then(() =>
                                toast({
                                  title: "已恢复副屏默认壁纸",
                                  variant: "default",
                                })
                              )
                              .catch((err) =>
                                toast({
                                  title: "恢复默认壁纸失败",
                                  description: String(err),
                                  variant: "error",
                                })
                              );
                          }
                        }}
                      >
                        恢复默认壁纸
                      </Button>
                    </div>
                  </div>
                </div>
              </CardContent>
            </Card>

            {/* 右列：屏幕亮度/音量/灯光 & PC 实时仪表推送状态 */}
            <div className="space-y-5 lg:col-span-6">
              <Card className="border-border/80 bg-card/85">
                <CardHeader>
                  <CardTitle className="flex items-center gap-2 text-base">
                    <Cpu className="h-4 w-4 text-primary" />
                    正在实时推送到副屏的电脑仪表 & 媒体信息
                  </CardTitle>
                  <CardDescription>
                    纯 Rust 后台每秒采集系统 CPU / 内存 / 网卡速率，并通过 Windows SMTC 读取当前播放歌曲名称与歌手。
                  </CardDescription>
                </CardHeader>
                <CardContent className="space-y-3 text-xs">
                  <div className="grid grid-cols-2 gap-3">
                    <div className="rounded-xl border border-border/70 bg-muted/30 p-3">
                      <div className="flex items-center justify-between text-muted-foreground">
                        <span>CPU 实时负载</span>
                        <span className="font-mono text-sm font-bold text-foreground">
                          {hub.pcTelemetry.cpu.toFixed(1)}%
                        </span>
                      </div>
                      <ProgressBar value={hub.pcTelemetry.cpu} className="mt-2" />
                    </div>
                    <div className="rounded-xl border border-border/70 bg-muted/30 p-3">
                      <div className="flex items-center justify-between text-muted-foreground">
                        <span>内存占用 ({hub.pcTelemetry.memUsedMb} MB)</span>
                        <span className="font-mono text-sm font-bold text-foreground">
                          {hub.pcTelemetry.mem.toFixed(1)}%
                        </span>
                      </div>
                      <ProgressBar value={hub.pcTelemetry.mem} className="mt-2" />
                    </div>
                  </div>

                  <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-border/70 bg-muted/30 px-3.5 py-2.5">
                    <div className="flex items-center gap-2">
                      <Music2 className="h-4 w-4 text-primary" />
                      <div>
                        <div className="font-semibold text-foreground">
                          {hub.pcTelemetry.title || "当前无活动媒体会话"}
                        </div>
                        <div className="text-[11px] text-muted-foreground">
                          {hub.pcTelemetry.artist || "打开网易云 / QQ 音乐 / Spotify / 浏览器播放即可自动同步到副屏"}
                        </div>
                      </div>
                    </div>
                    <Badge variant={hub.pcTelemetry.playing ? "success" : "outline"}>
                      {hub.pcTelemetry.playing ? "播放中" : "空闲"}
                    </Badge>
                  </div>
                </CardContent>
              </Card>

              <Card className="border-border/80 bg-card/85">
                <CardHeader>
                  <CardTitle className="flex items-center gap-2 text-base">
                    <Sparkles className="h-4 w-4 text-primary" />
                    小键盘屏幕亮度、音频增益与独立灯带
                  </CardTitle>
                </CardHeader>
                <CardContent className="space-y-3 text-xs">
                  <div className="grid gap-3 sm:grid-cols-3">
                    <div className="space-y-1">
                      <div className="flex justify-between">
                        <span>副屏背光亮度</span>
                        <span className="font-mono">{cfg.brightness ?? 80}%</span>
                      </div>
                      <input
                        type="range"
                        min={5}
                        max={100}
                        value={cfg.brightness ?? 80}
                        onChange={(e) =>
                          setCfg((p) => ({ ...p, brightness: Number(e.target.value) }))
                        }
                        className="w-full accent-cyan-500"
                      />
                    </div>
                    <div className="space-y-1">
                      <div className="flex justify-between">
                        <span>ES8311 扬声器音量</span>
                        <span className="font-mono">{cfg.volume ?? 70}%</span>
                      </div>
                      <input
                        type="range"
                        min={0}
                        max={100}
                        value={cfg.volume ?? 70}
                        onChange={(e) =>
                          setCfg((p) => ({ ...p, volume: Number(e.target.value) }))
                        }
                        className="w-full accent-cyan-500"
                      />
                    </div>
                    <div className="space-y-1">
                      <div className="flex justify-between">
                        <span>ES7210 麦克风增益</span>
                        <span className="font-mono">{cfg.mic_gain_db ?? 30} dB</span>
                      </div>
                      <input
                        type="range"
                        min={0}
                        max={40}
                        value={cfg.mic_gain_db ?? 30}
                        onChange={(e) =>
                          setCfg((p) => ({ ...p, mic_gain_db: Number(e.target.value) }))
                        }
                        className="w-full accent-cyan-500"
                      />
                    </div>
                  </div>

                  <div className="flex flex-wrap items-center justify-between gap-2 pt-1">
                    <div className="flex flex-wrap items-center gap-1.5">
                      {[
                        { mode: 0, label: "关灯" },
                        { mode: 1, label: "常亮" },
                        { mode: 2, label: "呼吸" },
                        { mode: 3, label: "彩虹" },
                        { mode: 4, label: "麦克风频谱" },
                        { mode: 5, label: "波浪" },
                      ].map((m) => (
                        <button
                          key={m.mode}
                          type="button"
                          onClick={() => {
                            const ledOn = m.mode === 0 ? 0 : 1;
                            setCfg((p) => ({ ...p, led_on: ledOn, led_mode: m.mode }));
                            if (hub.connected || hub.host) {
                              void keypadSetLed({
                                led_on: ledOn,
                                led_mode: m.mode,
                                led_brightness: cfg.led_brightness ?? 60,
                                led_hue: cfg.led_hue ?? 160,
                              }).catch(() => {});
                            }
                          }}
                          className={`rounded-lg border px-2.5 py-1 transition-colors ${
                            (cfg.led_mode ?? 4) === m.mode
                              ? "border-primary bg-primary/15 font-semibold text-primary"
                              : "border-border/70 bg-muted/30 text-muted-foreground hover:text-foreground"
                          }`}
                        >
                          {m.label}
                        </button>
                      ))}
                    </div>

                    <Button
                      type="button"
                      variant="default"
                      size="sm"
                      onClick={() => {
                        void keypadSaveConfig(cfg)
                          .then(() =>
                            toast({
                              title: "已保存副屏亮度与音频设置",
                              variant: "success",
                            })
                          )
                          .catch((err) =>
                            toast({
                              title: "保存失败",
                              description: String(err),
                              variant: "error",
                            })
                          );
                      }}
                    >
                      <Save className="mr-1.5 h-3.5 w-3.5" />
                      保存显示与音频
                    </Button>
                  </div>
                </CardContent>
              </Card>
            </div>
          </div>
        </TabsContent>

        {/* ==================== Tab 2: 74HC165D 机械轴座改键与可视化宏录制 ==================== */}
        <TabsContent value="matrix" className="mt-4">
          <div className="grid gap-5 lg:grid-cols-12">
            {/* 左列：21 键机械轴座可视化映射 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-5">
              <CardHeader>
                <CardTitle className="flex items-center gap-2 text-base">
                  <Keyboard className="h-4 w-4 text-primary" />
                  74HC165D 机械轴座 21 键可视化映射
                </CardTitle>
                <CardDescription>
                  换上机械轴座盖板后自动生效。点击下方任一轴位即可捕获任意快捷键或绑定右侧录制好的宏。
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="mx-auto grid max-w-[290px] grid-cols-4 auto-rows-[46px] gap-2 rounded-2xl border border-slate-800 bg-slate-950 p-3 shadow-inner">
                  {MATRIX_GRID_SLOTS.map((slot) => {
                    const item = keymap[slot.index] ?? DEFAULT_21_KEYMAP[slot.index];
                    const selected = selectedKeySlot === slot.index;
                    const pressed = ((hub.pressedMask >>> slot.index) & 1) !== 0;
                    return (
                      <button
                        key={slot.index}
                        type="button"
                        onClick={() => {
                          setSelectedKeySlot(slot.index);
                          setCapturingSingleKey(false);
                        }}
                        className={`flex flex-col items-center justify-center rounded-xl border text-xs font-semibold transition-all ${
                          slot.colSpan ?? ""
                        } ${slot.rowSpan ?? ""} ${
                          pressed
                            ? "scale-95 border-cyan-300 bg-cyan-500 text-white shadow-[0_0_14px_rgba(34,211,238,0.85)]"
                            : selected
                              ? "border-primary bg-primary/25 text-primary ring-2 ring-primary/40"
                              : "border-slate-700/90 bg-slate-900 text-slate-200 hover:border-slate-500"
                        }`}
                      >
                        <span>{item.label}</span>
                        {item.macroName && (
                          <span className="text-[9px] text-cyan-400">宏</span>
                        )}
                      </button>
                    );
                  })}
                </div>

                {/* 当前选中轴位编辑区 */}
                <div className="space-y-2.5 rounded-xl border border-border/70 bg-muted/30 p-3 text-xs">
                  <div className="flex items-center justify-between">
                    <span className="font-semibold text-foreground">
                      轴位 #{selectedKeySlot + 1}（当前：
                      {selectedKeyBinding.macroName
                        ? `宏「${selectedKeyBinding.macroName}」`
                        : formatCombo(selectedKeyBinding.mod, selectedKeyBinding.key)}
                      ）
                    </span>
                    <Button
                      type="button"
                      variant={capturingSingleKey ? "default" : "outline"}
                      size="sm"
                      onClick={() => setCapturingSingleKey((v) => !v)}
                    >
                      {capturingSingleKey ? "请按下键盘按键…" : "按键捕获改键"}
                    </Button>
                  </div>

                  <div className="grid grid-cols-2 gap-2">
                    <div>
                      <span className="mb-1 block text-[11px] text-muted-foreground">
                        键帽显示标签
                      </span>
                      <Input
                        value={selectedKeyBinding.label}
                        onChange={(e) => {
                          const val = e.target.value.slice(0, 8);
                          setKeymap((prev) =>
                            prev.map((k) =>
                              k.index === selectedKeySlot ? { ...k, label: val } : k
                            )
                          );
                        }}
                        className="h-8 text-xs"
                      />
                    </div>
                    <div>
                      <span className="mb-1 block text-[11px] text-muted-foreground">
                        或绑定已保存的宏
                      </span>
                      <select
                        value={selectedKeyBinding.macroName}
                        onChange={(e) => {
                          const mName = e.target.value;
                          setKeymap((prev) =>
                            prev.map((k) =>
                              k.index === selectedKeySlot
                                ? {
                                    ...k,
                                    macroName: mName,
                                    label: mName ? mName.slice(0, 6) : k.label,
                                  }
                                : k
                            )
                          );
                        }}
                        className="h-8 w-full rounded-lg border border-border bg-background px-2 text-xs"
                      >
                        <option value="">不绑定宏（发送标准 HID 键码）</option>
                        {macros.map((m) => (
                          <option key={m.name} value={m.name}>
                            宏：{m.name}
                          </option>
                        ))}
                      </select>
                    </div>
                  </div>

                  <div className="flex justify-between pt-1">
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      onClick={() => setKeymap(DEFAULT_21_KEYMAP)}
                    >
                      恢复默认数字小键盘
                    </Button>
                    <Button
                      type="button"
                      variant="default"
                      size="sm"
                      onClick={() => {
                        void keypadSaveKeymap(keymap)
                          .then(() =>
                            toast({
                              title: "已将 21 键轴座映射写入小键盘",
                              description: "已持久化至 /storage/keymap.json",
                              variant: "success",
                            })
                          )
                          .catch((err) =>
                            toast({
                              title: "保存轴座键位失败",
                              description: String(err),
                              variant: "error",
                            })
                          );
                      }}
                    >
                      <Save className="mr-1.5 h-3.5 w-3.5" />
                      写入轴座映射
                    </Button>
                  </div>
                </div>
              </CardContent>
            </Card>

            {/* 右列：可视化按键宏录制器与磁贴面板 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-7">
              <CardHeader>
                <CardTitle className="flex items-center gap-2 text-base">
                  <Sparkles className="h-4 w-4 text-primary" />
                  可视化按键宏录制器（副屏触控宏磁贴 & 轴座共用）
                </CardTitle>
                <CardDescription>
                  无需手写 JSON 键码——点击「录制按键」直接敲击键盘即可生成组合键序列，同步显示在 5 寸副屏「快捷宏」页并可绑定到机械轴座。
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-4">
                <div className="space-y-3 rounded-xl border border-primary/30 bg-primary/5 p-3.5 text-xs">
                  <div className="flex flex-wrap items-center gap-2">
                    <Input
                      value={newMacroName}
                      onChange={(e) => setNewMacroName(e.target.value)}
                      placeholder="新宏名称（如：一键编译）"
                      className="h-8 w-44 text-xs"
                    />
                    <Button
                      type="button"
                      variant={recordingMacro ? "destructive" : "default"}
                      size="sm"
                      onClick={() => {
                        setCapturingSingleKey(false);
                        setRecordingMacro((r) => !r);
                      }}
                    >
                      {recordingMacro ? (
                        <>
                          <Square className="mr-1.5 h-3.5 w-3.5" />
                          停止录制
                        </>
                      ) : (
                        <>
                          <Play className="mr-1.5 h-3.5 w-3.5" />
                          开始敲键录制
                        </>
                      )}
                    </Button>
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      disabled={recordedSteps.length === 0}
                      onClick={() => setRecordedSteps([])}
                    >
                      清空步骤
                    </Button>
                    <Button
                      type="button"
                      variant="secondary"
                      size="sm"
                      disabled={!newMacroName.trim() || recordedSteps.length === 0}
                      onClick={() => {
                        const name = newMacroName.trim();
                        setMacros((prev) => [
                          ...prev.filter((m) => m.name !== name),
                          { name, steps: recordedSteps },
                        ]);
                        setRecordedSteps([]);
                        setRecordingMacro(false);
                      }}
                    >
                      <Plus className="mr-1 h-3.5 w-3.5" />
                      加入宏列表
                    </Button>
                  </div>

                  <div className="flex min-h-[34px] flex-wrap items-center gap-1.5 rounded-lg border border-border/70 bg-background/80 px-2.5 py-1.5">
                    {recordedSteps.length === 0 ? (
                      <span className="text-muted-foreground">
                        {recordingMacro
                          ? "正在监听键盘输入，请直接按下组合键（如 Ctrl+Shift+B）…"
                          : "点击「开始敲键录制」后按键盘生成动作序列"}
                      </span>
                    ) : (
                      recordedSteps.map((st, idx) => (
                        <Badge key={idx} variant="secondary" className="font-mono text-[11px]">
                          {idx + 1}. {formatCombo(st.mod, st.key)} ({st.delay}ms)
                        </Badge>
                      ))
                    )}
                  </div>
                </div>

                {/* 现有宏磁贴列表 */}
                <div className="grid gap-2.5 sm:grid-cols-2">
                  {macros.map((m) => (
                    <div
                      key={m.name}
                      className="flex items-center justify-between gap-2 rounded-xl border border-border/80 bg-muted/25 p-3"
                    >
                      <div className="min-w-0">
                        <div className="truncate text-sm font-semibold text-foreground">
                          {m.name}
                        </div>
                        <div className="mt-0.5 truncate font-mono text-[11px] text-muted-foreground">
                          {m.steps.map((s) => formatCombo(s.mod, s.key)).join(" → ")}
                        </div>
                      </div>
                      <div className="flex shrink-0 items-center gap-1">
                        <Button
                          type="button"
                          variant="outline"
                          size="sm"
                          onClick={() => {
                            void keypadPlayMacro(m.name).catch((err) =>
                              toast({
                                title: "触发宏失败",
                                description: String(err),
                                variant: "error",
                              })
                            );
                          }}
                          title="立即在小键盘上测试执行该宏"
                        >
                          <Play className="h-3.5 w-3.5 text-primary" />
                        </Button>
                        <Button
                          type="button"
                          variant="ghost"
                          size="sm"
                          onClick={() =>
                            setMacros((prev) => prev.filter((x) => x.name !== m.name))
                          }
                          title="删除该宏"
                        >
                          <Trash2 className="h-3.5 w-3.5 text-muted-foreground" />
                        </Button>
                      </div>
                    </div>
                  ))}
                </div>

                <div className="flex justify-end">
                  <Button
                    type="button"
                    variant="default"
                    size="sm"
                    onClick={() => {
                      void keypadSaveMacros(macros)
                        .then(() =>
                          toast({
                            title: "全部宏已写入小键盘 /storage/macros.json",
                            variant: "success",
                          })
                        )
                        .catch((err) =>
                          toast({
                            title: "保存宏列表失败",
                            description: String(err),
                            variant: "error",
                          })
                        );
                    }}
                  >
                    <Save className="mr-1.5 h-3.5 w-3.5" />
                    保存全部宏到小键盘
                  </Button>
                </div>
              </CardContent>
            </Card>
          </div>
        </TabsContent>

        {/* ==================== Tab 3: 无线 USB HUB 设备与文件资源管理器 ==================== */}
        <TabsContent value="hub" className="mt-4 space-y-5">
          <div className="grid gap-5 lg:grid-cols-12">
            {/* 左列：CH637X 下游 USB 设备列表 & 无线读写测速 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-4">
              <CardHeader>
                <CardTitle className="flex items-center gap-2 text-base">
                  <Usb className="h-4 w-4 text-primary" />
                  CH637X 无线 USB HUB 设备
                </CardTitle>
                <CardDescription>
                  无线模式下 ESP32-P4 作为 USB Host 枚举 HUB 下游外设，并支持将 U 盘挂载为无线云盘 `/usb`。
                </CardDescription>
              </CardHeader>
              <CardContent className="space-y-3 text-xs">
                <div className="flex items-center justify-between">
                  <Badge variant={usbOverview?.msc ? "success" : "outline"}>
                    {usbOverview?.msc
                      ? `U 盘已挂载 (${formatBytes(usbOverview.mscBytes)})`
                      : "未检测到已挂载 U 盘"}
                  </Badge>
                  <Button
                    type="button"
                    variant="ghost"
                    size="sm"
                    onClick={() =>
                      void keypadListUsbDevices().then(setUsbOverview).catch(() => {})
                    }
                  >
                    <RefreshCw className="mr-1 h-3.5 w-3.5" />
                    刷新
                  </Button>
                </div>

                {!usbOverview || usbOverview.devices.length === 0 ? (
                  <div className="rounded-xl border border-border/70 bg-muted/25 p-4 text-center text-muted-foreground">
                    当前 HUB 下游无外接 USB 设备（或处于有线 HID 模式）
                  </div>
                ) : (
                  <div className="space-y-2">
                    {usbOverview.devices.map((dev) => (
                      <div
                        key={`${dev.addr}-${dev.vid}-${dev.pid}`}
                        className="flex items-center justify-between rounded-xl border border-border/70 bg-muted/30 px-3 py-2"
                      >
                        <div>
                          <div className="font-semibold text-foreground">{dev.product}</div>
                          <div className="font-mono text-[11px] text-muted-foreground">
                            VID:PID {dev.vid.toString(16).padStart(4, "0").toUpperCase()}:
                            {dev.pid.toString(16).padStart(4, "0").toUpperCase()} · Addr #{dev.addr}
                          </div>
                        </div>
                        <Badge variant="secondary">USB</Badge>
                      </div>
                    ))}
                  </div>
                )}

                <div className="space-y-2 rounded-xl border border-border/70 bg-muted/30 p-3">
                  <div className="flex items-center justify-between">
                    <span className="font-semibold text-foreground">无线存储吞吐测速</span>
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      disabled={speedTesting}
                      onClick={() => {
                        setSpeedTesting(true);
                        void keypadFsSpeedTest(fsRoot)
                          .then((res) => {
                            setSpeedResult(res);
                            toast({
                              title: `${res.targetRoot} 无线测速完成`,
                              description: `写入 ${res.writeKbps.toFixed(0)} KB/s · 读取 ${res.readKbps.toFixed(0)} KB/s`,
                              variant: "success",
                            });
                          })
                          .catch((err) =>
                            toast({
                              title: "无线测速失败",
                              description: String(err),
                              variant: "error",
                            })
                          )
                          .finally(() => setSpeedTesting(false));
                      }}
                    >
                      <Gauge className="mr-1 h-3.5 w-3.5 text-primary" />
                      {speedTesting ? "测速中…" : `测速 ${fsRoot}`}
                    </Button>
                  </div>
                  {speedResult && (
                    <div className="font-mono text-[11px] text-primary">
                      [{speedResult.targetRoot}] 写 {speedResult.writeKbps.toFixed(1)} KB/s · 读{" "}
                      {speedResult.readKbps.toFixed(1)} KB/s
                    </div>
                  )}
                </div>
              </CardContent>
            </Card>

            {/* 右列：/storage 与 /usb 无线文件浏览器 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-8">
              <CardHeader>
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div>
                    <CardTitle className="flex items-center gap-2 text-base">
                      <HardDrive className="h-4 w-4 text-primary" />
                      无线存储与 U 盘文件管理器
                    </CardTitle>
                    <CardDescription>
                      当前路径：<code className="font-mono text-primary">{fsPath}</code>
                    </CardDescription>
                  </div>

                  <div className="flex flex-wrap items-center gap-1.5">
                    <Button
                      type="button"
                      variant={fsRoot === "/storage" ? "default" : "outline"}
                      size="sm"
                      onClick={() => {
                        setFsRoot("/storage");
                        void refreshFs("/storage");
                      }}
                    >
                      板载 /storage (11MB)
                    </Button>
                    <Button
                      type="button"
                      variant={fsRoot === "/usb" ? "default" : "outline"}
                      size="sm"
                      onClick={() => {
                        setFsRoot("/usb");
                        void refreshFs("/usb");
                      }}
                    >
                      外接 U 盘 /usb
                    </Button>
                  </div>
                </div>
              </CardHeader>
              <CardContent className="space-y-3 text-xs">
                {fsData && fsData.totalBytes > 0 && (
                  <div className="space-y-1">
                    <div className="flex justify-between text-[11px] text-muted-foreground">
                      <span>
                        已用 {formatBytes(fsData.totalBytes - fsData.freeBytes)} / 总容量{" "}
                        {formatBytes(fsData.totalBytes)}
                      </span>
                      <span>可用 {formatBytes(fsData.freeBytes)}</span>
                    </div>
                    <ProgressBar
                      value={((fsData.totalBytes - fsData.freeBytes) * 100) / fsData.totalBytes}
                    />
                  </div>
                )}

                <div className="flex flex-wrap items-center gap-2">
                  {fsPath !== fsRoot && (
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      onClick={() => {
                        const parent =
                          fsPath.slice(0, fsPath.lastIndexOf("/")) || fsRoot;
                        void refreshFs(parent);
                      }}
                    >
                      ↑ 上一级
                    </Button>
                  )}
                  <Button
                    type="button"
                    variant="default"
                    size="sm"
                    onClick={() => {
                      void keypadFsUpload(fsPath)
                        .then((stats) => {
                          if (stats) {
                            toast({
                              title: `上传完成（${stats.filesCount} 个文件）`,
                              description: `${formatBytes(stats.totalBytes)} · 平均 ${stats.speedKbps.toFixed(0)} KB/s`,
                              variant: "success",
                            });
                            void refreshFs(fsPath);
                          }
                        })
                        .catch((err) =>
                          toast({
                            title: "上传失败",
                            description: String(err),
                            variant: "error",
                          })
                        );
                    }}
                  >
                    <Upload className="mr-1.5 h-3.5 w-3.5" />
                    上传文件
                  </Button>

                  <div className="flex items-center gap-1">
                    <Input
                      value={newFolderName}
                      onChange={(e) => setNewFolderName(e.target.value)}
                      placeholder="新文件夹名"
                      className="h-8 w-32 text-xs"
                    />
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      disabled={!newFolderName.trim()}
                      onClick={() => {
                        const target = `${fsPath.replace(/\/$/, "")}/${newFolderName.trim()}`;
                        void keypadFsAction("mkdir", { path: target })
                          .then(() => {
                            setNewFolderName("");
                            void refreshFs(fsPath);
                          })
                          .catch((err) =>
                            toast({
                              title: "新建文件夹失败",
                              description: String(err),
                              variant: "error",
                            })
                          );
                      }}
                    >
                      <FolderPlus className="h-3.5 w-3.5" />
                    </Button>
                  </div>

                  {clipboardPath && (
                    <Button
                      type="button"
                      variant="secondary"
                      size="sm"
                      onClick={() => {
                        const baseName = clipboardPath.split("/").pop() || "copy.bin";
                        const dst = `${fsPath.replace(/\/$/, "")}/${baseName}`;
                        void keypadFsAction("copy", { src: clipboardPath, dst })
                          .then(() => {
                            setClipboardPath(null);
                            void refreshFs(fsPath);
                          })
                          .catch((err) =>
                            toast({
                              title: "粘贴失败",
                              description: String(err),
                              variant: "error",
                            })
                          );
                      }}
                    >
                      粘贴 {clipboardPath.split("/").pop()}
                    </Button>
                  )}

                  <Button
                    type="button"
                    variant="ghost"
                    size="sm"
                    disabled={fsLoading}
                    onClick={() => void refreshFs(fsPath)}
                  >
                    <RefreshCw className={`h-3.5 w-3.5 ${fsLoading ? "animate-spin" : ""}`} />
                  </Button>
                </div>

                {!fsData || fsData.entries.length === 0 ? (
                  <EmptyState
                    empty
                    emptyTitle={hub.connected ? "当前目录为空" : "请先连接磁吸小键盘"}
                    emptyDescription={
                      hub.connected
                        ? "可点击上方「上传文件」无线传输文件到板载存储或外接 U 盘。"
                        : "小键盘联网后将自动通过 UDP :3232 被上位机发现。"
                    }
                  />
                ) : (
                  <div className="max-h-[340px] divide-y divide-border/60 overflow-y-auto rounded-xl border border-border/70">
                    {fsData.entries.map((entry: KeypadFsEntry) => {
                      const fullPath = `${fsPath.replace(/\/$/, "")}/${entry.name}`;
                      return (
                        <div
                          key={entry.name}
                          className="flex items-center justify-between gap-2 px-3 py-2 hover:bg-muted/40"
                        >
                          <button
                            type="button"
                            onClick={() => {
                              if (entry.dir) void refreshFs(fullPath);
                            }}
                            className="flex min-w-0 flex-1 items-center gap-2 text-left"
                          >
                            {entry.dir ? (
                              <Folder className="h-4 w-4 shrink-0 text-amber-400" />
                            ) : (
                              <FileText className="h-4 w-4 shrink-0 text-primary" />
                            )}
                            <span className="truncate font-medium text-foreground">
                              {entry.name}
                            </span>
                            {!entry.dir && (
                              <span className="shrink-0 font-mono text-[11px] text-muted-foreground">
                                {formatBytes(entry.size)}
                              </span>
                            )}
                          </button>

                          <div className="flex shrink-0 items-center gap-1">
                            {!entry.dir && (
                              <>
                                <Button
                                  type="button"
                                  variant="ghost"
                                  size="sm"
                                  onClick={() => {
                                    void keypadFsDownload(fullPath).then((st) => {
                                      if (st) {
                                        toast({
                                          title: `已下载 ${entry.name}`,
                                          description: `速率 ${st.speedKbps.toFixed(0)} KB/s`,
                                          variant: "success",
                                        });
                                      }
                                    });
                                  }}
                                  title="下载到电脑"
                                >
                                  <Download className="h-3.5 w-3.5 text-primary" />
                                </Button>
                                <Button
                                  type="button"
                                  variant="ghost"
                                  size="sm"
                                  onClick={() => setClipboardPath(fullPath)}
                                  title="复制该文件"
                                >
                                  <ClipboardCopy className="h-3.5 w-3.5" />
                                </Button>
                              </>
                            )}
                            <Button
                              type="button"
                              variant="ghost"
                              size="sm"
                              onClick={() => {
                                void keypadFsAction("delete", { path: fullPath })
                                  .then(() => void refreshFs(fsPath))
                                  .catch((err) =>
                                    toast({
                                      title: "删除失败",
                                      description: String(err),
                                      variant: "error",
                                    })
                                  );
                              }}
                              title="删除"
                            >
                              <Trash2 className="h-3.5 w-3.5 text-muted-foreground" />
                            </Button>
                          </div>
                        </div>
                      );
                    })}
                  </div>
                )}
              </CardContent>
            </Card>
          </div>
        </TabsContent>

        {/* ==================== Tab 4: AI 语音助手、Wi-Fi 配网与系统切换 ==================== */}
        <TabsContent value="ai" className="mt-4">
          <div className="grid gap-5 lg:grid-cols-12">
            {/* 左列：STT / LLM / TTS 一键服务模板与实时语音对话 */}
            <Card className="border-border/80 bg-card/85 lg:col-span-7">
              <CardHeader>
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div>
                    <CardTitle className="flex items-center gap-2 text-base">
                      <Bot className="h-4 w-4 text-primary" />
                      AI 语音助手配置（STT → LLM → TTS）
                    </CardTitle>
                    <CardDescription>
                      密码与 API Key 采用 <code>******</code> 掩码保护，未改动时不会覆盖小键盘 NVS 已存密钥。
                    </CardDescription>
                  </div>
                  <div className="flex flex-wrap gap-1.5">
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      onClick={() =>
                        setCfg((p) => ({
                          ...p,
                          llm_base: "https://api.deepseek.com/v1",
                          llm_model: "deepseek-chat",
                        }))
                      }
                    >
                      DeepSeek 预设
                    </Button>
                    <Button
                      type="button"
                      variant="outline"
                      size="sm"
                      onClick={() =>
                        setCfg((p) => ({
                          ...p,
                          stt_base: "https://api.siliconflow.cn/v1",
                          stt_model: "FunAudioLLM/SenseVoiceSmall",
                          llm_base: "https://api.siliconflow.cn/v1",
                          llm_model: "deepseek-ai/DeepSeek-V3",
                          tts_base: "https://api.siliconflow.cn/v1",
                          tts_model: "FunAudioLLM/CosyVoice2-0.5B",
                        }))
                      }
                    >
                      硅基流动全栈预设
                    </Button>
                  </div>
                </div>
              </CardHeader>
              <CardContent className="space-y-3 text-xs">
                <div className="grid gap-2.5 sm:grid-cols-3">
                  <Input
                    value={cfg.stt_base ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, stt_base: e.target.value }))}
                    placeholder="STT Base URL"
                    className="h-8 text-xs"
                  />
                  <Input
                    value={cfg.stt_model ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, stt_model: e.target.value }))}
                    placeholder="STT 模型 (whisper-1)"
                    className="h-8 text-xs"
                  />
                  <Input
                    type="password"
                    value={cfg.stt_key ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, stt_key: e.target.value }))}
                    placeholder="STT API Key"
                    className="h-8 text-xs"
                  />

                  <Input
                    value={cfg.llm_base ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, llm_base: e.target.value }))}
                    placeholder="LLM Base URL"
                    className="h-8 text-xs"
                  />
                  <Input
                    value={cfg.llm_model ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, llm_model: e.target.value }))}
                    placeholder="LLM 模型 (deepseek-chat)"
                    className="h-8 text-xs"
                  />
                  <Input
                    type="password"
                    value={cfg.llm_key ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, llm_key: e.target.value }))}
                    placeholder="LLM API Key"
                    className="h-8 text-xs"
                  />

                  <Input
                    value={cfg.tts_base ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, tts_base: e.target.value }))}
                    placeholder="TTS Base URL"
                    className="h-8 text-xs"
                  />
                  <Input
                    value={cfg.tts_model ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, tts_model: e.target.value }))}
                    placeholder="TTS 模型 (tts-1)"
                    className="h-8 text-xs"
                  />
                  <Input
                    type="password"
                    value={cfg.tts_key ?? ""}
                    onChange={(e) => setCfg((p) => ({ ...p, tts_key: e.target.value }))}
                    placeholder="TTS API Key"
                    className="h-8 text-xs"
                  />
                </div>

                <div className="flex justify-end">
                  <Button
                    type="button"
                    variant="default"
                    size="sm"
                    onClick={() => {
                      void keypadSaveConfig(cfg)
                        .then(() =>
                          toast({
                            title: "AI 语音服务配置已写入小键盘",
                            variant: "success",
                          })
                        )
                        .catch((err) =>
                          toast({
                            title: "保存 AI 配置失败",
                            description: String(err),
                            variant: "error",
                          })
                        );
                    }}
                  >
                    <Save className="mr-1.5 h-3.5 w-3.5" />
                    保存 AI 服务配置
                  </Button>
                </div>

                {/* 实时语音对话调试台 */}
                <div className="space-y-2 rounded-xl border border-border/70 bg-muted/30 p-3">
                  <div className="flex items-center justify-between">
                    <span className="font-semibold text-foreground">
                      实时语音对话（状态：{hub.status?.voice || "待命"}）
                    </span>
                    <div className="flex gap-1.5">
                      <Button
                        type="button"
                        variant="outline"
                        size="sm"
                        onClick={() => void keypadVoiceAction("start")}
                      >
                        <Mic className="mr-1 h-3.5 w-3.5 text-primary" />
                        开始拾音
                      </Button>
                      <Button
                        type="button"
                        variant="outline"
                        size="sm"
                        onClick={() => void keypadVoiceAction("stop")}
                      >
                        <MicOff className="mr-1 h-3.5 w-3.5" />
                        结束识别
                      </Button>
                    </div>
                  </div>

                  <div className="max-h-36 space-y-1.5 overflow-y-auto rounded-lg bg-background/80 p-2.5">
                    {hub.voiceLogs.length === 0 ? (
                      <div className="text-muted-foreground">
                        暂无对话记录，可直接向小键盘提问或在下方发送文字指令让副屏朗读回答。
                      </div>
                    ) : (
                      hub.voiceLogs.map((log, i) => (
                        <div key={i} className="text-xs">
                          <span className="font-semibold text-primary">
                            [{log.role === "user" ? "用户" : log.role === "reply" ? "AI" : "状态"}]{" "}
                          </span>
                          <span>{log.text}</span>
                        </div>
                      ))
                    )}
                  </div>

                  <div className="flex gap-2">
                    <Input
                      value={voicePrompt}
                      onChange={(e) => setVoicePrompt(e.target.value)}
                      placeholder="输入文本发给小键盘 AI 助手…"
                      className="h-8 flex-1 text-xs"
                    />
                    <Button
                      type="button"
                      variant="secondary"
                      size="sm"
                      onClick={() => {
                        if (!voicePrompt.trim()) return;
                        void keypadVoiceAction("text", voicePrompt).then(() =>
                          setVoicePrompt("")
                        );
                      }}
                    >
                      <Send className="mr-1 h-3.5 w-3.5" />
                      发送
                    </Button>
                  </div>
                </div>
              </CardContent>
            </Card>

            {/* 右列：Wi-Fi 配网、天气坐标与 RS2227 有线/无线切换 */}
            <div className="space-y-5 lg:col-span-5">
              <Card className="border-border/80 bg-card/85">
                <CardHeader>
                  <CardTitle className="flex items-center gap-2 text-base">
                    <CloudSun className="h-4 w-4 text-primary" />
                    小键盘 Wi-Fi 配网与副屏天气定位
                  </CardTitle>
                </CardHeader>
                <CardContent className="space-y-3 text-xs">
                  <div className="grid grid-cols-2 gap-2">
                    <Input
                      value={wifiSsid}
                      onChange={(e) => setWifiSsid(e.target.value)}
                      placeholder="路由器 2.4G Wi-Fi SSID"
                      className="h-8 text-xs"
                    />
                    <Input
                      type="password"
                      value={wifiPass}
                      onChange={(e) => setWifiPass(e.target.value)}
                      placeholder="Wi-Fi 密码"
                      className="h-8 text-xs"
                    />
                  </div>
                  <Button
                    type="button"
                    variant="outline"
                    size="sm"
                    disabled={!wifiSsid.trim()}
                    onClick={() => {
                      void keypadSetWifi(wifiSsid.trim(), wifiPass)
                        .then(() =>
                          toast({
                            title: "已下发 Wi-Fi 凭据，小键盘正在连接路由器",
                            variant: "success",
                          })
                        )
                        .catch((err) =>
                          toast({
                            title: "Wi-Fi 配网失败",
                            description: String(err),
                            variant: "error",
                          })
                        );
                    }}
                  >
                    <Wifi className="mr-1.5 h-3.5 w-3.5 text-primary" />
                    连接路由器 Wi-Fi
                  </Button>

                  <div className="grid grid-cols-3 gap-2 pt-2">
                    <Input
                      value={cfg.weather_city ?? ""}
                      onChange={(e) => setCfg((p) => ({ ...p, weather_city: e.target.value }))}
                      placeholder="城市名"
                      className="h-8 text-xs"
                    />
                    <Input
                      type="number"
                      value={String(cfg.latitude ?? 22.54)}
                      onChange={(e) =>
                        setCfg((p) => ({ ...p, latitude: Number(e.target.value) }))
                      }
                      placeholder="纬度"
                      className="h-8 text-xs"
                    />
                    <Input
                      type="number"
                      value={String(cfg.longitude ?? 114.05)}
                      onChange={(e) =>
                        setCfg((p) => ({ ...p, longitude: Number(e.target.value) }))
                      }
                      placeholder="经度"
                      className="h-8 text-xs"
                    />
                  </div>
                </CardContent>
              </Card>

              <Card className="border-border/80 bg-card/85">
                <CardHeader>
                  <CardTitle className="flex items-center gap-2 text-base">
                    <Power className="h-4 w-4 text-primary" />
                    RS2227 双模切换与电源控制
                  </CardTitle>
                  <CardDescription>
                    通过板载 WS63 控制 RS2227 模拟开关在「有线 USB HID 键盘」与「无线 USB HUB 主机」间一键切换。
                  </CardDescription>
                </CardHeader>
                <CardContent className="flex flex-wrap gap-2">
                  <Button
                    type="button"
                    variant="secondary"
                    size="sm"
                    onClick={() => {
                      void keypadSystemAction("usb_toggle").then(() =>
                        toast({
                          title: "已发送有线 HID / 无线 HUB 模式切换并重启小键盘",
                          variant: "default",
                        })
                      );
                    }}
                  >
                    切换有线 HID / 无线 HUB
                  </Button>
                  <Button
                    type="button"
                    variant="outline"
                    size="sm"
                    onClick={() => void keypadSystemAction("reboot")}
                  >
                    重启小键盘
                  </Button>
                  <Button
                    type="button"
                    variant="destructive"
                    size="sm"
                    onClick={() => void keypadSystemAction("poweroff")}
                  >
                    软关机断电
                  </Button>
                </CardContent>
              </Card>
            </div>
          </div>
        </TabsContent>
      </Tabs>
    </div>
  );
}
