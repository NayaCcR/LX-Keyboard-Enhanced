import { invoke } from "@tauri-apps/api/core";

export type DeviceRole = "keyboard" | "receiver";
export type TransportKind = "usb" | "ble";

export interface ConnectionTarget {
  transport: TransportKind;
  id: string;
}

export interface UsbDeviceInfo {
  port: string;
  role: DeviceRole;
  serial: string;
  vid: number;
  pid: number;
  product?: string | null;
}

export interface BleDeviceInfo {
  id: string;
  name: string;
  v3Supported: boolean;
}

export interface DiscoveredTargets {
  usbDevices: UsbDeviceInfo[];
  bleDevices: BleDeviceInfo[];
}

export interface CapabilityFlags {
  raw: number;
  battery: boolean;
  batteryExact: boolean;
  sle: boolean;
  usbCdcOnly: boolean;
  bleMgmt: boolean;
  bleBas: boolean;
  voice: boolean;
  lighting: boolean;
  powerPolicy: boolean;
  customKeys: boolean;
  knobCtrl?: boolean;
  hotSwitch?: boolean;
  diagLog?: boolean;
  nkroEager?: boolean;
  viaRaw?: boolean;
  typingHud?: boolean;
  touchBar?: boolean;
  keymapV3?: boolean;
  wifiNet?: boolean;
  otaWireless?: boolean;
}

export interface V3DeviceInfo {
  deviceRole: number;
  roleLabel: string;
  hwVariant: number;
  hwLabel: string;
  fwFlavor: number;
  flavorLabel: string;
  v3Major: number;
  v3Minor: number;
  capabilities: CapabilityFlags;
  mac: string;
  maxPayload: number;
  fwVersion: string;
}

export interface V3RuntimeStatus {
  activeInput: number;
  activeInputLabel: string;
  savedInput: number;
  savedInputLabel: string;
  activeUsbPolicy: number;
  activeUsbPolicyLabel: string;
  savedUsbPolicy: number;
  savedUsbPolicyLabel: string;
  usbRole: number;
  usbMounted: boolean;
  usbHidEnabled: boolean;
  usbCdcActive: boolean;
  usbHostMouseConnected: boolean;
  bleConnected: boolean;
  bleEncrypted: boolean;
  bleAdvertising: boolean;
  wifiReceiverOnline: boolean;
  espnowReceiverOnline: boolean;
  sleActive: boolean;
  switching: boolean;
  keypadAttached?: boolean;
  bleActiveSlot: number;
  bleBondCount: number;
  uptimeMs: number;
  voiceCompiledIn: boolean;
  voiceActive: boolean;
  lightsOffDark?: boolean;
  pseudoOffStandby?: boolean;
}

export interface V3BatteryStatus {
  valid: boolean;
  percent: number | null;
  charging: boolean | null;
  estimated: boolean;
  lowVoltageBlocked: boolean;
  lowPercentBlocked: boolean;
  source: number;
  sourceLabel: string;
  voltageMv: number | null;
  currentMa: number | null;
  sampleAgeMs: number | null;
  readAtMs: number;
}

export interface DeviceOverviewSnapshot {
  transport: TransportKind;
  targetId: string;
  displayName: string;
  protocolVersion: number;
  v3Supported: boolean;
  info: V3DeviceInfo | null;
  status: V3RuntimeStatus | null;
  battery: V3BatteryStatus | null;
}

export interface V3StatusAndBattery {
  status: V3RuntimeStatus;
  battery: V3BatteryStatus;
}

export interface V3ModeSetResult {
  rebootRequired: boolean;
  message: string;
  targetInput: number;
  targetUsbPolicy: number;
  activeInput: number;
  activeUsbPolicy: number;
}

export interface BleSlotRecord {
  slot: number;
  bonded: boolean;
  active: boolean;
  connected: boolean;
  peerAddrType: number | null;
  peerAddr: string | null;
}

export interface V3BleStatus {
  bleRunning: boolean;
  connected: boolean;
  encrypted: boolean;
  advertising: boolean;
  pairingOpen: boolean;
  basSubscribed: boolean;
  mgmtSubscribed: boolean;
  activeSlot: number;
  slotCount: number;
  bondCount: number;
  rssi: number | null;
  txPowerMode: number;
  currentTxDbm: number;
  deviceName: string;
  slots: BleSlotRecord[];
}

export type BleActionInput =
  | { kind: "pairingStart"; slot: number | null }
  | { kind: "selectSlot"; slot: number }
  | { kind: "clearSlot"; slot: number }
  | { kind: "clearAll" }
  | { kind: "disconnect" }
  | { kind: "setPowerMode"; mode: number }
  | { kind: "setName"; name: string };

export interface V3BleActionResult {
  activeSlot: number;
  bondCount: number;
  refreshed: V3BleStatus | null;
}

export interface DiagLogEntry {
  seq: number;
  uptimeMs: number;
  level: string;
  category: string;
  message: string;
}

export interface DiagBatteryPoint {
  uptimeS: number;
  voltageMv: number;
  percent: number;
  charging: boolean;
  estimated: boolean;
}

export interface V3DiagLogSnapshot {
  totalSeq: number;
  storedCount: number;
  capacity: number;
  resetReason: number;
  resetReasonLabel: string;
  heapIntKb: number;
  heapPsramKb: number;
  entries: DiagLogEntry[];
  batteryHistory: DiagBatteryPoint[];
}

export interface V3TypingStatsSnapshot {
  liveWpm: number;
  peakWpm: number;
  totalStrokes: number;
  topLed: number | null;
  topCount: number;
  activeMode: number;
  bleSlot: number;
  typingNow: boolean;
  pureHotSwitch: boolean;
  nkroEnabled: boolean;
  eagerPress: boolean;
  keyCounts: number[];
}

export interface V3InputCfg {
  eagerPress: boolean;
  nkroEnabled: boolean;
  viaRawHid: boolean;
}

export interface V3TouchBarCfg {
  hwSupported: boolean;
  mode: number; // 0=关闭, 1=水平滚轮, 2=系统音量, 3=背光亮度
  invertDir: boolean;
  ledOverlay: boolean;
  sensitivity: number; // 1..5
  livePadMask: number;
}

export interface V3KeymapSnapshot {
  rows: number;
  cols: number;
  customized: boolean;
  layers: number[][]; // 4 layers * 96 QMK keycodes (row * 16 + col)
}

export interface V3MacrosSnapshot {
  usedBytes: number;
  capacityBytes: number;
  macros: string[]; // 16 slots
}

export interface ConfigBackupResult {
  path: string;
  sections: string[];
  warnings: string[];
}

export const TOUCH_BAR_MODE_OPTIONS: ReadonlyArray<{
  mode: number;
  label: string;
  shortLabel: string;
  description: string;
}> = [
  { mode: 0, label: "关闭横滑输出", shortLabel: "已关闭", description: "触摸条不触发系统输入（仅保留 1..6 诊断）" },
  { mode: 1, label: "水平滚轮（横向平移）", shortLabel: "水平滚轮", description: "从 123 滑向 456 触发 Mouse Pan，适合表格、代码与剪辑轨道" },
  { mode: 2, label: "系统音量调节", shortLabel: "系统音量", description: "右滑增大音量、左滑减小音量（支持方向反转）" },
  { mode: 3, label: "键盘背光亮度", shortLabel: "背光亮度", description: "横滑实时无级调节键盘 RGB 背光亮度并自动写入 NVS" },
];

export const FIRMWARE_RESET_MODULES: ReadonlyArray<{
  id: number;
  label: string;
  description: string;
  danger?: boolean;
}> = [
  { id: 1, label: "灯光与电量条", description: "恢复默认灯效、亮度、速度与 7 色电量条调色板" },
  { id: 2, label: "改键与文本宏", description: "恢复 4 层 VIA 键位、16 组宏与方向簇双自定义键" },
  { id: 3, label: "智能旋钮预设", description: "恢复旋钮 4 组默认预设与触发模式（保留电机校准）" },
  { id: 4, label: "电源节能策略", description: "恢复 3 分熄灯 / 10 分伪关机 / 30 分关机与 0% 阈值" },
  { id: 5, label: "触摸条手势", description: "恢复触摸条为水平滚轮、灵敏度 3、开启灯效反馈" },
  { id: 6, label: "输入性能", description: "恢复非对称极速防抖开、USB 真 NKRO 开与 GBK 编码" },
  {
    id: 0xff,
    label: "恢复全部用户配置",
    description: "一次性重置以上 6 项配置；严格保留 Wi-Fi 密码、蓝牙配对与电机/应变片校准",
    danger: true,
  },
];

export interface KeyboardLightingState {
  port: string;
  serial: string;
  lowVoltageProtection: boolean;
  mode: number;
  modeLabel: string;
  hue: number;
  saturation: number;
  value: number;
  brightnessPercent: number;
  speed: number;
  periodMs: number;
  hexColor: string;
  readAtMs: number;
}

export interface SaveLightingInput {
  mode: number;
  hue: number;
  saturation: number;
  value: number;
  speed: number;
  lowVoltageProtection: boolean;
}

export interface CustomKeysState {
  leftAction: number;
  rightAction: number;
}

export interface PowerSettingsState {
  lightsOffSeconds: number;
  standbySeconds: number;
  shutdownSeconds: number;
  lowBatteryPercent: number;
  standbySupported?: boolean;
}

export interface BatteryPaletteState {
  /** 7 slots of `[r, g, b]` (`0..=255`): 0..4 档位色, 5 没电色, 6 充电中 */
  slots: [number, number, number][];
}

export const DEFAULT_BATTERY_PALETTE: ReadonlyArray<[number, number, number]> = [
  [0x00, 0x29, 0x00],
  [0x00, 0x29, 0x00],
  [0x00, 0x29, 0x00],
  [0x00, 0x29, 0x00],
  [0x00, 0x29, 0x00],
  [0x29, 0x00, 0x00],
  [0x00, 0x29, 0x00],
];

export const BATTERY_PALETTE_SLOT_META: ReadonlyArray<{
  slot: number;
  label: string;
  hint: string;
}> = [
  { slot: 0, label: "≥ 80%", hint: "高电量档位色（80%～100%）" },
  { slot: 1, label: "≥ 60%", hint: "中高电量档位色（60%～79%）" },
  { slot: 2, label: "≥ 40%", hint: "中等电量档位色（40%～59%）" },
  { slot: 3, label: "≥ 20%", hint: "偏低电量档位色（20%～39%）" },
  { slot: 4, label: "≥ 10%", hint: "告警电量档位色（11%～19%）" },
  { slot: 5, label: "没电色", hint: "已跌破对应刻度灯珠显示色（设为 #000000 可熄灭跌破段）" },
  { slot: 6, label: "充电中", hint: "连接电脑 USB 或充电时 10 颗电量灯统一显示色" },
];

export type MusicRouteChoice = "auto" | "usb" | "ble" | "wifi" | "espnow" | "lan";

export interface MusicReactiveParams {
  deviceId: string | null;
  route: MusicRouteChoice;
  lanHost?: string | null;
  gain: number;
  basePct: number;
  radiusHalfKey: number;
  hueShiftDeg: number;
  spectrumDir: number;
  adaptiveAgc: boolean;
}

export interface AudioLoopbackDevice {
  id: string;
  name: string;
  isDefault: boolean;
}

export interface MusicTelemetryEvent {
  running: boolean;
  phase: "stopped" | "connecting" | "streaming" | "paused" | "error" | string;
  activeRouteLabel: string | null;
  audioDeviceName: string | null;
  level: number;
  bands: [number, number, number, number, number, number, number, number];
  message: string;
}

export interface MusicReactiveSnapshot {
  params: MusicReactiveParams;
  telemetry: MusicTelemetryEvent;
}

export const DEFAULT_MUSIC_REACTIVE_PARAMS: MusicReactiveParams = {
  deviceId: null,
  route: "auto",
  lanHost: null,
  gain: 1.0,
  basePct: 12,
  radiusHalfKey: 10,
  hueShiftDeg: 30,
  spectrumDir: 0,
  adaptiveAgc: true,
};

export interface LightingModeOption {
  mode: number;
  label: string;
  category: "static" | "rainbow" | "reactive" | "off";
  usesColor: boolean;
  usesSpeed: boolean;
  description: string;
}

export const LIGHTING_MODE_OPTIONS: ReadonlyArray<LightingModeOption> = [
  {
    mode: 0,
    label: "常亮",
    category: "static",
    usesColor: true,
    usesSpeed: false,
    description: "全键保持单一自定义色彩与亮度",
  },
  {
    mode: 1,
    label: "呼吸",
    category: "static",
    usesColor: true,
    usesSpeed: true,
    description: "按速度周期平滑明暗呼吸起伏",
  },
  {
    mode: 2,
    label: "律动",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "跟随板载麦克风环境音量实时明暗跳动",
  },
  {
    mode: 6,
    label: "彩虹·流动",
    category: "rainbow",
    usesColor: true,
    usesSpeed: true,
    description: "360° 全彩渐变沿灯带平滑流动",
  },
  {
    mode: 7,
    label: "彩虹·漂移",
    category: "rainbow",
    usesColor: true,
    usesSpeed: true,
    description: "6 倍慢速柔和色相漂移，适合沉浸办公",
  },
  {
    mode: 8,
    label: "彩虹·擦除",
    category: "rainbow",
    usesColor: true,
    usesSpeed: true,
    description: "每周期递进 15° 色相，从左向右柔光刷过",
  },
  {
    mode: 9,
    label: "音乐律动",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "跟随主机推送音频电平同步脉动",
  },
  {
    mode: 10,
    label: "音乐涟漪",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "固定底亮之上，随节拍沿灯带推开亮环",
  },
  {
    mode: 11,
    label: "彩虹涟漪",
    category: "rainbow",
    usesColor: true,
    usesSpeed: true,
    description: "流动彩虹底色叠加节拍亮度涟漪",
  },
  {
    mode: 12,
    label: "区域涟漪",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "在键位二维平面上随机绽放撞色波纹",
  },
  {
    mode: 13,
    label: "频谱·渐进",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "横向 8 频段自底排向上逐行生长",
  },
  {
    mode: 14,
    label: "频谱·翻转",
    category: "reactive",
    usesColor: true,
    usesSpeed: false,
    description: "常驻底色之上，激活频段翻转成互补色",
  },
  {
    mode: 15,
    label: "按键余晖",
    category: "reactive",
    usesColor: true,
    usesSpeed: true,
    description: "敲击单键瞬间高亮撞色并按速度平滑淡出",
  },
  {
    mode: 16,
    label: "按键涟漪",
    category: "reactive",
    usesColor: true,
    usesSpeed: true,
    description: "从敲击按键的真实物理坐标向外炸开二维彩色光环",
  },
  {
    mode: 17,
    label: "按键激光",
    category: "reactive",
    usesColor: true,
    usesSpeed: true,
    description: "每次按键沿所在横行与竖列发射双向十字激光束",
  },
  {
    mode: 18,
    label: "糖果霓虹",
    category: "reactive",
    usesColor: true,
    usesSpeed: true,
    description: "每次敲击跃迁随机糖果色相，打字如烟花绽放",
  },
  {
    mode: 5,
    label: "关闭装饰灯",
    category: "off",
    usesColor: false,
    usesSpeed: false,
    description: "关闭主键区装饰背光，仅保留必要状态指示",
  },
];

export const CUSTOM_KEY_ACTION_OPTIONS: ReadonlyArray<{
  code: number;
  label: string;
  detail: string;
}> = [
  { code: 0x4b, label: "PageUp（上一页）", detail: "向上翻页（方向簇左上方默认）" },
  { code: 0x4e, label: "PageDown（下一页）", detail: "向下翻页（方向簇右上方默认）" },
  { code: 0x4a, label: "Home（行首）", detail: "光标跳至行首或顶部" },
  { code: 0x4d, label: "End（行尾）", detail: "光标跳至行尾或底部" },
  { code: 0x49, label: "Insert（插入）", detail: "切换插入 / 改写模式" },
  { code: 0x4c, label: "Delete（向后删除）", detail: "删除光标右侧字符" },
  { code: 0x46, label: "PrintScreen（截图）", detail: "触发系统屏幕截图" },
  { code: 0x47, label: "ScrollLock（滚动锁定）", detail: "切换滚动锁定状态" },
  { code: 0x48, label: "Pause（暂停）", detail: "发送 Pause / Break 键码" },
  { code: 0x02, label: "切换触摸条横滑模式", detail: "循环切换触摸条：关闭 / 水平滚轮 / 音量 / 背光亮度" },
  { code: 0x01, label: "切换环形电量条显示", detail: "一键开关旋钮外圈 10 颗电量指示灯" },
  { code: 0x00, label: "旋钮电量预览", detail: "按住时在旋钮圆屏显示键盘实时电压/电流（V1 右键默认）" },
];

export const USB_POLICY_HID_CDC = 0;
export const USB_POLICY_CDC_ONLY = 1;
export const USB_POLICY_HOST = 2;
export const USB_POLICY_AUTO = 3;

export const INPUT_TRANSPORT_OPTIONS: ReadonlyArray<{
  value: number;
  label: string;
  shortLabel: string;
  description: string;
  requiresSleCap?: boolean;
}> = [
  {
    value: 0,
    label: "USB 有线",
    shortLabel: "USB",
    description: "有线低延迟键鼠输出，保留 USB CDC 配置口，H1 鼠标经内置 Hub 直连电脑",
  },
  {
    value: 1,
    label: "蓝牙 BLE",
    shortLabel: "BLE",
    description: "蓝牙无线连接（3 设备槽位）；插电脑保留 CDC + Hub 鼠标，拔线自动切 H1 鼠标无线转发",
  },
  {
    value: 2,
    label: "接收器 Wi-Fi",
    shortLabel: "Wi-Fi",
    description: "通过 2.4GHz Wi-Fi 接收器传输按键与语音；插电脑保留 CDC + Hub 鼠标，拔线自动转发 H1 鼠标",
  },
  {
    value: 3,
    label: "接收器 ESP-NOW",
    shortLabel: "ESP-NOW",
    description: "通过接收器低延迟 ESP-NOW 无线输出；插电脑保留 CDC + Hub 鼠标，拔线自动转发 H1 鼠标",
  },
  {
    value: 4,
    label: "星闪 SLE",
    shortLabel: "SLE",
    description: "转发键盘报文至外置星闪模组（插电脑保留 CDC + Hub 鼠标；SLE 暂不支持无线鼠标转发）",
    requiresSleCap: true,
  },
];

export const USB_POLICY_OPTIONS: ReadonlyArray<{
  value: number;
  label: string;
  shortLabel: string;
  description: string;
}> = [
  {
    value: 3,
    label: "自动检测（插电脑保留 CDC + Hub 鼠标，纯无线转发 H1 鼠标）",
    shortLabel: "自动检测（默认）",
    description: "优先检测电脑 USB 枚举以保留 CDC 调参并让 H1 鼠标走内置 Hub 直连电脑；未插电脑时自动关闭 CDC 并切换为 H1 鼠标无线转发",
  },
  {
    value: 1,
    label: "强制保留 CDC（仅充电调参 + 内置 Hub 鼠标）",
    shortLabel: "强制保留 CDC",
    description: "始终保持 USB Device CDC 配置口与内置 Hub 通路，不切入 H1 无线鼠标转发",
  },
  {
    value: 2,
    label: "强制 USB Host（始终无线转发 H1 鼠标）",
    shortLabel: "强制 H1 转发",
    description: "始终关闭 USB CDC 并由键盘主控读取 H1 外接鼠标无线转发（插电脑时无 USB 串口）",
  },
  {
    value: 0,
    label: "HID + CDC（USB 有线模式专用）",
    shortLabel: "HID + CDC",
    description: "仅用于 USB 有线输入模式，同时暴露标准 USB 键鼠、SD 读卡与 CDC 配置口",
  },
];

export const BLE_POWER_MODE_OPTIONS: ReadonlyArray<{
  value: number;
  label: string;
  description: string;
}> = [
  { value: 0, label: "自动动态功率", description: "广播/重连使用高功率，稳定后按 RSSI 自动调节" },
  { value: 1, label: "高功率 (20 dBm)", description: "复杂无线环境下优先保障穿墙与抗干扰稳定性" },
  { value: 2, label: "节能功率 (9 dBm)", description: "近距离桌面使用，降低射频发射功耗" },
];

export function hsvToRgb(hue: number, saturation: number, value = 255): [number, number, number] {
  const h = Math.max(0, Math.min(255, hue)) / 255;
  const s = Math.max(0, Math.min(255, saturation)) / 255;
  const v = Math.max(0, Math.min(255, value)) / 255;

  let r = v;
  let g = v;
  let b = v;
  if (s > 0) {
    const sector = Math.floor(h * 6);
    const f = h * 6 - sector;
    const p = v * (1 - s);
    const q = v * (1 - s * f);
    const t = v * (1 - s * (1 - f));
    switch (((sector % 6) + 6) % 6) {
      case 0:
        r = v;
        g = t;
        b = p;
        break;
      case 1:
        r = q;
        g = v;
        b = p;
        break;
      case 2:
        r = p;
        g = v;
        b = t;
        break;
      case 3:
        r = p;
        g = q;
        b = v;
        break;
      case 4:
        r = t;
        g = p;
        b = v;
        break;
      default:
        r = v;
        g = p;
        b = q;
        break;
    }
  }

  return [
    Math.round(Math.max(0, Math.min(255, r * 255))),
    Math.round(Math.max(0, Math.min(255, g * 255))),
    Math.round(Math.max(0, Math.min(255, b * 255))),
  ];
}

export function rgbToHsv([rIn, gIn, bIn]: readonly [number, number, number]): {
  hue: number;
  saturation: number;
  value: number;
} {
  const r = Math.max(0, Math.min(255, rIn)) / 255;
  const g = Math.max(0, Math.min(255, gIn)) / 255;
  const b = Math.max(0, Math.min(255, bIn)) / 255;
  const max = Math.max(r, g, b);
  const min = Math.min(r, g, b);
  const d = max - min;

  let h = 0;
  if (d > 1e-6) {
    if (max === r) {
      h = ((g - b) / d) % 6;
    } else if (max === g) {
      h = (b - r) / d + 2;
    } else {
      h = (r - g) / d + 4;
    }
    h /= 6;
    if (h < 0) h += 1;
  }
  const s = max <= 1e-6 ? 0 : d / max;
  return {
    hue: Math.round(h * 255) & 255,
    saturation: Math.round(s * 255),
    value: Math.round(max * 255),
  };
}

export function rgbToHex([r, g, b]: readonly [number, number, number]): string {
  const clamp = (n: number) => Math.max(0, Math.min(255, Math.round(n)));
  return `#${clamp(r).toString(16).padStart(2, "0")}${clamp(g)
    .toString(16)
    .padStart(2, "0")}${clamp(b).toString(16).padStart(2, "0")}`.toUpperCase();
}

export function hsvToHex(hue: number, saturation: number, value = 255): string {
  const [r, g, b] = hsvToRgb(hue, saturation, value);
  return `#${r.toString(16).padStart(2, "0")}${g.toString(16).padStart(2, "0")}${b
    .toString(16)
    .padStart(2, "0")}`.toUpperCase();
}

export function hexToHueSat(hex: string): { hue: number; saturation: number } | null {
  const cleaned = hex.trim().replace(/^#/, "");
  if (!/^[0-9a-fA-F]{6}$/.test(cleaned)) return null;
  const r = parseInt(cleaned.slice(0, 2), 16) / 255;
  const g = parseInt(cleaned.slice(2, 4), 16) / 255;
  const b = parseInt(cleaned.slice(4, 6), 16) / 255;
  const max = Math.max(r, g, b);
  const min = Math.min(r, g, b);
  const d = max - min;
  if (max === 0 || d === 0) {
    return { hue: 0, saturation: 0 };
  }
  const s = d / max;
  let h = 0;
  if (max === r) {
    h = (g - b) / d + (g < b ? 6 : 0);
  } else if (max === g) {
    h = (b - r) / d + 2;
  } else {
    h = (r - g) / d + 4;
  }
  h /= 6;
  return {
    hue: Math.round(h * 255),
    saturation: Math.round(s * 255),
  };
}

export function isTauriRuntime(): boolean {
  return typeof window !== "undefined" && "__TAURI_INTERNALS__" in window;
}

function formatInvokeError(error: unknown): string {
  if (typeof error === "string") return error;
  if (error instanceof Error) return error.message;
  if (error && typeof error === "object" && "message" in error) {
    return String((error as { message: unknown }).message);
  }
  return "与桌面硬件服务通信失败";
}

async function invokeDesktop<T>(cmd: string, args?: Record<string, unknown>): Promise<T> {
  if (!isTauriRuntime()) {
    throw new Error("当前运行在普通浏览器预览模式下，请通过 Tauri 桌面窗口连接键盘设备。");
  }
  try {
    return await invoke<T>(cmd, args);
  } catch (error) {
    throw new Error(formatInvokeError(error));
  }
}

export async function listUsbDevices(): Promise<UsbDeviceInfo[]> {
  if (!isTauriRuntime()) return [];
  try {
    return await invoke<UsbDeviceInfo[]>("list_usb_devices");
  } catch (error) {
    throw new Error(formatInvokeError(error));
  }
}

export async function discoverTargets(): Promise<DiscoveredTargets> {
  if (!isTauriRuntime()) {
    return { usbDevices: [], bleDevices: [] };
  }
  try {
    return await invoke<DiscoveredTargets>("discover_targets");
  } catch (error) {
    throw new Error(formatInvokeError(error));
  }
}

export async function probeDeviceOverview(
  target?: ConnectionTarget | null
): Promise<DeviceOverviewSnapshot> {
  return invokeDesktop<DeviceOverviewSnapshot>("probe_device_overview", {
    target: target ?? null,
  });
}

export async function refreshV3StatusAndBattery(
  target?: ConnectionTarget | null
): Promise<V3StatusAndBattery> {
  return invokeDesktop<V3StatusAndBattery>("refresh_v3_status_and_battery", {
    target: target ?? null,
  });
}

export async function setV3ModePolicy(params: {
  target?: ConnectionTarget | null;
  inputTransport: number;
  usbPolicy: number;
}): Promise<V3ModeSetResult> {
  return invokeDesktop<V3ModeSetResult>("set_v3_mode_policy", {
    target: params.target ?? null,
    inputTransport: params.inputTransport,
    usbPolicy: params.usbPolicy,
  });
}

export async function readV3BleStatus(
  target?: ConnectionTarget | null
): Promise<V3BleStatus> {
  return invokeDesktop<V3BleStatus>("read_v3_ble_status", {
    target: target ?? null,
  });
}

export async function executeV3BleAction(params: {
  target?: ConnectionTarget | null;
  action: BleActionInput;
}): Promise<V3BleActionResult> {
  return invokeDesktop<V3BleActionResult>("execute_v3_ble_action", {
    target: params.target ?? null,
    action: params.action,
  });
}

export async function readV3DiagLog(
  target?: ConnectionTarget | null
): Promise<V3DiagLogSnapshot> {
  return invokeDesktop<V3DiagLogSnapshot>("read_v3_diag_log", {
    target: target ?? null,
  });
}

export async function clearV3DiagLog(target?: ConnectionTarget | null): Promise<void> {
  return invokeDesktop<void>("clear_v3_diag_log", {
    target: target ?? null,
  });
}

export async function readV3TypingStats(
  target?: ConnectionTarget | null
): Promise<V3TypingStatsSnapshot> {
  return invokeDesktop<V3TypingStatsSnapshot>("read_v3_typing_stats", {
    target: target ?? null,
  });
}

export async function resetV3TypingStats(target?: ConnectionTarget | null): Promise<void> {
  return invokeDesktop<void>("reset_v3_typing_stats", {
    target: target ?? null,
  });
}

export async function readV3InputCfg(
  target?: ConnectionTarget | null
): Promise<V3InputCfg> {
  return invokeDesktop<V3InputCfg>("read_v3_input_cfg", {
    target: target ?? null,
  });
}

export async function saveV3InputCfg(params: {
  target?: ConnectionTarget | null;
  eagerPress?: boolean | null;
  nkroEnabled?: boolean | null;
}): Promise<V3InputCfg> {
  return invokeDesktop<V3InputCfg>("save_v3_input_cfg", {
    target: params.target ?? null,
    eagerPress: params.eagerPress ?? null,
    nkroEnabled: params.nkroEnabled ?? null,
  });
}

export async function readV3Keymap(
  target?: ConnectionTarget | null
): Promise<V3KeymapSnapshot> {
  return invokeDesktop<V3KeymapSnapshot>("read_v3_keymap", {
    target: target ?? null,
  });
}

export async function setV3KeymapKey(params: {
  target?: ConnectionTarget | null;
  layer: number;
  row: number;
  col: number;
  keycode: number;
}): Promise<number> {
  return invokeDesktop<number>("set_v3_keymap_key", {
    target: params.target ?? null,
    layer: params.layer,
    row: params.row,
    col: params.col,
    keycode: params.keycode,
  });
}

export async function setV3KeymapLayerBatch(params: {
  target?: ConnectionTarget | null;
  layer: number;
  keycodes: number[];
}): Promise<void> {
  return invokeDesktop<void>("set_v3_keymap_layer_batch", {
    target: params.target ?? null,
    layer: params.layer,
    keycodes: params.keycodes,
  });
}

export async function readV3Macros(
  target?: ConnectionTarget | null
): Promise<V3MacrosSnapshot> {
  return invokeDesktop<V3MacrosSnapshot>("read_v3_macros", {
    target: target ?? null,
  });
}

export async function setV3MacroText(params: {
  target?: ConnectionTarget | null;
  macroId: number;
  text: string;
}): Promise<V3MacrosSnapshot> {
  return invokeDesktop<V3MacrosSnapshot>("set_v3_macro_text", {
    target: params.target ?? null,
    macroId: params.macroId,
    text: params.text,
  });
}

export async function resetV3Keymap(params: {
  target?: ConnectionTarget | null;
  resetMacros?: boolean;
}): Promise<void> {
  return invokeDesktop<void>("reset_v3_keymap", {
    target: params.target ?? null,
    resetMacros: params.resetMacros ?? true,
  });
}

export async function readV3TouchBarCfg(
  target?: ConnectionTarget | null
): Promise<V3TouchBarCfg> {
  return invokeDesktop<V3TouchBarCfg>("read_v3_touch_bar_cfg", {
    target: target ?? null,
  });
}

export async function saveV3TouchBarCfg(params: {
  target?: ConnectionTarget | null;
  mode: number;
  invertDir: boolean;
  ledOverlay: boolean;
  sensitivity: number;
}): Promise<V3TouchBarCfg> {
  return invokeDesktop<V3TouchBarCfg>("save_v3_touch_bar_cfg", {
    target: params.target ?? null,
    mode: params.mode,
    invertDir: params.invertDir,
    ledOverlay: params.ledOverlay,
    sensitivity: params.sensitivity,
  });
}

export async function resetV3FirmwareModule(params: {
  target?: ConnectionTarget | null;
  moduleId: number;
}): Promise<void> {
  return invokeDesktop<void>("reset_v3_firmware_module", {
    target: params.target ?? null,
    moduleId: params.moduleId,
  });
}

export async function exportConfigJson(
  target?: ConnectionTarget | null
): Promise<ConfigBackupResult | null> {
  return invokeDesktop<ConfigBackupResult | null>("export_config_json", {
    target: target ?? null,
  });
}

export async function importConfigJson(
  target?: ConnectionTarget | null
): Promise<ConfigBackupResult | null> {
  return invokeDesktop<ConfigBackupResult | null>("import_config_json", {
    target: target ?? null,
  });
}

export async function readKeyboardLighting(port?: string | null): Promise<KeyboardLightingState> {
  return invokeDesktop<KeyboardLightingState>("read_keyboard_lighting", {
    port: port ?? null,
  });
}

export async function saveKeyboardLighting(params: {
  port?: string | null;
  input: SaveLightingInput;
}): Promise<KeyboardLightingState> {
  return invokeDesktop<KeyboardLightingState>("save_keyboard_lighting", {
    port: params.port ?? null,
    input: params.input,
  });
}

export async function readCustomKeys(port?: string | null): Promise<CustomKeysState> {
  return invokeDesktop<CustomKeysState>("read_custom_keys", {
    port: port ?? null,
  });
}

export async function saveCustomKeys(params: {
  port?: string | null;
  desired: CustomKeysState;
}): Promise<CustomKeysState> {
  return invokeDesktop<CustomKeysState>("save_custom_keys", {
    port: params.port ?? null,
    desired: params.desired,
  });
}

export async function readPowerSettings(port?: string | null): Promise<PowerSettingsState> {
  return invokeDesktop<PowerSettingsState>("read_power_settings", {
    port: port ?? null,
  });
}

export async function savePowerSettings(params: {
  port?: string | null;
  desired: PowerSettingsState;
}): Promise<PowerSettingsState> {
  return invokeDesktop<PowerSettingsState>("save_power_settings", {
    port: params.port ?? null,
    desired: params.desired,
  });
}

// ==================== 固件拉取（GitHub / Gitee / CNB）与纯 Rust 烧录接口 ====================

export type ReleaseChannel = "github" | "gitee" | "cnb";
export type TargetBoard = "keyboard" | "knob" | "receiver" | "keypad" | "keypad_c6";

export interface ReleaseAssetInfo {
  name: string;
  size: number;
  downloadUrl: string;
  isFirmwareCandidate: boolean;
  targetBoards?: TargetBoard[];
  sha256Hint: string | null;
}

export interface ReleaseInfo {
  tagName: string;
  name: string;
  body: string;
  prerelease: boolean;
  publishedAt: string;
  assets: ReleaseAssetInfo[];
}

export interface ReleaseListResponse {
  channel: ReleaseChannel;
  repo: string;
  configured: boolean;
  releases: ReleaseInfo[];
}

export interface DownloadProgressEvent {
  phase: string;
  percent: number;
  downloadedBytes: number;
  totalBytes: number | null;
  message: string;
}

export interface FlashSegmentPlan {
  offset: number;
  offsetHex: string;
  fileName: string;
  filePath: string;
  size: number;
  sha256: string;
}

export interface BoardFirmwarePlan {
  board: TargetBoard;
  boardLabel: string;
  detectedProject: string | null;
  appVersion: string | null;
  idfVersion: string | null;
  supportsUpgradeOnly: boolean;
  supportsFullFlash: boolean;
  fullOverwritesNvs: boolean;
  upgradeSegments: FlashSegmentPlan[];
  fullSegments: FlashSegmentPlan[];
}

export interface ResolvedFirmwareBundle {
  sourceLabel: string;
  packageKind: "manifest_zip" | "split_bins" | "single_bin" | string;
  version: string | null;
  flavor: string | null;
  keyboardVariant: string | null;
  gitRevision: string | null;
  boards: BoardFirmwarePlan[];
  warnings: string[];
}

export interface FlashSerialPortInfo {
  port: string;
  vid: number | null;
  pid: number | null;
  bridgeLabel: string;
  product: string | null;
  serialNumber: string | null;
  isLikelyFlashPort: boolean;
  isProductCdc: boolean;
}

export interface ProbedChipInfo {
  port: string;
  chip: string;
  revision: string;
  flashSizeLabel: string;
  flashSizeBytes: number;
  macAddress: string | null;
  crystal: string;
  features: string[];
  secureBootEnabled: boolean;
  flashEncryptionEnabled: boolean;
}

export interface FlashSegmentInput {
  offset: number;
  fileName: string;
  filePath: string;
  expectedSha256: string | null;
}

export interface FlashJobInput {
  port: string;
  baud: number;
  targetBoard: TargetBoard;
  manualBootMode: boolean;
  eraseAllFirst: boolean;
  segments: FlashSegmentInput[];
}

export interface FlashProgressEvent {
  phase: "connecting" | "erasing" | "writing" | "verifying" | "done" | "error" | string;
  overallPercent: number;
  segmentIndex: number;
  segmentCount: number;
  currentAddrHex: string;
  message: string;
  logLine: string | null;
}

export interface FlashJobResult {
  chip: string;
  macAddress: string | null;
  flashSizeLabel: string;
  segmentsWritten: number;
  totalBytes: number;
  erasedAll: boolean;
}

export const DEFAULT_CHANNEL_REPOS: Record<ReleaseChannel, string> = {
  github: "NayaCcR/LX-Keyboard-Enhanced",
  gitee: "liu-xueyang/LX-Keyboard-Enhanced",
  cnb: "NayaCcR/LX-Keyboard-Enhanced",
};

export const DEFAULT_CHANNEL_WEB_URLS: Record<ReleaseChannel, string> = {
  github: "https://github.com/NayaCcR/LX-Keyboard-Enhanced",
  gitee: "https://gitee.com/liu-xueyang/LX-Keyboard-Enhanced",
  cnb: "https://cnb.cool/NayaCcR/LX-Keyboard-Enhanced",
};

export async function fetchFirmwareReleases(params: {
  channel: ReleaseChannel;
  repo?: string | null;
}): Promise<ReleaseListResponse> {
  return invokeDesktop<ReleaseListResponse>("fetch_firmware_releases", {
    channel: params.channel,
    repo: params.repo ?? null,
  });
}

export async function downloadReleaseFirmware(params: {
  assetName: string;
  downloadUrl: string;
  expectedSha256?: string | null;
}): Promise<ResolvedFirmwareBundle> {
  return invokeDesktop<ResolvedFirmwareBundle>("download_release_firmware", {
    assetName: params.assetName,
    downloadUrl: params.downloadUrl,
    expectedSha256: params.expectedSha256 ?? null,
  });
}

export async function pickLocalFirmware(): Promise<ResolvedFirmwareBundle | null> {
  return invokeDesktop<ResolvedFirmwareBundle | null>("pick_local_firmware");
}

export async function listFlashSerialPorts(): Promise<FlashSerialPortInfo[]> {
  if (!isTauriRuntime()) return [];
  return invokeDesktop<FlashSerialPortInfo[]>("list_flash_serial_ports");
}

export async function probeFlashSerialChip(params: {
  port: string;
  manualBootMode: boolean;
}): Promise<ProbedChipInfo> {
  return invokeDesktop<ProbedChipInfo>("probe_flash_serial_chip", {
    port: params.port,
    manualBootMode: params.manualBootMode,
  });
}

export async function flashDeviceFirmware(input: FlashJobInput): Promise<FlashJobResult> {
  return invokeDesktop<FlashJobResult>("flash_device_firmware", {
    input,
  });
}

export async function readBatteryPalette(port?: string | null): Promise<BatteryPaletteState> {
  return invokeDesktop<BatteryPaletteState>("read_battery_palette", {
    port: port ?? null,
  });
}

export async function saveBatteryPalette(params: {
  port?: string | null;
  desired: BatteryPaletteState;
}): Promise<BatteryPaletteState> {
  return invokeDesktop<BatteryPaletteState>("save_battery_palette", {
    port: params.port ?? null,
    desired: params.desired,
  });
}

export async function listAudioLoopbackDevices(): Promise<AudioLoopbackDevice[]> {
  if (!isTauriRuntime()) return [];
  return invokeDesktop<AudioLoopbackDevice[]>("list_audio_loopback_devices");
}

export async function getMusicReactiveState(): Promise<MusicReactiveSnapshot> {
  return invokeDesktop<MusicReactiveSnapshot>("get_music_reactive_state");
}

export async function startMusicReactive(
  params: MusicReactiveParams
): Promise<MusicReactiveSnapshot> {
  return invokeDesktop<MusicReactiveSnapshot>("start_music_reactive", { params });
}

export async function updateMusicReactiveParams(
  params: MusicReactiveParams
): Promise<MusicReactiveSnapshot> {
  return invokeDesktop<MusicReactiveSnapshot>("update_music_reactive_params", { params });
}

export async function stopMusicReactive(): Promise<MusicReactiveSnapshot> {
  return invokeDesktop<MusicReactiveSnapshot>("stop_music_reactive");
}

// ==================== 模块化磁吸小键盘（ESP32-P4 + C6）无线通信与工作台接口 ====================

export type KeypadActiveModule = "screen" | "matrix";
export type KeypadDockSide = "right" | "left";

export interface DiscoveredKeypad {
  name: string;
  ip: string;
  port: number;
  fw: string;
  module: KeypadActiveModule | string;
  side: KeypadDockSide | string;
  lastSeenMs: number;
}

export interface KeypadDeviceStatus {
  wifi: boolean;
  ip: string;
  ap: string;
  rssi: number;
  usbCount: number;
  msc: boolean;
  mscName: string;
  mscGb: number;
  voice: string;
  uptime: number;
  heapKb: number;
  module: KeypadActiveModule | string;
  moduleMode: number; // 0=auto, 1=screen, 2=matrix
  side: KeypadDockSide | string;
  gt911: boolean;
  usbRole: "wireless" | "wired" | string;
  pressedMask: number;
}

export interface PcTelemetrySnapshot {
  cpu: number;
  mem: number;
  memUsedMb: number;
  memTotalMb: number;
  netUpKbps: number;
  netDownKbps: number;
  title: string;
  artist: string;
  playing: boolean;
}

export interface VoiceChatEntry {
  timestampMs: number;
  role: "user" | "reply" | "state" | string;
  text: string;
}

export interface KeypadMacroStep {
  mod: number;
  key: number;
  delay: number;
}

export interface KeypadMacroItem {
  name: string;
  steps: KeypadMacroStep[];
}

export interface KeypadKeyBinding {
  index: number;
  label: string;
  mod: number;
  key: number;
  macroName: string;
}

export interface KeypadUsbDeviceEntry {
  addr: number;
  vid: number;
  pid: number;
  devClass: number;
  speed: number;
  product: string;
}

export interface KeypadUsbOverview {
  devices: KeypadUsbDeviceEntry[];
  msc: boolean;
  mscName: string;
  mscBytes: number;
}

export interface KeypadFsEntry {
  name: string;
  dir: boolean;
  size: number;
  mtime: number;
}

export interface KeypadFsListResponse {
  path: string;
  totalBytes: number;
  freeBytes: number;
  entries: KeypadFsEntry[];
}

export interface KeypadTransferStats {
  filesCount: number;
  totalBytes: number;
  elapsedMs: number;
  speedKbps: number;
}

export interface KeypadSpeedTestResult {
  targetRoot: string;
  testBytes: number;
  writeKbps: number;
  readKbps: number;
}

export interface KeypadHubSnapshot {
  connected: boolean;
  connecting: boolean;
  simulated?: boolean;
  host: string;
  port: number;
  autoConnect: boolean;
  pushStats: boolean;
  injectKeys: boolean;
  lastError: string | null;
  discovered: DiscoveredKeypad[];
  status: KeypadDeviceStatus | null;
  pcTelemetry: PcTelemetrySnapshot;
  voiceLogs: VoiceChatEntry[];
  pressedMask: number;
}

export interface KeypadRealtimeEvent {
  kind: "connected" | "disconnected" | "module" | "status" | "matrix_key" | "voice" | "usb" | string;
  host: string;
  module: string;
  side: string;
  keyIndex: number | null;
  keyPressed: boolean | null;
  message: string | null;
}

export interface KeypadRemoteConfig {
  wifi_ssid?: string;
  wifi_pass?: string;
  hostname?: string;
  stt_base?: string;
  stt_key?: string;
  stt_model?: string;
  llm_base?: string;
  llm_key?: string;
  llm_model?: string;
  tts_base?: string;
  tts_key?: string;
  tts_model?: string;
  tts_voice?: string;
  system_prompt?: string;
  weather_city?: string;
  latitude?: number;
  longitude?: number;
  utc_offset_min?: number;
  volume?: number;
  mic_gain_db?: number;
  brightness?: number;
  keyboard_link?: number;
  led_on?: number;
  led_mode?: number;
  led_brightness?: number;
  led_hue?: number;
  led_speed?: number;
  led_count?: number;
  led_sensitivity?: number;
  bg_path?: string;
  module_mode?: number;
  dock_side?: number;
  active_module?: string;
  gt911?: boolean;
  ap_ssid?: string;
}

const FALLBACK_KEYPAD_SNAPSHOT: KeypadHubSnapshot = {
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
    cpu: 14,
    mem: 48,
    memUsedMb: 15600,
    memTotalMb: 32768,
    netUpKbps: 12.4,
    netDownKbps: 168.5,
    title: "磁吸副屏待命",
    artist: "LX Keyboard Hub",
    playing: false,
  },
  voiceLogs: [],
  pressedMask: 0,
};

export async function keypadGetHubState(): Promise<KeypadHubSnapshot> {
  if (!isTauriRuntime()) return FALLBACK_KEYPAD_SNAPSHOT;
  return invokeDesktop<KeypadHubSnapshot>("keypad_get_hub_state");
}

export async function keypadSetHubOptions(params: {
  autoConnect?: boolean;
  pushStats?: boolean;
  injectKeys?: boolean;
}): Promise<KeypadHubSnapshot> {
  if (!isTauriRuntime()) return FALLBACK_KEYPAD_SNAPSHOT;
  return invokeDesktop<KeypadHubSnapshot>("keypad_set_hub_options", {
    autoConnect: params.autoConnect ?? null,
    pushStats: params.pushStats ?? null,
    injectKeys: params.injectKeys ?? null,
  });
}

export async function keypadConnect(host: string, port = 80): Promise<KeypadHubSnapshot> {
  return invokeDesktop<KeypadHubSnapshot>("keypad_connect", { host, port });
}

export type KeypadSimAction =
  | "snap_left"
  | "snap_right"
  | "detach"
  | "swap_screen"
  | "swap_matrix"
  | "toggle_usb_drive"
  | "press_key";

export async function keypadDisconnect(): Promise<KeypadHubSnapshot> {
  return invokeDesktop<KeypadHubSnapshot>("keypad_disconnect");
}

export async function keypadSimTrigger(
  action: KeypadSimAction,
  keyIndex?: number
): Promise<KeypadHubSnapshot> {
  return invokeDesktop<KeypadHubSnapshot>("keypad_sim_trigger", {
    action,
    keyIndex: keyIndex ?? null,
  });
}

export async function keypadReadConfig(): Promise<KeypadRemoteConfig> {
  return invokeDesktop<KeypadRemoteConfig>("keypad_read_config");
}

export async function keypadSaveConfig(config: KeypadRemoteConfig): Promise<void> {
  return invokeDesktop<void>("keypad_save_config", { config });
}

export async function keypadSetWifi(ssid: string, pass: string): Promise<void> {
  return invokeDesktop<void>("keypad_set_wifi", { ssid, pass });
}

export async function keypadSetLed(led: Partial<KeypadRemoteConfig>): Promise<void> {
  return invokeDesktop<void>("keypad_set_led", { led });
}

export async function keypadReadMacros(): Promise<KeypadMacroItem[]> {
  return invokeDesktop<KeypadMacroItem[]>("keypad_read_macros");
}

export async function keypadSaveMacros(macros: KeypadMacroItem[]): Promise<KeypadMacroItem[]> {
  return invokeDesktop<KeypadMacroItem[]>("keypad_save_macros", { macros });
}

export async function keypadPlayMacro(name: string): Promise<void> {
  return invokeDesktop<void>("keypad_play_macro", { name });
}

export async function keypadReadKeymap(): Promise<KeypadKeyBinding[]> {
  return invokeDesktop<KeypadKeyBinding[]>("keypad_read_keymap");
}

export async function keypadSaveKeymap(bindings: KeypadKeyBinding[]): Promise<KeypadKeyBinding[]> {
  return invokeDesktop<KeypadKeyBinding[]>("keypad_save_keymap", { bindings });
}

export async function keypadListUsbDevices(): Promise<KeypadUsbOverview> {
  return invokeDesktop<KeypadUsbOverview>("keypad_list_usb_devices");
}

export async function keypadFsList(path: string): Promise<KeypadFsListResponse> {
  return invokeDesktop<KeypadFsListResponse>("keypad_fs_list", { path });
}

export async function keypadFsAction(
  endpoint: "delete" | "mkdir" | "rename" | "copy",
  body: Record<string, unknown>
): Promise<void> {
  return invokeDesktop<void>("keypad_fs_action", { endpoint, body });
}

export async function keypadFsUpload(
  remoteDir: string,
  explicitPaths?: string[]
): Promise<KeypadTransferStats | null> {
  return invokeDesktop<KeypadTransferStats | null>("keypad_fs_upload", {
    remoteDir,
    explicitPaths: explicitPaths ?? null,
  });
}

export async function keypadFsDownload(remotePath: string): Promise<KeypadTransferStats | null> {
  return invokeDesktop<KeypadTransferStats | null>("keypad_fs_download", { remotePath });
}

export async function keypadFsSpeedTest(
  targetRoot: "/usb" | "/storage"
): Promise<KeypadSpeedTestResult> {
  return invokeDesktop<KeypadSpeedTestResult>("keypad_fs_speed_test", { targetRoot });
}

export async function keypadUploadWallpaperRgb565(bytes: Uint8Array): Promise<void> {
  return invokeDesktop<void>("keypad_upload_wallpaper_rgb565", {
    rgb565Bytes: Array.from(bytes),
  });
}

export async function keypadClearWallpaper(): Promise<void> {
  return invokeDesktop<void>("keypad_clear_wallpaper");
}

export async function keypadVoiceAction(
  action: "start" | "stop" | "text",
  text?: string
): Promise<void> {
  return invokeDesktop<void>("keypad_voice_action", {
    action,
    text: text ?? null,
  });
}

export async function keypadSystemAction(
  action: "usb_toggle" | "reboot" | "poweroff" | "factory"
): Promise<void> {
  return invokeDesktop<void>("keypad_system_action", { action });
}

// ==================== 开发者模式本地 HTTP API 门控 & 智能电机旋钮接口 ====================

export interface DeveloperApiStatus {
  enabled: boolean;
  listening: boolean;
  bindAddr: string;
  baseUrl: string;
}

export async function getDeveloperApiStatus(): Promise<DeveloperApiStatus> {
  if (!isTauriRuntime()) {
    return {
      enabled: false,
      listening: false,
      bindAddr: "127.0.0.1:3233",
      baseUrl: "http://127.0.0.1:3233",
    };
  }
  return invokeDesktop<DeveloperApiStatus>("get_developer_api_status");
}

export async function setBackendDeveloperMode(enabled: boolean): Promise<DeveloperApiStatus> {
  if (!isTauriRuntime()) {
    return {
      enabled,
      listening: false,
      bindAddr: "127.0.0.1:3233",
      baseUrl: "http://127.0.0.1:3233",
    };
  }
  return invokeDesktop<DeveloperApiStatus>("set_developer_mode", { enabled });
}

export type KnobActionKind = "none" | "key" | "consumer" | "mouse" | "builtin";
export type KnobTriggerMode = "standard" | "wheel_click" | "wheel_ccw_fire";

export interface KnobBinding {
  kind: KnobActionKind;
  modifier: number;
  keycode: number;
  pulses: number;
  consumerUsage: number;
  mouseSubkind: number; // 0 = vertical wheel, 1 = horizontal pan, 2 = mouse click
  mouseAmount: number;
  builtinOp: number;
  builtinParam?: number;
}

export interface KnobPreset {
  name: string;
  hapticProfile: number;
  stepMultiplier: number;
  cw: KnobBinding;
  ccw: KnobBinding;
  click: KnobBinding;
  holdCw: KnobBinding;
  holdCcw: KnobBinding;
}

export interface KnobConfig {
  customModeEnabled: boolean;
  activePreset: number;
  triggerMode?: KnobTriggerMode;
  presets: KnobPreset[];
}

export interface KnobNotifyCardState {
  iconId: number;
  r: number;
  g: number;
  b: number;
  color: string;
  pulseLevel: number;
  durationSecs: number;
  title: string;
  body: string;
  expiresAtMs: number;
}

export interface KnobStateSnapshot {
  config: KnobConfig;
  liveHapticProfile: number;
  virtualAngleDeg: number;
  stepCounter: number;
  knobPressed?: boolean;
  knobMode?: number;
  strainPressPct?: number;
  strainDebounceMs?: number;
  strainLiveLoadPct?: number;
  strainSpanCounts?: number;
  strainSupported?: boolean;
  mirrorScreenId?: number;
  mirrorFocusIdx?: number;
  mirrorSubValue?: number;
  knobBattPct?: number | null;
  mirrorUiFlags?: number;
  pomoRemSec?: number;
  activeNotifyCard?: KnobNotifyCardState | null;
  hostInjectOnRotate: boolean;
  hardwareSynced: boolean;
  knobUartOnline: boolean;
  wirelessRf?: boolean;
  batteryHoldMode?: number;
  lastAction: string;
  updatedAtMs: number;
}

export interface KnobRealtimeEvent {
  kind: string;
  virtualAngleDeg: number;
  stepCounter: number;
  deltaDeg: number;
  activePreset: number;
  customModeEnabled: boolean;
  liveHapticProfile: number;
  summary: string;
}

export type KnobActionInput =
  | { kind: "rotateSteps"; steps: number; triggerAction?: boolean; holdDown?: boolean }
  | { kind: "rotateDegrees"; degrees: number; triggerAction?: boolean }
  | {
      kind: "servoAngle";
      angleDeg: number;
      triggerAction?: boolean;
      release?: boolean;
      holdDown?: boolean;
    }
  | { kind: "hapticPulse"; strength?: number }
  | { kind: "virtualPress"; longPress?: boolean }
  | { kind: "selectPreset"; presetIndex?: number | null; customMode?: boolean | null }
  | { kind: "setHapticProfile"; profileId: number }
  | {
      kind: "setStrainTuning";
      pressPct?: number | null;
      debounceMs?: number | null;
      saveNvs?: boolean;
      tareZero?: boolean;
    }
  | { kind: "setHostInject"; enabled: boolean }
  | { kind: "setBatteryHoldMode"; holdMode: number }
  | { kind: "mirrorNavigate"; screenId: number; focusIdx?: number | null; subValue?: number | null }
  | { kind: "pomodoroControl"; cmd: number; minutes?: number | null }
  | { kind: "dismissNotify" }
  | {
      kind: "pushNotifyCard";
      iconId?: number;
      r: number;
      g: number;
      b: number;
      pulseLevel?: number;
      durationSecs?: number;
      title: string;
      body?: string;
    }
  | { kind: "resetCounter" };

export interface KnobHapticProfileMeta {
  id: number;
  label: string;
  shortLabel: string;
  stepDeg: number;
  description: string;
}

export const KNOB_HAPTIC_PROFILES: ReadonlyArray<KnobHapticProfileMeta> = [
  { id: 0, label: "原厂 10° 无限棘轮（36 档/圈，推荐）", shortLabel: "10° 无限棘轮", stepDeg: 10, description: "原版 SmartKnob 标准无限旋转棘轮手感，无首尾限位墙，适合音量与通用快捷调节" },
  { id: 1, label: "1° 极细飞梭（360 档/圈）", shortLabel: "1° 极细", stepDeg: 2, description: "高密度微棘轮刻度，适合色相微调与高精度时间轴" },
  { id: 2, label: "100 档单圈边界（0..99 止挡）", shortLabel: "100档边界", stepDeg: 3.6, description: "带首尾物理电子限位墙，适合 0%~100% 音量/不透明度" },
  { id: 4, label: "3° 细腻棘轮（Surface Dial 原版同款）", shortLabel: "3° 细腻棘轮", stepDeg: 3, description: "原版拨盘模式同款连续细齿感，适合视频逐帧步进与画布缩放" },
  { id: 5, label: "256 档无棘轮线性限位（0..255）", shortLabel: "256档顺滑", stepDeg: 2, description: "行程内无段落阻尼滑动，两端带电子限位" },
  { id: 6, label: "256 档微棘轮限位（0..255）", shortLabel: "256档微齿", stepDeg: 2, description: "256 级细腻刻度 + 首尾电子弹性限位" },
  { id: 7, label: "32 档强机械棘轮（0..31 重段落）", shortLabel: "32档重齿", stepDeg: 8.23, description: "原版高增益定位扭力，每格落点感明确" },
  { id: 8, label: "32 档轻柔机械棘轮（0..31 轻段落）", shortLabel: "32档轻齿", stepDeg: 8.23, description: "原版轻柔 32 档刻度，适合低阻力拨动" },
  { id: 9, label: "磁吸锚点吸附轨（关键档落点）", shortLabel: "磁吸锚点", stepDeg: 7, description: "特定关键档位呈现强磁吸落点手感" },
  { id: 10, label: "±6 档弹簧回中拨杆（60° 大跨距）", shortLabel: "弹簧回中", stepDeg: 30, description: "偏转触发后带回中偏置力感，适合撤销/重做与快进拨杆" },
];

const BROWSER_MOCK_KNOB_STORAGE_KEY = "lx_browser_knob_sim_v1";

function createDefaultBrowserKnobConfig(): KnobConfig {
  const mkKey = (modifier: number, keycode: number): KnobBinding => ({
    kind: "key",
    modifier,
    keycode,
    pulses: 1,
    consumerUsage: 0,
    mouseSubkind: 0,
    mouseAmount: 0,
    builtinOp: 0,
    builtinParam: 0,
  });
  const mkConsumer = (consumerUsage: number): KnobBinding => ({
    kind: "consumer",
    modifier: 0,
    keycode: 0,
    pulses: 1,
    consumerUsage,
    mouseSubkind: 0,
    mouseAmount: 0,
    builtinOp: 0,
    builtinParam: 0,
  });
  const mkMouse = (mouseSubkind: number, mouseAmount: number): KnobBinding => ({
    kind: "mouse",
    modifier: 0,
    keycode: 0,
    pulses: 1,
    consumerUsage: 0,
    mouseSubkind,
    mouseAmount,
    builtinOp: 0,
    builtinParam: 0,
  });
  const mkBuiltin = (builtinOp: number, builtinParam = 0): KnobBinding => ({
    kind: "builtin",
    modifier: 0,
    keycode: 0,
    pulses: 1,
    consumerUsage: 0,
    mouseSubkind: 0,
    mouseAmount: 0,
    builtinOp,
    builtinParam,
  });

  return {
    customModeEnabled: false,
    activePreset: 0,
    triggerMode: "standard",
    presets: [
      {
        name: "MEDIA",
        hapticProfile: 7,
        stepMultiplier: 1,
        cw: mkConsumer(0x00e9),
        ccw: mkConsumer(0x00ea),
        click: mkConsumer(0x00cd),
        holdCw: mkConsumer(0x00b5),
        holdCcw: mkConsumer(0x00b6),
      },
      {
        name: "TIMELINE",
        hapticProfile: 4,
        stepMultiplier: 1,
        cw: mkKey(0, 0x4f),
        ccw: mkKey(0, 0x50),
        click: mkKey(0, 0x2c),
        holdCw: mkKey(0x01, 0x2e),
        holdCcw: mkKey(0x01, 0x2d),
      },
      {
        name: "BRUSH",
        hapticProfile: 8,
        stepMultiplier: 1,
        cw: mkKey(0, 0x30),
        ccw: mkKey(0, 0x2f),
        click: mkKey(0x01, 0x27),
        holdCw: mkKey(0x01, 0x1c),
        holdCcw: mkKey(0x01, 0x1d),
      },
      {
        name: "SCROLL",
        hapticProfile: 0,
        stepMultiplier: 1,
        cw: mkMouse(0, -2),
        ccw: mkMouse(0, 2),
        click: mkBuiltin(7),
        holdCw: mkKey(0x01, 0x2b),
        holdCcw: mkKey(0x03, 0x2b),
      },
    ],
  };
}

let browserKnobMockState: KnobStateSnapshot | null = null;

function getBrowserKnobMock(): KnobStateSnapshot {
  if (!browserKnobMockState) {
    let savedConfig: KnobConfig | null = null;
    try {
      const raw = window.localStorage.getItem(BROWSER_MOCK_KNOB_STORAGE_KEY);
      if (raw) savedConfig = JSON.parse(raw) as KnobConfig;
    } catch {
      /* ignore */
    }
    const config =
      savedConfig && Array.isArray(savedConfig.presets) && savedConfig.presets.length === 4
        ? savedConfig
        : createDefaultBrowserKnobConfig();
    browserKnobMockState = {
      config,
      liveHapticProfile: config.presets[config.activePreset]?.hapticProfile ?? 7,
      virtualAngleDeg: 0,
      stepCounter: 0,
      knobPressed: false,
      knobMode: 0,
      strainPressPct: 65,
      strainDebounceMs: 90,
      strainLiveLoadPct: 0,
      strainSpanCounts: 62400,
      strainSupported: true,
      mirrorScreenId: 0,
      mirrorFocusIdx: 0,
      mirrorSubValue: 0,
      knobBattPct: 86,
      mirrorUiFlags: 0,
      pomoRemSec: 25 * 60,
      activeNotifyCard: null,
      hostInjectOnRotate: false,
      hardwareSynced: false,
      knobUartOnline: false,
      wirelessRf: false,
      batteryHoldMode: 3,
      lastAction: "浏览器交互模拟器已就绪",
      updatedAtMs: Date.now(),
    };
  }
  return structuredClone(browserKnobMockState);
}

function applyBrowserKnobMockAction(action: KnobActionInput): KnobStateSnapshot {
  const s = getBrowserKnobMock();
  const now = Date.now();
  switch (action.kind) {
    case "rotateSteps": {
      const meta =
        KNOB_HAPTIC_PROFILES.find((p) => p.id === s.liveHapticProfile) ??
        KNOB_HAPTIC_PROFILES[0];
      s.stepCounter += action.steps;
      s.virtualAngleDeg += action.steps * meta.stepDeg;
      s.lastAction = `模拟器旋转 ${action.steps > 0 ? `+${action.steps}` : action.steps} 格`;
      break;
    }
    case "rotateDegrees": {
      s.virtualAngleDeg += action.degrees;
      s.lastAction = `模拟器伺服旋转 ${action.degrees > 0 ? `+${action.degrees}` : action.degrees}°`;
      break;
    }
    case "servoAngle": {
      const delta = action.angleDeg - s.virtualAngleDeg;
      s.virtualAngleDeg = action.angleDeg;
      if (Math.abs(delta) >= 8) {
        s.stepCounter += Math.trunc(delta / 10);
      }
      s.lastAction = `模拟器伺服定位 → ${(((action.angleDeg % 360) + 360) % 360).toFixed(1)}°`;
      break;
    }
    case "hapticPulse":
      s.lastAction = `模拟器触觉脉冲（强度 ${action.strength ?? 1}）`;
      break;
    case "virtualPress":
      s.lastAction = action.longPress ? "模拟器长按确认" : "模拟器短按确认";
      break;
    case "selectPreset":
      if (typeof action.presetIndex === "number") {
        s.config.activePreset = Math.max(0, Math.min(3, action.presetIndex));
        s.liveHapticProfile =
          s.config.presets[s.config.activePreset]?.hapticProfile ?? s.liveHapticProfile;
      }
      if (typeof action.customMode === "boolean") {
        s.config.customModeEnabled = action.customMode;
        s.mirrorScreenId = action.customMode ? 13 : 0;
      }
      s.lastAction = `切换至预设 #${s.config.activePreset + 1} (${s.config.presets[s.config.activePreset]?.name ?? "CUSTOM"})`;
      break;
    case "setHapticProfile":
      s.liveHapticProfile = action.profileId;
      s.lastAction = `切换力反馈阻尼 Profile #${action.profileId}`;
      break;
    case "setStrainTuning":
      if (typeof action.pressPct === "number") s.strainPressPct = action.pressPct;
      if (typeof action.debounceMs === "number") s.strainDebounceMs = action.debounceMs;
      s.lastAction = action.tareZero
        ? "模拟器应变片空载去皮归零"
        : `模拟器应变片 ${s.strainPressPct}% · ${s.strainDebounceMs}ms`;
      break;
    case "setHostInject":
      s.hostInjectOnRotate = action.enabled;
      s.lastAction = action.enabled ? "已开启上位机本地快捷键模拟" : "已关闭上位机本地快捷键模拟";
      break;
    case "setBatteryHoldMode":
      s.batteryHoldMode = action.holdMode;
      s.lastAction = `离座电源策略切换为模式 ${action.holdMode}`;
      break;
    case "mirrorNavigate":
      s.mirrorScreenId = action.screenId;
      if (typeof action.focusIdx === "number") s.mirrorFocusIdx = action.focusIdx;
      if (typeof action.subValue === "number") s.mirrorSubValue = action.subValue;
      s.config.customModeEnabled = action.screenId === 13;
      s.lastAction = `镜像导航 → 屏幕 #${action.screenId} (focus=${s.mirrorFocusIdx ?? 0})`;
      break;
    case "pomodoroControl": {
      const mins = Math.max(1, Math.min(60, action.minutes ?? 25));
      s.mirrorScreenId = 11;
      s.mirrorFocusIdx = mins;
      if (action.cmd === 1) {
        s.mirrorSubValue = 1;
        s.pomoRemSec = mins * 60;
        s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) | (1 << 2);
        s.lastAction = `番茄钟开始：${mins} 分钟`;
      } else if (action.cmd === 2) {
        s.mirrorSubValue = 2;
        s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) & ~(1 << 2);
        s.lastAction = "番茄钟已暂停";
      } else if (action.cmd === 3) {
        s.mirrorSubValue = 0;
        s.pomoRemSec = mins * 60;
        s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) & ~(1 << 2);
        s.lastAction = `番茄钟时长设为 ${mins} 分钟`;
      } else {
        s.mirrorSubValue = 0;
        s.pomoRemSec = mins * 60;
        s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) & ~(1 << 2);
        s.lastAction = "番茄钟已重置";
      }
      break;
    }
    case "dismissNotify":
      s.activeNotifyCard = null;
      s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) & ~(1 << 1);
      s.lastAction = "已关闭旋钮圆屏通知卡";
      break;
    case "pushNotifyCard": {
      const dur = action.durationSecs ?? 6;
      const toHex = (n: number) => Math.max(0, Math.min(255, n)).toString(16).padStart(2, "0").toUpperCase();
      s.activeNotifyCard = {
        iconId: action.iconId ?? 1,
        r: action.r,
        g: action.g,
        b: action.b,
        color: `#${toHex(action.r)}${toHex(action.g)}${toHex(action.b)}`,
        pulseLevel: action.pulseLevel ?? 2,
        durationSecs: dur,
        title: action.title,
        body: action.body ?? "",
        expiresAtMs: now + dur * 1000,
      };
      s.mirrorUiFlags = (s.mirrorUiFlags ?? 0) | (1 << 1);
      s.lastAction = `推送圆屏通知卡：${action.title}`;
      break;
    }
    case "resetCounter":
      s.stepCounter = 0;
      s.virtualAngleDeg = 0;
      s.lastAction = "虚拟角度与计数已归零";
      break;
  }
  s.updatedAtMs = now;
  browserKnobMockState = structuredClone(s);
  return s;
}

export async function knobGetState(): Promise<KnobStateSnapshot> {
  if (!isTauriRuntime()) {
    return getBrowserKnobMock();
  }
  return invokeDesktop<KnobStateSnapshot>("knob_get_state");
}

export async function knobReadConfig(
  target?: ConnectionTarget | null
): Promise<KnobStateSnapshot> {
  if (!isTauriRuntime()) {
    return getBrowserKnobMock();
  }
  return invokeDesktop<KnobStateSnapshot>("knob_read_config", {
    target: target ?? null,
  });
}

export async function knobSaveConfig(params: {
  target?: ConnectionTarget | null;
  config: KnobConfig;
}): Promise<KnobStateSnapshot> {
  if (!isTauriRuntime()) {
    const s = getBrowserKnobMock();
    s.config = structuredClone(params.config);
    s.updatedAtMs = Date.now();
    s.lastAction = "浏览器模拟配置已保存至 localStorage";
    browserKnobMockState = structuredClone(s);
    try {
      window.localStorage.setItem(
        BROWSER_MOCK_KNOB_STORAGE_KEY,
        JSON.stringify(params.config)
      );
    } catch {
      /* ignore */
    }
    return s;
  }
  return invokeDesktop<KnobStateSnapshot>("knob_save_config", {
    target: params.target ?? null,
    config: params.config,
  });
}

export async function knobExecuteAction(params: {
  target?: ConnectionTarget | null;
  action: KnobActionInput;
}): Promise<KnobStateSnapshot> {
  if (!isTauriRuntime()) {
    return applyBrowserKnobMockAction(params.action);
  }
  return invokeDesktop<KnobStateSnapshot>("knob_execute_action", {
    target: params.target ?? null,
    action: params.action,
  });
}

export async function knobPollTelemetry(
  target?: ConnectionTarget | null
): Promise<KnobStateSnapshot> {
  if (!isTauriRuntime()) {
    return getBrowserKnobMock();
  }
  return invokeDesktop<KnobStateSnapshot>("knob_poll_telemetry", {
    target: target ?? null,
  });
}

// ==================== Wi-Fi 连接状态 / 配网 & 局域网 Web / MQTT 通知联动 ====================

export interface V3WifiStatus {
  started: boolean;
  ready: boolean;
  connecting: boolean;
  powerSave: boolean;
  profilePresent: boolean;
  webRunning: boolean;
  mqttConnected: boolean;
  mqttEnabled: boolean;
  channel: number;
  rssi: number | null;
  ip: string | null;
  disconnectReason: number;
  peerIp: string | null;
  httpPort: number;
  ssid: string;
  mdnsHost: string;
}

export type WifiActionInput =
  | { kind: "reconnect" }
  | { kind: "disconnect" }
  | { kind: "setCredentials"; ssid: string; password: string }
  | { kind: "setReceiverIp"; ip: string };

export interface V3NotifyConfig {
  webEnabled: boolean;
  mqttEnabled: boolean;
  haDiscovery: boolean;
  knobHaptic: boolean;
  webRunning: boolean;
  mqttConnected: boolean;
  hasPassword: boolean;
  storageReady: boolean;
  coredumpPresent: boolean;
  httpPort: number;
  mqttUri: string;
  mqttTopic: string;
  mqttUser: string;
}

export interface V3NotifyConfigSaveInput {
  webEnabled: boolean;
  mqttEnabled: boolean;
  haDiscovery: boolean;
  knobHaptic: boolean;
  httpPort: number;
  mqttUri: string;
  mqttTopic: string;
  mqttUser: string;
  mqttPass: string | null;
}

export interface V3NotifyTriggerInput {
  effect: number; // 0=wave, 1=breath, 2=top, 3=split
  r: number;
  g: number;
  b: number;
  durationMs: number;
  knobPulse: number; // 0..3
}

export const NOTIFY_EFFECT_OPTIONS: ReadonlyArray<{
  value: number;
  label: string;
  desc: string;
}> = [
  { value: 0, label: "横扫光波", desc: "彩色光浪从左到右横扫全键后还原" },
  { value: 1, label: "柔和呼吸", desc: "全键柔和渐亮渐暗呼吸提示" },
  { value: 2, label: "顶排轻闪", desc: "仅在功能键顶排轻闪，不打扰打字" },
  { value: 3, label: "左右交替", desc: "左右分区交替脉动，适合重要告警" },
];

export async function readV3WifiStatus(
  target?: ConnectionTarget | null
): Promise<V3WifiStatus> {
  return invokeDesktop<V3WifiStatus>("read_v3_wifi_status", {
    target: target ?? null,
  });
}

export async function executeV3WifiAction(params: {
  target?: ConnectionTarget | null;
  action: WifiActionInput;
}): Promise<V3WifiStatus> {
  return invokeDesktop<V3WifiStatus>("execute_v3_wifi_action", {
    target: params.target ?? null,
    action: params.action,
  });
}

export async function readV3NotifyConfig(
  target?: ConnectionTarget | null
): Promise<V3NotifyConfig> {
  return invokeDesktop<V3NotifyConfig>("read_v3_notify_config", {
    target: target ?? null,
  });
}

export async function saveV3NotifyConfig(params: {
  target?: ConnectionTarget | null;
  input: V3NotifyConfigSaveInput;
}): Promise<V3NotifyConfig> {
  return invokeDesktop<V3NotifyConfig>("save_v3_notify_config", {
    target: params.target ?? null,
    input: params.input,
  });
}

export async function triggerV3Notify(params: {
  target?: ConnectionTarget | null;
  input: V3NotifyTriggerInput;
}): Promise<V3NotifyConfig> {
  return invokeDesktop<V3NotifyConfig>("trigger_v3_notify", {
    target: params.target ?? null,
    input: params.input,
  });
}

export async function openLanUrl(url: string): Promise<void> {
  if (!isTauriRuntime()) {
    window.open(url, "_blank", "noopener,noreferrer");
    return;
  }
  return invokeDesktop<void>("open_lan_url", { url });
}

// ==================== 统一无线 OTA (Wi-Fi 秒刷 + BLE 兜底) & 前台应用自动切预设 ====================

export interface OtaStatusInfo {
  supported: boolean;
  runningSlot: number;
  nextLabel: string;
  state: number;
  maxChunk: number;
  partSize: number;
  received: number;
  totalSize: number;
  transport: string;
  lastError: string;
}

export interface OtaProgressEvent {
  phase: "preparing" | "uploading" | "verifying" | "rebooting" | "error" | string;
  percent: number;
  sentBytes: number;
  totalBytes: number;
  speedKbps: number;
  message: string;
}

export interface WirelessOtaInput {
  mode: "wifi" | "v3";
  filePath: string;
  wifiHost?: string | null;
  wifiPort?: number | null;
  target?: ConnectionTarget | null;
}

export interface WirelessOtaResult {
  mode: string;
  bytesSent: number;
  sha256: string;
  elapsedMs: number;
  appVersion: string;
  message: string;
}

export async function probeWirelessOta(params: {
  mode: "wifi" | "v3";
  wifiHost?: string | null;
  wifiPort?: number | null;
  target?: ConnectionTarget | null;
}): Promise<OtaStatusInfo> {
  return invokeDesktop<OtaStatusInfo>("probe_wireless_ota", {
    mode: params.mode,
    wifiHost: params.wifiHost ?? null,
    wifiPort: params.wifiPort ?? null,
    target: params.target ?? null,
  });
}

export async function startWirelessOta(input: WirelessOtaInput): Promise<WirelessOtaResult> {
  return invokeDesktop<WirelessOtaResult>("start_wireless_ota", { input });
}

export interface AppPresetRule {
  id: string;
  processNames: string;
  label: string;
  presetIndex: number;
  enabled: boolean;
}

export interface AppWatchConfig {
  enabled: boolean;
  rules: AppPresetRule[];
}

export interface AppWatchSnapshot {
  enabled: boolean;
  rules: AppPresetRule[];
  currentProcess: string | null;
  matchedRuleLabel: string | null;
  lastSwitchedPreset: number | null;
  message: string;
}

export async function appWatchGetState(): Promise<AppWatchSnapshot> {
  return invokeDesktop<AppWatchSnapshot>("app_watch_get_state");
}

export async function appWatchUpdateConfig(params: {
  config: AppWatchConfig;
  target?: ConnectionTarget | null;
}): Promise<AppWatchSnapshot> {
  return invokeDesktop<AppWatchSnapshot>("app_watch_update_config", {
    config: params.config,
    target: params.target ?? null,
  });
}
