/**
 * 魔改版（ModdedVersion V1）键盘实测定位板（Plate）、完整 12 灯珠环形灯带与内嵌旋钮舱几何定义。
 *
 * 几何尺寸由 `tools/魔改版_定位板.png` CAD 像素精确标定（1u = 19.05mm）：
 * - 主键区左块（0.00u .. 15.00u，高 6.50u）：
 *   - Row 0 (y=0.00u)：Esc (0u) | 1u 间隔 | F1..F4 (2..5u) | 0.5u 间隔 | F5..F8 (6.5..9.5u) | 0.5u 间隔 | F9..F12 (11..14u)
 *   - Row 1 (y=1.50u)：`~ .. =+ (13×1u) + Backspace (2u)
 *   - Row 2 (y=2.50u)：Tab (1.5u) + Q..P [ ] (12×1u) + \| (1.5u)
 *   - Row 3 (y=3.50u)：Caps (1.75u) + A..' (11×1u) + Enter (2.25u)
 *   - Row 4 (y=4.50u)：LShift (2.25u) + Z../ (10×1u) + RShift (2.75u)
 *   - Row 5 (y=5.50u)：LCtrl/Win/LAlt (3×1.25u) + Space (6.25u) + RAlt/Fn/RCtrl/语音 (4×1.25u)
 * - 右下独立 3×2 六键区（x=15.25u .. 18.25u，与主区间隔 0.25u）：
 *   - Row 4 右 (y=4.50u)：[自定1 (15.25u)] [↑ (16.25u)] [自定2 (17.25u)]
 *   - Row 5 右 (y=5.50u)：[← (15.25u)]     [↓ (16.25u)] [→ (17.25u)]
 * - 右上旋钮与 360° 完整灯环舱（圆心 cx=16.68u, cy=1.72u）：
 *   - 外圈 12 颗 WS2812 构成完整环形灯带（LED 84..95，每颗 30°）：北向 84/95 跟随主灯效，85..94 为 10 段环形电量弧
 *   - 灯环内部同心预留圆形多媒体旋钮（Knob）交互舱
 * - 灯环下方长条胶囊导光窗（y=3.68u..4.06u）：状态指示灯 80(CAPS) / 81(NUM) / 82(MODE)
 */

export interface PlateKeyDef {
  /** 唯一键位标识 */
  id: string;
  /** 键帽主字符 */
  label: string;
  /** 左上角上档副字符（如 `~`、`!`、`@`） */
  shiftLabel?: string;
  /** 底部功能副标签（如 `自定1`、`PTT`） */
  subLabel?: string;
  /** 键位语义分组，用于键帽配色层次与排版字号优化 */
  kind?: "alpha" | "mod" | "accent" | "custom" | "arrow";
  /** 左上角 X（单位：1u = 19.05mm） */
  x: number;
  /** 左上角 Y（单位：1u） */
  y: number;
  /** 键帽宽度（单位：1u） */
  w: number;
  /** 键帽高度（单位：1u） */
  h: number;
  /** 对应固件 WS2812 灯珠序号（0..79） */
  ledIndex: number;
  /** 固件二维特效半键坐标 `s_key_xy[ledIndex]`（x: 0..29, y: 0..10） */
  firmwareXY: readonly [number, number];
}

export interface PlateStatusLedDef {
  id: string;
  label: string;
  /** 在胶囊状态窗内的序号 0..2 */
  slot: number;
  /** 对应固件 WS2812 灯珠序号（80=Caps, 81=Num, 82=Mode） */
  ledIndex: number;
}

export interface PlateRingSegmentDef {
  id: string;
  /** 固件 WS2812 灯珠序号（84..95，共 12 颗围成 360° 完整灯环） */
  ledIndex: number;
  /** 起始角度（度，0° 为正北 12 点钟方向，顺时针递增） */
  startDeg: number;
  /** 结束角度（度，顺时针） */
  endDeg: number;
  /** 实机默认角色：north=跟随键盘灯效(84/95)，battery=10段电量弧(85..94) */
  role: "north" | "battery";
  /** 对应的电量档位（10%..100%，仅 role === "battery" 时有效） */
  batteryStepPct?: number;
}

export interface PlateKnobRingGeometry {
  /** 圆心 X（1u） */
  cx: number;
  /** 圆心 Y（1u） */
  cy: number;
  /** 定位板圆形开孔外半径（1u） */
  cutoutRadiusU: number;
  /** 灯环导光外半径（1u） */
  ringOuterRadiusU: number;
  /** 灯环导光内半径（1u） */
  ringInnerRadiusU: number;
  /** 内嵌旋钮金属外圈半径（1u） */
  knobOuterRadiusU: number;
  /** 内嵌旋钮圆形屏幕半径（1u） */
  knobScreenRadiusU: number;
  /** 12 颗环形灯珠定义（84..95） */
  segments: ReadonlyArray<PlateRingSegmentDef>;
}

export interface PlateStatusPillGeometry {
  x: number;
  y: number;
  w: number;
  h: number;
  leds: ReadonlyArray<PlateStatusLedDef>;
}

export interface PlateFlexCutDef {
  x: number;
  y: number;
  w: number;
  h: number;
}

export interface KeyboardPlateLayout {
  id: string;
  name: string;
  isPlaceholder: boolean;
  /** 配列总宽（1u） */
  widthU: number;
  /** 配列总高（1u） */
  heightU: number;
  /** 80 颗主键区轴位（0..79） */
  keys: ReadonlyArray<PlateKeyDef>;
  /** 右上 360° 完整 12 灯珠灯环 + 内嵌旋钮几何定义 */
  knobRing: PlateKnobRingGeometry;
  /** 灯环下方胶囊状态导光窗（80..82） */
  statusPill: PlateStatusPillGeometry;
  /** 定位板开槽（Flex Cuts）装饰几何线，还原 CAD 定位板质感 */
  flexCuts: ReadonlyArray<PlateFlexCutDef>;
}

/** 固件 `user_controls.c` 中定义的 `s_key_xy[80][2]` 半键坐标，用于 2D 涟漪与 8 段频谱完全对齐固件。 */
export const FIRMWARE_KEY_XY: ReadonlyArray<readonly [number, number]> = [
  [0, 0], [4, 0], [6, 0], [8, 0], [10, 0], [13, 0], [15, 0], [17, 0],
  [19, 0], [22, 0], [24, 0], [26, 0], [28, 0], [27, 2], [24, 2], [22, 2],
  [20, 2], [18, 2], [16, 2], [14, 2], [12, 2], [10, 2], [8, 2], [6, 2],
  [4, 2], [2, 2], [0, 2], [0, 4], [3, 4], [5, 4], [7, 4], [9, 4],
  [11, 4], [13, 4], [15, 4], [17, 4], [19, 4], [21, 4], [23, 4], [25, 4],
  [27, 4], [26, 6], [23, 6], [21, 6], [19, 6], [17, 6], [15, 6], [13, 6],
  [11, 6], [9, 6], [7, 6], [5, 6], [3, 6], [0, 6], [0, 8], [3, 8],
  [5, 8], [7, 8], [9, 8], [11, 8], [13, 8], [15, 8], [17, 8], [19, 8],
  [21, 8], [24, 8], [21, 10], [24, 10], [17, 10], [20, 10], [11, 10], [4, 10],
  [2, 10], [0, 10], [27, 6], [29, 6], [27, 8], [25, 8], [27, 10], [29, 10],
];

function key(
  id: string,
  label: string,
  x: number,
  y: number,
  w: number,
  ledIndex: number,
  opts?: {
    shiftLabel?: string;
    subLabel?: string;
    kind?: PlateKeyDef["kind"];
  }
): PlateKeyDef {
  return {
    id,
    label,
    shiftLabel: opts?.shiftLabel,
    subLabel: opts?.subLabel,
    kind: opts?.kind ?? "alpha",
    x,
    y,
    w,
    h: 1,
    ledIndex,
    firmwareXY: FIRMWARE_KEY_XY[ledIndex] ?? [0, 0],
  };
}

const MODDED_V1_KEYS: PlateKeyDef[] = [
  // Row 0: Function Row (y = 0.00u, CAD: Esc@0u, F1..F4@2..5u, F5..F8@6.5..9.5u, F9..F12@11..14u)
  key("esc", "Esc", 0, 0, 1, 0, { kind: "accent" }),
  key("f1", "F1", 2, 0, 1, 1, { kind: "alpha" }),
  key("f2", "F2", 3, 0, 1, 2, { kind: "alpha" }),
  key("f3", "F3", 4, 0, 1, 3, { kind: "alpha" }),
  key("f4", "F4", 5, 0, 1, 4, { kind: "alpha" }),
  key("f5", "F5", 6.5, 0, 1, 5, { kind: "mod" }),
  key("f6", "F6", 7.5, 0, 1, 6, { kind: "mod" }),
  key("f7", "F7", 8.5, 0, 1, 7, { kind: "mod" }),
  key("f8", "F8", 9.5, 0, 1, 8, { kind: "mod" }),
  key("f9", "F9", 11, 0, 1, 9, { kind: "alpha" }),
  key("f10", "F10", 12, 0, 1, 10, { kind: "alpha" }),
  key("f11", "F11", 13, 0, 1, 11, { kind: "alpha" }),
  key("f12", "F12", 14, 0, 1, 12, { kind: "alpha" }),

  // Row 1: Number Row (y = 1.50u, LED 26..13 serpentine R<-L)
  key("grave", "`", 0, 1.5, 1, 26, { shiftLabel: "~" }),
  key("k1", "1", 1, 1.5, 1, 25, { shiftLabel: "!", subLabel: "USB" }),
  key("k2", "2", 2, 1.5, 1, 24, { shiftLabel: "@", subLabel: "BLE" }),
  key("k3", "3", 3, 1.5, 1, 23, { shiftLabel: "#", subLabel: "WiFi" }),
  key("k4", "4", 4, 1.5, 1, 22, { shiftLabel: "$", subLabel: "2.4G" }),
  key("k5", "5", 5, 1.5, 1, 21, { shiftLabel: "%" }),
  key("k6", "6", 6, 1.5, 1, 20, { shiftLabel: "^" }),
  key("k7", "7", 7, 1.5, 1, 19, { shiftLabel: "&" }),
  key("k8", "8", 8, 1.5, 1, 18, { shiftLabel: "*" }),
  key("k9", "9", 9, 1.5, 1, 17, { shiftLabel: "(" }),
  key("k0", "0", 10, 1.5, 1, 16, { shiftLabel: ")" }),
  key("minus", "-", 11, 1.5, 1, 15, { shiftLabel: "_" }),
  key("equal", "=", 12, 1.5, 1, 14, { shiftLabel: "+" }),
  key("bksp", "Backspace", 13, 1.5, 2, 13, { kind: "mod" }),

  // Row 2: QWERTY Row (y = 2.50u, LED 27..40 L->R)
  key("tab", "Tab", 0, 2.5, 1.5, 27, { kind: "mod" }),
  key("q", "Q", 1.5, 2.5, 1, 28),
  key("w", "W", 2.5, 2.5, 1, 29),
  key("e", "E", 3.5, 2.5, 1, 30),
  key("r", "R", 4.5, 2.5, 1, 31),
  key("t", "T", 5.5, 2.5, 1, 32),
  key("y", "Y", 6.5, 2.5, 1, 33),
  key("u", "U", 7.5, 2.5, 1, 34),
  key("i", "I", 8.5, 2.5, 1, 35),
  key("o", "O", 9.5, 2.5, 1, 36),
  key("p", "P", 10.5, 2.5, 1, 37),
  key("lbr", "[", 11.5, 2.5, 1, 38, { shiftLabel: "{" }),
  key("rbr", "]", 12.5, 2.5, 1, 39, { shiftLabel: "}" }),
  key("bslash", "\\", 13.5, 2.5, 1.5, 40, { shiftLabel: "|", kind: "mod" }),

  // Row 3: Home Row (y = 3.50u, LED 53..41 R<-L)
  key("caps", "Caps", 0, 3.5, 1.75, 53, { kind: "mod" }),
  key("a", "A", 1.75, 3.5, 1, 52),
  key("s", "S", 2.75, 3.5, 1, 51),
  key("d", "D", 3.75, 3.5, 1, 50),
  key("f", "F", 4.75, 3.5, 1, 49),
  key("g", "G", 5.75, 3.5, 1, 48),
  key("h", "H", 6.75, 3.5, 1, 47),
  key("j", "J", 7.75, 3.5, 1, 46),
  key("k", "K", 8.75, 3.5, 1, 45),
  key("l", "L", 9.75, 3.5, 1, 44),
  key("semi", ";", 10.75, 3.5, 1, 43, { shiftLabel: ":" }),
  key("quote", "'", 11.75, 3.5, 1, 42, { shiftLabel: '"' }),
  key("enter", "Enter", 12.75, 3.5, 2.25, 41, { kind: "accent" }),

  // Row 4: Shift Row (y = 4.50u, LED 54..65) + Right 3x2 Top Row (x = 15.25..18.25u, LED 74, 76, 75)
  key("lshift", "Shift", 0, 4.5, 2.25, 54, { kind: "mod" }),
  key("z", "Z", 2.25, 4.5, 1, 55),
  key("x", "X", 3.25, 4.5, 1, 56),
  key("c", "C", 4.25, 4.5, 1, 57),
  key("v", "V", 5.25, 4.5, 1, 58),
  key("b", "B", 6.25, 4.5, 1, 59),
  key("n", "N", 7.25, 4.5, 1, 60),
  key("m", "M", 8.25, 4.5, 1, 61),
  key("comma", ",", 9.25, 4.5, 1, 62, { shiftLabel: "<" }),
  key("dot", ".", 10.25, 4.5, 1, 63, { shiftLabel: ">" }),
  key("slash", "/", 11.25, 4.5, 1, 64, { shiftLabel: "?" }),
  key("rshift", "Shift", 12.25, 4.5, 2.75, 65, { kind: "mod" }),

  key("cust_l", "Del", 15.25, 4.5, 1, 74, { subLabel: "自定1", kind: "custom" }),
  key("up", "↑", 16.25, 4.5, 1, 76, { kind: "arrow" }),
  key("cust_r", "Fn2", 17.25, 4.5, 1, 75, { subLabel: "自定2", kind: "custom" }),

  // Row 5: Bottom Row (y = 5.50u, 3x1.25u + 6.25u Space + 4x1.25u) + Right 3x2 Bottom Row (LED 77, 78, 79)
  key("lctrl", "Ctrl", 0, 5.5, 1.25, 73, { kind: "mod" }),
  key("lwin", "Win", 1.25, 5.5, 1.25, 72, { kind: "mod" }),
  key("lalt", "Alt", 2.5, 5.5, 1.25, 71, { kind: "mod" }),
  key("space", "", 3.75, 5.5, 6.25, 70, { kind: "alpha" }),
  key("ralt", "Alt", 10.0, 5.5, 1.25, 68, { kind: "mod" }),
  key("fn", "Fn", 11.25, 5.5, 1.25, 69, { subLabel: "电源", kind: "mod" }),
  key("rctrl", "Ctrl", 12.5, 5.5, 1.25, 66, { kind: "mod" }),
  key("ptt", "语音", 13.75, 5.5, 1.25, 67, { subLabel: "PTT", kind: "accent" }),

  key("left", "←", 15.25, 5.5, 1, 77, { kind: "arrow" }),
  key("down", "↓", 16.25, 5.5, 1, 78, { kind: "arrow" }),
  key("right", "→", 17.25, 5.5, 1, 79, { kind: "arrow" }),
];

/**
 * 12 颗 WS2812 围成 360° 完整环形灯带（每颗占 30°）：
 * - 95 (0°..30°，北偏东) 与 84 (330°..360°，北偏西) 位于键盘北侧，跟随键盘灯效
 * - 94..85 顺时针环绕东、南、西共 300°，构成 10 段环形电量条（94=10% -> 85=100%）
 */
const MODDED_RING_SEGMENTS: PlateRingSegmentDef[] = [
  { id: "ring_95", ledIndex: 95, startDeg: 0, endDeg: 30, role: "north" },
  ...Array.from({ length: 10 }, (_, idx) => {
    const ledIndex = 94 - idx;
    const startDeg = 30 + idx * 30;
    return {
      id: `ring_${ledIndex}`,
      ledIndex,
      startDeg,
      endDeg: startDeg + 30,
      role: "battery" as const,
      batteryStepPct: (idx + 1) * 10,
    };
  }),
  { id: "ring_84", ledIndex: 84, startDeg: 330, endDeg: 360, role: "north" },
];

export const MODDED_V1_PLATE_LAYOUT: KeyboardPlateLayout = {
  id: "lx-modded-v1-plate",
  name: "蓝星键盘魔改版定位板（80 键 + 360° 灯环旋钮舱）",
  isPlaceholder: false,
  widthU: 18.25,
  heightU: 6.5,
  keys: MODDED_V1_KEYS,
  knobRing: {
    cx: 16.68,
    cy: 1.72,
    cutoutRadiusU: 1.63,
    ringOuterRadiusU: 1.55,
    ringInnerRadiusU: 1.24,
    knobOuterRadiusU: 1.13,
    knobScreenRadiusU: 0.86,
    segments: MODDED_RING_SEGMENTS,
  },
  statusPill: {
    x: 15.25,
    y: 3.68,
    w: 2.05,
    h: 0.42,
    leds: [
      { id: "led_caps", label: "CAPS", slot: 0, ledIndex: 80 },
      { id: "led_num", label: "NUM", slot: 1, ledIndex: 81 },
      { id: "led_mode", label: "LINK", slot: 2, ledIndex: 82 },
    ],
  },
  flexCuts: [
    // F 区与数字行之间的横向定位板开槽（还原 CAD 图）
    { x: 1.1, y: 1.18, w: 2.1, h: 0.08 },
    { x: 3.7, y: 1.18, w: 2.1, h: 0.08 },
    { x: 6.6, y: 1.18, w: 1.5, h: 0.08 },
    { x: 9.0, y: 1.18, w: 2.1, h: 0.08 },
    { x: 11.8, y: 1.18, w: 2.1, h: 0.08 },
    // 主键区与右侧 3×2 区的竖向隔离开槽
    { x: 15.085, y: 4.58, w: 0.08, h: 1.84 },
  ],
};

export const ACTIVE_KEYBOARD_PLATE_LAYOUT: KeyboardPlateLayout = MODDED_V1_PLATE_LAYOUT;
