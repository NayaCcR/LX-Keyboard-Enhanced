/**
 * QMK / VIA 16-bit keycode definitions & 1:1 LX Keyboard 80-key LED <-> VIA (row, col) mapping.
 *
 * Matches `keyboard/main/via_keymap.c` and `keyboard/components/input_core/input_core.c`.
 */

export const QMK_KC_NO = 0x0000;
export const QMK_KC_TRNS = 0x0001;
export const QMK_MO_1 = 0x5221;
export const QMK_MO_2 = 0x5222;
export const QMK_MO_3 = 0x5223;
export const QMK_MACRO_BASE = 0x7700;
export const QMK_TOUCH_MODE_NEXT = 0x7800;
export const QMK_TOUCH_MODE_PREV = 0x7801;

/** Map PlateKeyDef.ledIndex (0..79) to firmware VIA matrix (row: 0..5, col: 0..15). */
export function ledIndexToViaRC(ledIndex: number): [number, number] | null {
  if (ledIndex >= 0 && ledIndex <= 12) return [0, ledIndex];
  if (ledIndex >= 13 && ledIndex <= 26) return [1, 26 - ledIndex];
  if (ledIndex >= 27 && ledIndex <= 40) return [2, ledIndex - 27];
  if (ledIndex >= 41 && ledIndex <= 53) return [3, 53 - ledIndex];
  if (ledIndex >= 54 && ledIndex <= 65) return [4, ledIndex - 54];
  switch (ledIndex) {
    case 73:
      return [5, 0]; // LCtrl
    case 72:
      return [5, 1]; // LWin
    case 71:
      return [5, 2]; // LAlt
    case 70:
      return [5, 3]; // Space
    case 68:
      return [5, 4]; // RAlt
    case 69:
      return [5, 5]; // Fn
    case 66:
      return [5, 6]; // RCtrl
    case 67:
      return [5, 7]; // PTT
    case 74:
      return [4, 13]; // CustL
    case 76:
      return [4, 14]; // Up
    case 75:
      return [4, 15]; // CustR
    case 77:
      return [5, 13]; // Left
    case 78:
      return [5, 14]; // Down
    case 79:
      return [5, 15]; // Right
    default:
      return null;
  }
}

export interface KeycodeDef {
  code: number;
  short: string;
  label: string;
  category: "basic" | "nav" | "mod" | "media" | "layer" | "macro";
}

export const KEYCODE_CATALOG: ReadonlyArray<KeycodeDef> = [
  // Basic letters A-Z (0x04..0x1D)
  ...Array.from({ length: 26 }, (_, i) => {
    const ch = String.fromCharCode(65 + i);
    return { code: 0x04 + i, short: ch, label: ch, category: "basic" as const };
  }),
  // Digits 1..9, 0 (0x1E..0x27)
  { code: 0x1e, short: "1", label: "1 !", category: "basic" },
  { code: 0x1f, short: "2", label: "2 @", category: "basic" },
  { code: 0x20, short: "3", label: "3 #", category: "basic" },
  { code: 0x21, short: "4", label: "4 $", category: "basic" },
  { code: 0x22, short: "5", label: "5 %", category: "basic" },
  { code: 0x23, short: "6", label: "6 ^", category: "basic" },
  { code: 0x24, short: "7", label: "7 &", category: "basic" },
  { code: 0x25, short: "8", label: "8 *", category: "basic" },
  { code: 0x26, short: "9", label: "9 (", category: "basic" },
  { code: 0x27, short: "0", label: "0 )", category: "basic" },
  // Punctuation & Core keys
  { code: 0x28, short: "Enter", label: "Enter 回车", category: "basic" },
  { code: 0x29, short: "Esc", label: "Escape", category: "basic" },
  { code: 0x2a, short: "Bksp", label: "Backspace 退格", category: "basic" },
  { code: 0x2b, short: "Tab", label: "Tab 制表", category: "basic" },
  { code: 0x2c, short: "Space", label: "Space 空格", category: "basic" },
  { code: 0x2d, short: "-", label: "- _", category: "basic" },
  { code: 0x2e, short: "=", label: "= +", category: "basic" },
  { code: 0x2f, short: "[", label: "[ {", category: "basic" },
  { code: 0x30, short: "]", label: "] }", category: "basic" },
  { code: 0x31, short: "\\", label: "\\ |", category: "basic" },
  { code: 0x33, short: ";", label: "; :", category: "basic" },
  { code: 0x34, short: "'", label: "' \"", category: "basic" },
  { code: 0x35, short: "`", label: "` ~", category: "basic" },
  { code: 0x36, short: ",", label: ", <", category: "basic" },
  { code: 0x37, short: ".", label: ". >", category: "basic" },
  { code: 0x38, short: "/", label: "/ ?", category: "basic" },
  { code: 0x39, short: "Caps", label: "Caps Lock", category: "basic" },

  // Function & Navigation (nav)
  ...Array.from({ length: 12 }, (_, i) => ({
    code: 0x3a + i,
    short: `F${i + 1}`,
    label: `F${i + 1}`,
    category: "nav" as const,
  })),
  ...Array.from({ length: 12 }, (_, i) => ({
    code: 0x68 + i,
    short: `F${i + 13}`,
    label: `F${i + 13}`,
    category: "nav" as const,
  })),
  { code: 0x46, short: "PrtSc", label: "Print Screen 截图", category: "nav" },
  { code: 0x47, short: "ScrLk", label: "Scroll Lock", category: "nav" },
  { code: 0x48, short: "Pause", label: "Pause / Break", category: "nav" },
  { code: 0x49, short: "Ins", label: "Insert 插入", category: "nav" },
  { code: 0x4a, short: "Home", label: "Home 行首", category: "nav" },
  { code: 0x4b, short: "PgUp", label: "Page Up 上页", category: "nav" },
  { code: 0x4c, short: "Del", label: "Delete 删除", category: "nav" },
  { code: 0x4d, short: "End", label: "End 行尾", category: "nav" },
  { code: 0x4e, short: "PgDn", label: "Page Down 下页", category: "nav" },
  { code: 0x4f, short: "→", label: "Right 右方向", category: "nav" },
  { code: 0x50, short: "←", label: "Left 左方向", category: "nav" },
  { code: 0x51, short: "↓", label: "Down 下方向", category: "nav" },
  { code: 0x52, short: "↑", label: "Up 上方向", category: "nav" },
  { code: 0x53, short: "NumLk", label: "Num Lock", category: "nav" },
  { code: 0x65, short: "Menu", label: "App / 右键菜单", category: "nav" },

  // Modifiers (mod)
  { code: 0xe0, short: "LCtrl", label: "左 Ctrl", category: "mod" },
  { code: 0xe1, short: "LShift", label: "左 Shift", category: "mod" },
  { code: 0xe2, short: "LAlt", label: "左 Alt", category: "mod" },
  { code: 0xe3, short: "LWin", label: "左 Win / Cmd", category: "mod" },
  { code: 0xe4, short: "RCtrl", label: "右 Ctrl", category: "mod" },
  { code: 0xe5, short: "RShift", label: "右 Shift", category: "mod" },
  { code: 0xe6, short: "RAlt", label: "右 Alt", category: "mod" },
  { code: 0xe7, short: "RWin", label: "右 Win / Cmd", category: "mod" },

  // Media (VIA Consumer usages supported by input_core.c 0x00A8..0x00AE)
  { code: 0x00a8, short: "Mute", label: "静音 Mute", category: "media" },
  { code: 0x00a9, short: "Vol+", label: "音量 +", category: "media" },
  { code: 0x00aa, short: "Vol-", label: "音量 -", category: "media" },
  { code: 0x00ab, short: "Next", label: "下一曲", category: "media" },
  { code: 0x00ac, short: "Prev", label: "上一曲", category: "media" },
  { code: 0x00ad, short: "Stop", label: "停止播放", category: "media" },
  { code: 0x00ae, short: "Play", label: "播放 / 暂停", category: "media" },

  // Layer, Transparent, Disabled, and Touch Bar Mode shortcuts
  { code: QMK_KC_TRNS, short: "▽", label: "▽ 透传下层 (KC_TRNS)", category: "layer" },
  { code: QMK_KC_NO, short: "禁用", label: "无动作 / 禁用 (KC_NO)", category: "layer" },
  { code: QMK_MO_1, short: "MO(1)", label: "按住切 Layer 1 (Fn)", category: "layer" },
  { code: QMK_MO_2, short: "MO(2)", label: "按住切 Layer 2", category: "layer" },
  { code: QMK_MO_3, short: "MO(3)", label: "按住切 Layer 3", category: "layer" },
  { code: QMK_TOUCH_MODE_NEXT, short: "触条+", label: "触摸条：切换下一模式", category: "layer" },
  { code: QMK_TOUCH_MODE_PREV, short: "触条-", label: "触摸条：切换上一模式", category: "layer" },

  // 16 Macros M0..M15
  ...Array.from({ length: 16 }, (_, i) => ({
    code: QMK_MACRO_BASE + i,
    short: `M${i}`,
    label: `文本宏 M${i}`,
    category: "macro" as const,
  })),
];

const BY_CODE = new Map<number, KeycodeDef>(KEYCODE_CATALOG.map((k) => [k.code, k]));

export const QUICK_COMBO_PRESETS: ReadonlyArray<{ label: string; code: number }> = [
  { label: "Ctrl+C 复制", code: 0x0106 },
  { label: "Ctrl+V 粘贴", code: 0x0119 },
  { label: "Ctrl+X 剪切", code: 0x011b },
  { label: "Ctrl+Z 撤销", code: 0x011d },
  { label: "Ctrl+Y 重做", code: 0x011c },
  { label: "Ctrl+S 保存", code: 0x0116 },
  { label: "Ctrl+A 全选", code: 0x0104 },
  { label: "Alt+Tab 切换", code: 0x042b },
  { label: "Alt+F4 关闭", code: 0x043d },
  { label: "Win+Shift+S 截屏", code: 0x0a16 },
  { label: "Ctrl+Shift+Esc 任务管理", code: 0x0329 },
  { label: "触摸条切模式", code: QMK_TOUCH_MODE_NEXT },
];

/**
 * QMK modifier combo encoding (matches `input_core.c` lines 196-200):
 * bits 8..11 = LCtrl(1), LShift(2), LAlt(4), LGui(8); bit 12 = right-side mods.
 */
export function splitQmkCombo(kc: number): { modMask: number; basic: number } | null {
  if (kc >= 0x0100 && kc <= 0x1fff) {
    return {
      modMask: (kc >> 8) & 0x0f,
      basic: kc & 0xff,
    };
  }
  return null;
}

export function makeQmkCombo(modMask: number, basic: number): number {
  const m = modMask & 0x0f;
  const b = basic & 0xff;
  return m ? (m << 8) | b : b;
}

export function formatQmkShort(kc: number): string {
  const direct = BY_CODE.get(kc);
  if (direct) return direct.short;
  const combo = splitQmkCombo(kc);
  if (combo) {
    const parts: string[] = [];
    if (combo.modMask & 0x01) parts.push("C");
    if (combo.modMask & 0x02) parts.push("S");
    if (combo.modMask & 0x04) parts.push("A");
    if (combo.modMask & 0x08) parts.push("W");
    const base = BY_CODE.get(combo.basic)?.short ?? `0x${combo.basic.toString(16).toUpperCase()}`;
    return `${parts.join("")}+${base}`;
  }
  return `0x${kc.toString(16).toUpperCase().padStart(4, "0")}`;
}

export function formatQmkLong(kc: number): string {
  const direct = BY_CODE.get(kc);
  if (direct) return direct.label;
  const combo = splitQmkCombo(kc);
  if (combo) {
    const parts: string[] = [];
    if (combo.modMask & 0x01) parts.push("Ctrl");
    if (combo.modMask & 0x02) parts.push("Shift");
    if (combo.modMask & 0x04) parts.push("Alt");
    if (combo.modMask & 0x08) parts.push("Win");
    const base = BY_CODE.get(combo.basic)?.short ?? `0x${combo.basic.toString(16).toUpperCase()}`;
    return [...parts, base].join(" + ");
  }
  return `自定义键码 0x${kc.toString(16).toUpperCase().padStart(4, "0")}`;
}

const DOM_TO_HID_BASIC: Record<string, number> = {
  KeyA: 0x04, KeyB: 0x05, KeyC: 0x06, KeyD: 0x07, KeyE: 0x08, KeyF: 0x09, KeyG: 0x0a,
  KeyH: 0x0b, KeyI: 0x0c, KeyJ: 0x0d, KeyK: 0x0e, KeyL: 0x0f, KeyM: 0x10, KeyN: 0x11,
  KeyO: 0x12, KeyP: 0x13, KeyQ: 0x14, KeyR: 0x15, KeyS: 0x16, KeyT: 0x17, KeyU: 0x18,
  KeyV: 0x19, KeyW: 0x1a, KeyX: 0x1b, KeyY: 0x1c, KeyZ: 0x1d,
  Digit1: 0x1e, Digit2: 0x1f, Digit3: 0x20, Digit4: 0x21, Digit5: 0x22,
  Digit6: 0x23, Digit7: 0x24, Digit8: 0x25, Digit9: 0x26, Digit0: 0x27,
  Enter: 0x28, Escape: 0x29, Backspace: 0x2a, Tab: 0x2b, Space: 0x2c,
  Minus: 0x2d, Equal: 0x2e, BracketLeft: 0x2f, BracketRight: 0x30, Backslash: 0x31,
  Semicolon: 0x33, Quote: 0x34, Backquote: 0x35, Comma: 0x36, Period: 0x37, Slash: 0x38,
  CapsLock: 0x39,
  F1: 0x3a, F2: 0x3b, F3: 0x3c, F4: 0x3d, F5: 0x3e, F6: 0x3f,
  F7: 0x40, F8: 0x41, F9: 0x42, F10: 0x43, F11: 0x44, F12: 0x45,
  PrintScreen: 0x46, ScrollLock: 0x47, Pause: 0x48, Insert: 0x49, Home: 0x4a,
  PageUp: 0x4b, Delete: 0x4c, End: 0x4d, PageDown: 0x4e,
  ArrowRight: 0x4f, ArrowLeft: 0x50, ArrowDown: 0x51, ArrowUp: 0x52,
  ContextMenu: 0x65,
  F13: 0x68, F14: 0x69, F15: 0x6a, F16: 0x6b, F17: 0x6c, F18: 0x6d,
  F19: 0x6e, F20: 0x6f, F21: 0x70, F22: 0x71, F23: 0x72, F24: 0x73,
  ControlLeft: 0xe0, ShiftLeft: 0xe1, AltLeft: 0xe2, MetaLeft: 0xe3,
  ControlRight: 0xe4, ShiftRight: 0xe5, AltRight: 0xe6, MetaRight: 0xe7,
};

export function domEventToQmkKeycode(e: KeyboardEvent): number | null {
  const basic = DOM_TO_HID_BASIC[e.code];
  if (basic === undefined) return null;
  // Pure modifier keys themselves shouldn't be wrapped in a combo
  if (basic >= 0xe0 && basic <= 0xe7) return basic;
  let mod = 0;
  if (e.ctrlKey) mod |= 0x01;
  if (e.shiftKey) mod |= 0x02;
  if (e.altKey) mod |= 0x04;
  if (e.metaKey) mod |= 0x08;
  return makeQmkCombo(mod, basic);
}
