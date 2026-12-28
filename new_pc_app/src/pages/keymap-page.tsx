import React, { useCallback, useEffect, useMemo, useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  EmptyState,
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
  Download,
  Hand,
  Keyboard,
  Layers,
  RefreshCw,
  RotateCcw,
  Save,
  SlidersHorizontal,
  Sparkles,
  Upload,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { ACTIVE_KEYBOARD_PLATE_LAYOUT, type PlateKeyDef } from "@/lib/keyboard-layout";
import {
  KEYCODE_CATALOG,
  QMK_KC_NO,
  QMK_KC_TRNS,
  QUICK_COMBO_PRESETS,
  domEventToQmkKeycode,
  formatQmkLong,
  formatQmkShort,
  ledIndexToViaRC,
  makeQmkCombo,
  splitQmkCombo,
} from "@/lib/qmk-keycodes";
import { customKeysQueryKey, customKeysQueryOptions } from "@/lib/queries";
import {
  CUSTOM_KEY_ACTION_OPTIONS,
  TOUCH_BAR_MODE_OPTIONS,
  exportConfigJson,
  importConfigJson,
  readV3Keymap,
  readV3Macros,
  readV3TouchBarCfg,
  resetV3Keymap,
  saveCustomKeys,
  saveV3TouchBarCfg,
  setV3KeymapKey,
  setV3MacroText,
  type CustomKeysState,
  type V3KeymapSnapshot,
} from "@/lib/tauri";

type EditorTab = "keymap" | "macros" | "touch";
type PickerCategory = "basic" | "nav" | "mod" | "media" | "layer" | "macro";

const LAYER_OPTIONS: ReadonlyArray<SegmentedOption<string>> = [
  { value: "0", label: "Layer 0 · 默认层" },
  { value: "1", label: "Layer 1 · Fn 层" },
  { value: "2", label: "Layer 2 · MO(2)" },
  { value: "3", label: "Layer 3 · MO(3)" },
];

const WORKBENCH_TABS: ReadonlyArray<SegmentedOption<EditorTab>> = [
  { value: "keymap", label: "单键可视化改键" },
  { value: "macros", label: "16 组文本宏 (M0~M15)" },
  { value: "touch", label: "触摸条横滑 & 自定义双键" },
];

const PICKER_CATEGORIES: ReadonlyArray<SegmentedOption<PickerCategory>> = [
  { value: "basic", label: "字母/数字" },
  { value: "nav", label: "功能/方向" },
  { value: "mod", label: "修饰键" },
  { value: "media", label: "多媒体" },
  { value: "layer", label: "切层/触摸条" },
  { value: "macro", label: "文本宏" },
];

const UNIT_PX = 48;
const KEY_GAP = 4;

export function KeymapPage() {
  const { toast } = useToast();
  const queryClient = useQueryClient();
  const { desktopReady, resolvedTarget, usbConfigPort, overview, capabilities } =
    useDeviceConnection();

  const v3Ready = Boolean(desktopReady && resolvedTarget && overview?.v3Supported);
  const keymapReady = Boolean(v3Ready && capabilities.keymapV3);
  const usbReady = Boolean(desktopReady && usbConfigPort);

  const [activeLayer, setActiveLayer] = useState<number>(0);
  const [activeTab, setActiveTab] = useState<EditorTab>("keymap");
  const [pickerCategory, setPickerCategory] = useState<PickerCategory>("basic");
  const [selectedKey, setSelectedKey] = useState<PlateKeyDef>(ACTIVE_KEYBOARD_PLATE_LAYOUT.keys[0]);
  const [recordingKey, setRecordingKey] = useState(false);
  const [comboMods, setComboMods] = useState<number>(0);
  const [confirmReset, setConfirmReset] = useState(false);

  // Macro editor local state
  const [selectedMacroId, setSelectedMacroId] = useState<number>(0);
  const [macroTextDraft, setMacroTextDraft] = useState<string>("");

  // Touch bar local state
  const [tbMode, setTbMode] = useState<number>(1);
  const [tbInvert, setTbInvert] = useState<boolean>(false);
  const [tbLedOverlay, setTbLedOverlay] = useState<boolean>(true);
  const [tbSens, setTbSens] = useState<number>(3);

  // Dual custom keys local state
  const [customDraft, setCustomDraft] = useState<CustomKeysState>({
    leftAction: 0x4c,
    rightAction: 0x00,
  });

  const targetKey = `${resolvedTarget?.transport ?? "none"}:${resolvedTarget?.id ?? "none"}`;

  const keymapQuery = useQuery({
    queryKey: ["v3-keymap", targetKey],
    queryFn: () => readV3Keymap(resolvedTarget),
    enabled: keymapReady,
    refetchOnWindowFocus: false,
  });

  const macrosQuery = useQuery({
    queryKey: ["v3-macros", targetKey],
    queryFn: () => readV3Macros(resolvedTarget),
    enabled: keymapReady,
    refetchOnWindowFocus: false,
  });

  const touchBarQuery = useQuery({
    queryKey: ["v3-touch-bar", targetKey],
    queryFn: () => readV3TouchBarCfg(resolvedTarget),
    enabled: v3Ready,
    refetchOnWindowFocus: false,
  });

  const customKeysQuery = useQuery(
    customKeysQueryOptions(usbConfigPort, Boolean(usbReady && capabilities.customKeys))
  );

  useEffect(() => {
    if (macrosQuery.data) {
      setMacroTextDraft(macrosQuery.data.macros[selectedMacroId] ?? "");
    }
  }, [macrosQuery.data, selectedMacroId]);

  useEffect(() => {
    if (touchBarQuery.data) {
      setTbMode(touchBarQuery.data.mode);
      setTbInvert(touchBarQuery.data.invertDir);
      setTbLedOverlay(touchBarQuery.data.ledOverlay);
      setTbSens(touchBarQuery.data.sensitivity);
    }
  }, [touchBarQuery.data]);

  useEffect(() => {
    if (customKeysQuery.data) {
      setCustomDraft(customKeysQuery.data);
    }
  }, [customKeysQuery.data]);

  const selectedRC = useMemo(() => ledIndexToViaRC(selectedKey.ledIndex), [selectedKey.ledIndex]);

  const getKeycodeAt = useCallback(
    (layer: number, ledIndex: number): number => {
      const rc = ledIndexToViaRC(ledIndex);
      if (!rc || !keymapQuery.data) return layer === 0 ? QMK_KC_NO : QMK_KC_TRNS;
      const arr = keymapQuery.data.layers[layer];
      if (!arr) return layer === 0 ? QMK_KC_NO : QMK_KC_TRNS;
      return arr[rc[0] * 16 + rc[1]] ?? QMK_KC_NO;
    },
    [keymapQuery.data]
  );

  const selectedKeycode = useMemo(
    () => getKeycodeAt(activeLayer, selectedKey.ledIndex),
    [activeLayer, getKeycodeAt, selectedKey.ledIndex]
  );

  useEffect(() => {
    const combo = splitQmkCombo(selectedKeycode);
    setComboMods(combo ? combo.modMask : 0);
  }, [selectedKeycode]);

  const setKeyMutation = useMutation({
    mutationFn: (params: { layer: number; row: number; col: number; keycode: number }) =>
      setV3KeymapKey({ target: resolvedTarget, ...params }),
    onSuccess: (savedKc, vars) => {
      queryClient.setQueryData<V3KeymapSnapshot | undefined>(["v3-keymap", targetKey], (prev) => {
        if (!prev) return prev;
        const layers = prev.layers.map((arr, idx) => {
          if (idx !== vars.layer) return arr;
          const copy = arr.slice();
          copy[vars.row * 16 + vars.col] = savedKc;
          return copy;
        });
        return { ...prev, customized: true, layers };
      });
      toast({
        title: `已写入 Layer ${vars.layer} · ${selectedKey.label || selectedKey.id}`,
        description: `当前映射：${formatQmkLong(savedKc)} (0x${savedKc.toString(16).toUpperCase().padStart(4, "0")})，已持久化至键盘 NVS`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "修改键位失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const applyKeycodeToSelected = useCallback(
    (rawCode: number, applyMods = false) => {
      if (!selectedRC) return;
      if (!keymapReady) {
        toast({
          title: "未连接支持原生改键的新版固件",
          description: "请先连接已烧录最新固件的键盘（支持 USB CDC 与蓝牙 BLE v3）。",
          variant: "warning",
        });
        return;
      }
      const finalCode =
        applyMods && rawCode >= 0x04 && rawCode <= 0x73
          ? makeQmkCombo(comboMods, rawCode)
          : rawCode;
      setKeyMutation.mutate({
        layer: activeLayer,
        row: selectedRC[0],
        col: selectedRC[1],
        keycode: finalCode,
      });
    },
    [activeLayer, comboMods, keymapReady, selectedRC, setKeyMutation, toast]
  );

  // Live keyboard key capture
  useEffect(() => {
    if (!recordingKey) return;
    const onKeyDown = (e: KeyboardEvent) => {
      e.preventDefault();
      e.stopPropagation();
      if (e.key === "Control" || e.key === "Shift" || e.key === "Alt" || e.key === "Meta") {
        return;
      }
      const qmk = domEventToQmkKeycode(e);
      setRecordingKey(false);
      if (qmk === null) {
        toast({
          title: `未识别按键 ${e.code}`,
          description: "请在下方分类键码面板手动点选。",
          variant: "warning",
        });
        return;
      }
      applyKeycodeToSelected(qmk, false);
    };
    window.addEventListener("keydown", onKeyDown, true);
    return () => window.removeEventListener("keydown", onKeyDown, true);
  }, [applyKeycodeToSelected, recordingKey, toast]);

  const saveMacroMutation = useMutation({
    mutationFn: () =>
      setV3MacroText({
        target: resolvedTarget,
        macroId: selectedMacroId,
        text: macroTextDraft,
      }),
    onSuccess: (updated) => {
      queryClient.setQueryData(["v3-macros", targetKey], updated);
      toast({
        title: `文本宏 M${selectedMacroId} 已保存至键盘 NVS`,
        description: `总容量已用 ${updated.usedBytes} / ${updated.capacityBytes} 字节`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存文本宏失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const resetKeymapMutation = useMutation({
    mutationFn: () => resetV3Keymap({ target: resolvedTarget, resetMacros: true }),
    onSuccess: () => {
      setConfirmReset(false);
      void keymapQuery.refetch();
      void macrosQuery.refetch();
      toast({
        title: "已恢复出厂默认键位与文本宏",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "恢复默认键位失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const saveTouchBarMutation = useMutation({
    mutationFn: () =>
      saveV3TouchBarCfg({
        target: resolvedTarget,
        mode: tbMode,
        invertDir: tbInvert,
        ledOverlay: tbLedOverlay,
        sensitivity: tbSens,
      }),
    onSuccess: (updated) => {
      queryClient.setQueryData(["v3-touch-bar", targetKey], updated);
      const label =
        TOUCH_BAR_MODE_OPTIONS.find((m) => m.mode === updated.mode)?.shortLabel ?? "已保存";
      toast({
        title: `触摸条手势已更新：${label}`,
        description: `灵敏度 ${updated.sensitivity} 档 · 方向${updated.invertDir ? "已反转" : "默认 123→456"} · 键盘数字行已闪灯确认`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存触摸条配置失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const saveCustomKeysMutation = useMutation({
    mutationFn: () => saveCustomKeys({ port: usbConfigPort, desired: customDraft }),
    onSuccess: (verified) => {
      queryClient.setQueryData(customKeysQueryKey(usbConfigPort), verified);
      setCustomDraft(verified);
      toast({
        title: "方向簇自定义双键已保存并校验通过",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存自定义双键失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const exportMutation = useMutation({
    mutationFn: () => exportConfigJson(resolvedTarget),
    onSuccess: (res) => {
      if (!res) return;
      toast({
        title: "整机配置已导出为 JSON",
        description: `包含：${res.sections.join("、")} → ${res.path}`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "导出配置失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const importMutation = useMutation({
    mutationFn: () => importConfigJson(resolvedTarget),
    onSuccess: (res) => {
      if (!res) return;
      void keymapQuery.refetch();
      void macrosQuery.refetch();
      void touchBarQuery.refetch();
      if (usbReady) void customKeysQuery.refetch();
      toast({
        title: "配置 JSON 导入完成",
        description: `已恢复：${res.sections.join("、")}${res.warnings.length ? `（提示：${res.warnings[0]}）` : ""}`,
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "导入配置失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const customActionOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      CUSTOM_KEY_ACTION_OPTIONS.map((item) => ({
        value: String(item.code),
        label: item.label,
        description: item.detail,
      })),
    []
  );

  const visiblePickerKeys = useMemo(
    () => KEYCODE_CATALOG.filter((k) => k.category === pickerCategory),
    [pickerCategory]
  );

  const touchModeMeta =
    TOUCH_BAR_MODE_OPTIONS.find((m) => m.mode === tbMode) ?? TOUCH_BAR_MODE_OPTIONS[1];

  const plateW = ACTIVE_KEYBOARD_PLATE_LAYOUT.widthU * UNIT_PX;
  const plateH = ACTIVE_KEYBOARD_PLATE_LAYOUT.heightU * UNIT_PX;

  return (
    <div className="mx-auto flex w-full max-w-6xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="Native Visual Keymap · 4 Layers · 16 Macros · Touch Bar"
        title="原生可视化改键与按键中心"
        description="直接在上位机点选 1:1 物理配列改键（支持 USB CDC 与蓝牙 BLE 无线改键，与 VIA 实时共用底层键表），内置 16 组文本宏、组合快捷键录制及前额触摸条横滑配置。"
        actions={
          <div className="flex flex-wrap items-center gap-2">
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={!v3Ready || exportMutation.isPending}
              onClick={() => exportMutation.mutate()}
            >
              <Download className="mr-1.5 h-3.5 w-3.5" />
              导出 JSON
            </Button>
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={!v3Ready || importMutation.isPending}
              onClick={() => importMutation.mutate()}
            >
              <Upload className="mr-1.5 h-3.5 w-3.5" />
              导入 JSON
            </Button>
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={!keymapReady || keymapQuery.isFetching}
              onClick={() => {
                void keymapQuery.refetch();
                void macrosQuery.refetch();
                void touchBarQuery.refetch();
                if (usbReady) void customKeysQuery.refetch();
              }}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${keymapQuery.isFetching ? "animate-spin" : ""}`}
              />
              同步设备
            </Button>
          </div>
        }
      />

      {!keymapReady && (
        <Card>
          <EmptyState
            empty
            icon={<Keyboard className="h-8 w-8" />}
            emptyTitle={
              !resolvedTarget
                ? "未检测到已连接的蓝星键盘"
                : "当前键盘固件尚未支持 LX v3 原生改键协议 (0x5E)"
            }
            emptyDescription={
              !resolvedTarget
                ? "请通过 USB 数据线或已配对的蓝牙 BLE 连接键盘后，即可直接读取并修改 4 层 80 键与 16 组文本宏。"
                : "请前往「固件烧录」升级至最新编译的 Pure 或 Nova 主键盘固件，即可免网页浏览器直接在上位机可视化改键。"
            }
          />
        </Card>
      )}

      {/* 1:1 80 键全键盘交互画布 + 前额 6 格触摸条 */}
      <Card>
        <CardHeader className="pb-3">
          <div className="flex flex-wrap items-center justify-between gap-3">
            <div className="flex items-center gap-2">
              <Layers className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">
                蓝星 80 键 1:1 交互式配列（点击任意键位立即编辑）
              </CardTitle>
              {keymapQuery.data?.customized && <Badge variant="success">已自定义键表</Badge>}
            </div>

            <div className="flex flex-wrap items-center gap-2">
              <SegmentedControl
                size="sm"
                ariaLabel="切换键位层"
                value={String(activeLayer)}
                options={LAYER_OPTIONS}
                onValueChange={(v) => {
                  setRecordingKey(false);
                  setActiveLayer(Number(v));
                }}
              />
              {!confirmReset ? (
                <Button
                  type="button"
                  variant="ghost"
                  size="sm"
                  disabled={!keymapReady}
                  onClick={() => setConfirmReset(true)}
                >
                  <RotateCcw className="mr-1 h-3.5 w-3.5" />
                  重置键表
                </Button>
              ) : (
                <div className="flex items-center gap-1">
                  <Button
                    type="button"
                    variant="destructive"
                    size="sm"
                    disabled={resetKeymapMutation.isPending}
                    onClick={() => resetKeymapMutation.mutate()}
                  >
                    确认恢复默认
                  </Button>
                  <Button
                    type="button"
                    variant="ghost"
                    size="sm"
                    onClick={() => setConfirmReset(false)}
                  >
                    取消
                  </Button>
                </div>
              )}
            </div>
          </div>
          <CardDescription>
            Layer 0 为默认主键层，Layer 1 为按住 Fn 触发层，Layer 2 / 3 可通过任意键绑定{" "}
            <code>MO(2)</code> / <code>MO(3)</code> 瞬时切层；透传键 <code>▽</code>{" "}
            自动继承下层按键。
          </CardDescription>
        </CardHeader>

        <CardContent className="space-y-4">
          <div className="overflow-x-auto rounded-2xl border border-border/80 bg-slate-950/90 p-4 shadow-inner">
            <div
              className="relative mx-auto select-none"
              style={{ width: `${plateW}px`, height: `${plateH}px` }}
            >
              {/* 右上旋钮定位装饰 */}
              <div
                className="pointer-events-none absolute flex flex-col items-center justify-center rounded-full border-2 border-sky-500/35 bg-slate-900/80 text-center"
                style={{
                  left: `${(ACTIVE_KEYBOARD_PLATE_LAYOUT.knobRing.cx - 1.48) * UNIT_PX}px`,
                  top: `${(ACTIVE_KEYBOARD_PLATE_LAYOUT.knobRing.cy - 1.48) * UNIT_PX}px`,
                  width: `${2.96 * UNIT_PX}px`,
                  height: `${2.96 * UNIT_PX}px`,
                }}
              >
                <span className="font-mono text-[10px] font-semibold text-sky-400">FOC KNOB</span>
                <span className="mt-0.5 text-[10px] text-slate-400">独立旋钮页配置</span>
              </div>

              {ACTIVE_KEYBOARD_PLATE_LAYOUT.keys.map((k) => {
                const isSelected = k.id === selectedKey.id;
                const kc = getKeycodeAt(activeLayer, k.ledIndex);
                const mappedShort = keymapQuery.data
                  ? formatQmkShort(kc)
                  : k.label || (k.id === "space" ? "Space" : k.id);
                const isTrns = keymapQuery.data && kc === QMK_KC_TRNS;
                const isDisabled = keymapQuery.data && kc === QMK_KC_NO;
                const isSpecial =
                  keymapQuery.data &&
                  (kc >= 0x0100 || (kc >= 0x00a8 && kc <= 0x00ae));

                return (
                  <button
                    key={k.id}
                    type="button"
                    onClick={() => {
                      setSelectedKey(k);
                      setRecordingKey(false);
                      if (activeTab === "touch") setActiveTab("keymap");
                    }}
                    style={{
                      left: `${k.x * UNIT_PX + KEY_GAP / 2}px`,
                      top: `${k.y * UNIT_PX + KEY_GAP / 2}px`,
                      width: `${k.w * UNIT_PX - KEY_GAP}px`,
                      height: `${k.h * UNIT_PX - KEY_GAP}px`,
                    }}
                    className={`absolute flex flex-col items-center justify-center rounded-lg border px-1 transition-all ${
                      isSelected
                        ? "z-10 scale-[1.03] border-sky-400 bg-sky-500/25 text-white shadow-[0_0_16px_rgba(56,189,248,0.45)] ring-2 ring-sky-400/60"
                        : isSpecial
                          ? "border-violet-400/50 bg-violet-500/15 text-violet-100 hover:border-violet-300"
                          : isTrns
                            ? "border-slate-700/70 bg-slate-900/55 text-slate-500 hover:border-slate-500"
                            : isDisabled
                              ? "border-slate-800 bg-slate-950/70 text-slate-600 hover:border-slate-600"
                              : k.kind === "custom"
                                ? "border-amber-500/45 bg-amber-500/10 text-amber-100 hover:border-amber-400"
                                : "border-slate-700/80 bg-slate-800/85 text-slate-100 hover:border-sky-400/70 hover:bg-slate-800"
                    }`}
                    title={`${k.label || k.id} → ${keymapQuery.data ? formatQmkLong(kc) : "未读取"}`}
                  >
                    <span className="max-w-full truncate font-mono text-[11px] font-bold leading-tight">
                      {mappedShort}
                    </span>
                    <span className="mt-0.5 max-w-full truncate text-[9px] leading-none text-slate-400">
                      {k.id === "space" ? "Space" : k.subLabel ?? k.label}
                    </span>
                  </button>
                );
              })}
            </div>

            {/* 空格键正下方前额金属电容触摸条（123 ↔ 456） */}
            <div className="mt-3 flex justify-center">
              <button
                type="button"
                onClick={() => setActiveTab("touch")}
                className={`flex items-center gap-2 rounded-full border px-4 py-1.5 text-xs transition ${
                  activeTab === "touch"
                    ? "border-cyan-400 bg-cyan-500/20 text-cyan-100 shadow-[0_0_14px_rgba(34,211,238,0.35)]"
                    : "border-slate-700 bg-slate-900/85 text-slate-300 hover:border-cyan-400/60"
                }`}
              >
                <Hand className="h-3.5 w-3.5 text-cyan-400" />
                <span className="font-semibold">前额 6 格触摸条</span>
                <div className="flex items-center gap-1">
                  {[1, 2, 3].map((n) => (
                    <span
                      key={n}
                      className="flex h-4 w-5 items-center justify-center rounded bg-slate-800 font-mono text-[10px] text-cyan-300"
                    >
                      {n}
                    </span>
                  ))}
                  <span className="px-0.5 text-[10px] text-cyan-400">↔</span>
                  {[4, 5, 6].map((n) => (
                    <span
                      key={n}
                      className="flex h-4 w-5 items-center justify-center rounded bg-slate-800 font-mono text-[10px] text-cyan-300"
                    >
                      {n}
                    </span>
                  ))}
                </div>
                <Badge variant="secondary" className="text-[10px]">
                  {touchModeMeta.shortLabel}
                </Badge>
              </button>
            </div>
          </div>

          {/* 底部三大功能工作区切换 */}
          <SegmentedControl
            fullWidth
            size="sm"
            ariaLabel="切换改键工作区"
            value={activeTab}
            options={WORKBENCH_TABS}
            onValueChange={(v) => {
              setRecordingKey(false);
              setActiveTab(v);
            }}
          />

          {/* ==================== Tab 1: 单键可视化改键 ==================== */}
          {activeTab === "keymap" && (
            <div className="space-y-4 rounded-2xl border border-border/80 bg-muted/20 p-4">
              {/* 当前选中按键摘要 + 组合键修饰器 + 一键录制 */}
              <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-primary/30 bg-primary/5 p-3.5">
                <div className="space-y-1">
                  <div className="flex flex-wrap items-center gap-2">
                    <Badge variant="default" className="font-mono">
                      Layer {activeLayer}
                    </Badge>
                    <span className="text-sm font-bold text-foreground">
                      物理键位：{selectedKey.label || (selectedKey.id === "space" ? "Space" : selectedKey.id)}
                    </span>
                    {selectedRC && (
                      <span className="font-mono text-xs text-muted-foreground">
                        矩阵 (R{selectedRC[0]}, C{selectedRC[1]}) · LED #{selectedKey.ledIndex}
                      </span>
                    )}
                  </div>
                  <div className="text-xs text-muted-foreground">
                    当前映射：
                    <strong className="ml-1 font-mono text-foreground">
                      {keymapQuery.data ? formatQmkLong(selectedKeycode) : "等待读取"}
                    </strong>
                    {keymapQuery.data && (
                      <span className="ml-2 font-mono text-[11px]">
                        (0x{selectedKeycode.toString(16).toUpperCase().padStart(4, "0")})
                      </span>
                    )}
                  </div>
                </div>

                <div className="flex flex-wrap items-center gap-2">
                  {/* 叠加修饰键开关（用于快速拼装 Ctrl/Shift/Alt/Win + 单键） */}
                  <div className="flex items-center gap-1 rounded-lg border border-border/70 bg-background/80 p-1">
                    <span className="px-1.5 text-[11px] text-muted-foreground">叠加修饰：</span>
                    {(
                      [
                        { bit: 0x01, label: "Ctrl" },
                        { bit: 0x02, label: "Shift" },
                        { bit: 0x04, label: "Alt" },
                        { bit: 0x08, label: "Win" },
                      ] as const
                    ).map((m) => {
                      const on = (comboMods & m.bit) !== 0;
                      return (
                        <Button
                          key={m.label}
                          type="button"
                          size="sm"
                          variant={on ? "default" : "ghost"}
                          className="h-7 px-2 text-xs"
                          onClick={() =>
                            setComboMods((prev) => (on ? prev & ~m.bit : prev | m.bit))
                          }
                        >
                          {m.label}
                        </Button>
                      );
                    })}
                  </div>

                  <Button
                    type="button"
                    size="sm"
                    variant={recordingKey ? "destructive" : "default"}
                    disabled={!keymapReady || setKeyMutation.isPending}
                    onClick={() => setRecordingKey((v) => !v)}
                  >
                    {recordingKey ? "请直接按下目标组合键… (点击取消)" : "🎯 实时按键录制"}
                  </Button>
                </div>
              </div>

              {/* 常用一键组合键速选 */}
              <div className="flex flex-wrap items-center gap-1.5">
                <span className="mr-1 inline-flex items-center gap-1 text-xs font-medium text-muted-foreground">
                  <Sparkles className="h-3.5 w-3.5 text-primary" />
                  一键常用快捷键：
                </span>
                {QUICK_COMBO_PRESETS.map((p) => (
                  <Button
                    key={p.label}
                    type="button"
                    size="sm"
                    variant={selectedKeycode === p.code ? "default" : "outline"}
                    disabled={!keymapReady || setKeyMutation.isPending}
                    onClick={() => applyKeycodeToSelected(p.code, false)}
                  >
                    {p.label}
                  </Button>
                ))}
              </div>

              {/* 分类键码托盘 */}
              <div className="space-y-3">
                <SegmentedControl
                  size="sm"
                  ariaLabel="选择键码分类"
                  value={pickerCategory}
                  options={PICKER_CATEGORIES}
                  onValueChange={setPickerCategory}
                />

                <div className="grid grid-cols-4 gap-1.5 sm:grid-cols-6 md:grid-cols-9 lg:grid-cols-10">
                  {visiblePickerKeys.map((item) => {
                    const effectiveCode =
                      item.code >= 0x04 && item.code <= 0x73 && comboMods
                        ? makeQmkCombo(comboMods, item.code)
                        : item.code;
                    const active = selectedKeycode === effectiveCode;
                    return (
                      <button
                        key={item.code}
                        type="button"
                        disabled={!keymapReady || setKeyMutation.isPending}
                        onClick={() => applyKeycodeToSelected(item.code, true)}
                        title={`${item.label} (0x${item.code.toString(16).toUpperCase().padStart(4, "0")})`}
                        className={`flex h-11 flex-col items-center justify-center rounded-lg border px-1 text-center transition disabled:opacity-50 ${
                          active
                            ? "border-primary bg-primary text-primary-foreground shadow-sm"
                            : "border-border/80 bg-background/80 text-foreground hover:border-primary/60 hover:bg-primary/10"
                        }`}
                      >
                        <span className="truncate font-mono text-xs font-bold">{item.short}</span>
                        <span className="truncate text-[9px] opacity-75">
                          {item.label.slice(0, 6)}
                        </span>
                      </button>
                    );
                  })}
                </div>
              </div>
            </div>
          )}

          {/* ==================== Tab 2: 16 组文本宏编辑器 ==================== */}
          {activeTab === "macros" && (
            <div className="grid grid-cols-1 gap-4 rounded-2xl border border-border/80 bg-muted/20 p-4 lg:grid-cols-12">
              <div className="space-y-2 lg:col-span-5">
                <div className="flex items-center justify-between text-xs">
                  <span className="font-semibold">选择宏槽位（共 16 组，键盘与旋钮共用）</span>
                  <Badge variant="outline" className="font-mono">
                    {macrosQuery.data?.usedBytes ?? 0} / {macrosQuery.data?.capacityBytes ?? 512} B
                  </Badge>
                </div>
                <div className="grid grid-cols-4 gap-1.5">
                  {Array.from({ length: 16 }, (_, idx) => {
                    const txt = macrosQuery.data?.macros[idx] ?? "";
                    const active = selectedMacroId === idx;
                    return (
                      <button
                        key={idx}
                        type="button"
                        onClick={() => {
                          setSelectedMacroId(idx);
                          setMacroTextDraft(txt);
                        }}
                        className={`flex flex-col items-start rounded-lg border p-2 text-left transition ${
                          active
                            ? "border-primary bg-primary/15 shadow-sm"
                            : "border-border/75 bg-background/70 hover:border-primary/50"
                        }`}
                      >
                        <span className="font-mono text-xs font-bold text-primary">M{idx}</span>
                        <span className="mt-0.5 w-full truncate font-mono text-[10px] text-muted-foreground">
                          {txt || "(空)"}
                        </span>
                      </button>
                    );
                  })}
                </div>
              </div>

              <div className="space-y-3 rounded-xl border border-border/75 bg-background/75 p-4 lg:col-span-7">
                <div className="flex items-center justify-between">
                  <div className="text-sm font-bold">编辑文本宏 M{selectedMacroId}</div>
                  <Button
                    type="button"
                    size="sm"
                    variant="secondary"
                    disabled={!keymapReady || setKeyMutation.isPending}
                    onClick={() => {
                      applyKeycodeToSelected(0x7700 + selectedMacroId, false);
                      setActiveTab("keymap");
                    }}
                  >
                    绑定 M{selectedMacroId} 到当前键（{selectedKey.label || selectedKey.id}）
                  </Button>
                </div>
                <FormField
                  label="宏文本内容（ASCII 可见字符，最长 128 字符，全 16 槽共享 512 字节）"
                  hint="触发后由键盘按当前文本输出通道自动键入；同时可在「智能旋钮」→ 硬件联动中绑定执行同一条宏。"
                >
                  <Input
                    maxLength={128}
                    value={macroTextDraft}
                    onChange={(e) =>
                      setMacroTextDraft(e.target.value.replace(/[^\x20-\x7E]/g, ""))
                    }
                    placeholder="例如：git status 或常用邮箱/代码片段"
                  />
                </FormField>
                <div className="flex items-center justify-end gap-2">
                  <Button
                    type="button"
                    variant="ghost"
                    size="sm"
                    onClick={() => setMacroTextDraft("")}
                  >
                    清空此槽
                  </Button>
                  <Button
                    type="button"
                    size="sm"
                    disabled={!keymapReady || saveMacroMutation.isPending}
                    onClick={() => saveMacroMutation.mutate()}
                  >
                    <Save className="mr-1.5 h-3.5 w-3.5" />
                    {saveMacroMutation.isPending ? "写入 NVS…" : `保存宏 M${selectedMacroId}`}
                  </Button>
                </div>
              </div>
            </div>
          )}

          {/* ==================== Tab 3: 触摸条横滑 & 自定义双键 ==================== */}
          {activeTab === "touch" && (
            <div className="grid grid-cols-1 gap-4 lg:grid-cols-12">
              {/* 前额金属电容触摸条横滑手势配置 */}
              <div className="space-y-4 rounded-2xl border border-primary/30 bg-primary/[0.04] p-4 lg:col-span-7">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <Hand className="h-4 w-4 text-primary" />
                    <span className="text-sm font-bold">
                      前额金属触摸条 · 左右横滑手势 (123 ↔ 456)
                    </span>
                  </div>
                  <Badge variant={touchBarQuery.data?.hwSupported ? "success" : "outline"}>
                    {touchBarQuery.data?.hwSupported ? "V1 硬件在线" : "V1 魔改硬件专属"}
                  </Badge>
                </div>

                <div className="grid grid-cols-2 gap-2">
                  {TOUCH_BAR_MODE_OPTIONS.map((opt) => {
                    const active = tbMode === opt.mode;
                    return (
                      <button
                        key={opt.mode}
                        type="button"
                        onClick={() => setTbMode(opt.mode)}
                        className={`flex flex-col items-start rounded-xl border p-3 text-left transition ${
                          active
                            ? "border-primary bg-primary/15 shadow-sm"
                            : "border-border/80 bg-background/80 hover:border-primary/50"
                        }`}
                      >
                        <div className="text-xs font-bold text-foreground">{opt.label}</div>
                        <div className="mt-1 text-[11px] leading-relaxed text-muted-foreground">
                          {opt.description}
                        </div>
                      </button>
                    );
                  })}
                </div>

                <div className="space-y-3 rounded-xl border border-border/75 bg-background/80 p-3.5">
                  <div className="space-y-1">
                    <div className="flex items-center justify-between text-xs">
                      <span className="font-semibold">横滑灵敏度 / 步进倍率（1..5）</span>
                      <span className="font-mono font-bold text-primary">档位 {tbSens}</span>
                    </div>
                    <input
                      type="range"
                      min={1}
                      max={5}
                      step={1}
                      value={tbSens}
                      onChange={(e) => setTbSens(Number(e.target.value))}
                      className="h-1.5 w-full cursor-pointer accent-primary"
                    />
                  </div>

                  <div className="flex items-center justify-between gap-2 border-t border-border/60 pt-2.5 text-xs">
                    <div>
                      <div className="font-semibold">反转横滑方向</div>
                      <div className="text-[11px] text-muted-foreground">
                        默认从左向右（123 → 456）为正向 +1（右移 / 音量+ / 增亮）
                      </div>
                    </div>
                    <Switch checked={tbInvert} onCheckedChange={setTbInvert} />
                  </div>

                  <div className="flex items-center justify-between gap-2 border-t border-border/60 pt-2.5 text-xs">
                    <div>
                      <div className="font-semibold">数字行 1~6 键背光联动反馈</div>
                      <div className="text-[11px] text-muted-foreground">
                        手指触碰格 1..6 时同步在对应数字键亮起指示光，切换模式时闪亮主题色
                      </div>
                    </div>
                    <Switch checked={tbLedOverlay} onCheckedChange={setTbLedOverlay} />
                  </div>
                </div>

                <div className="flex flex-wrap items-center justify-between gap-2 text-xs text-muted-foreground">
                  <span>
                    快捷切换：可在右侧自定义双键、改键页绑定「触条+」或智能旋钮中一键循环切换模式。
                  </span>
                  <Button
                    type="button"
                    size="sm"
                    disabled={!v3Ready || saveTouchBarMutation.isPending}
                    onClick={() => saveTouchBarMutation.mutate()}
                  >
                    <Save className="mr-1.5 h-3.5 w-3.5" />
                    {saveTouchBarMutation.isPending ? "保存中…" : "保存触摸条设置"}
                  </Button>
                </div>
              </div>

              {/* 方向簇自定义双键快捷配置 */}
              <div className="space-y-4 rounded-2xl border border-border/80 bg-muted/20 p-4 lg:col-span-5">
                <div className="flex items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <SlidersHorizontal className="h-4 w-4 text-primary" />
                    <span className="text-sm font-bold">方向簇上方自定义双键</span>
                  </div>
                  <Badge variant="outline">{usbReady ? `USB · ${usbConfigPort}` : "需 USB"}</Badge>
                </div>
                <p className="text-xs leading-relaxed text-muted-foreground">
                  可将左/右自定义键设为「切换触摸条横滑模式」，随时一键在水平滚轮 / 音量 /
                  背光亮度之间切换（若在改键画布里给这两键单独映射了其他键码或宏，改键优先）。
                </p>

                <FormField label="左自定义键（↑ 左侧）">
                  <SelectMenu
                    fullWidth
                    searchable={false}
                    ariaLabel="左自定义键"
                    value={String(customDraft.leftAction)}
                    options={customActionOptions}
                    disabled={!usbReady || saveCustomKeysMutation.isPending}
                    onValueChange={(v) =>
                      setCustomDraft((prev) => ({ ...prev, leftAction: Number(v) }))
                    }
                  />
                </FormField>

                <FormField label="右自定义键（↑ 右侧）">
                  <SelectMenu
                    fullWidth
                    searchable={false}
                    ariaLabel="右自定义键"
                    value={String(customDraft.rightAction)}
                    options={customActionOptions}
                    disabled={!usbReady || saveCustomKeysMutation.isPending}
                    onValueChange={(v) =>
                      setCustomDraft((prev) => ({ ...prev, rightAction: Number(v) }))
                    }
                  />
                </FormField>

                <div className="flex justify-end pt-1">
                  <Button
                    type="button"
                    size="sm"
                    disabled={!usbReady || saveCustomKeysMutation.isPending}
                    onClick={() => saveCustomKeysMutation.mutate()}
                  >
                    <Save className="mr-1.5 h-3.5 w-3.5" />
                    {saveCustomKeysMutation.isPending ? "保存中…" : "保存自定义双键"}
                  </Button>
                </div>
              </div>
            </div>
          )}
        </CardContent>
      </Card>
    </div>
  );
}
