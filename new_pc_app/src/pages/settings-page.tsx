import React, { useEffect, useMemo, useState } from "react";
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
  SelectMenu,
  useToast,
  type SelectMenuOption,
} from "@nayaccr/ui";
import {
  Keyboard,
  Moon,
  Power,
  RefreshCw,
  RotateCcw,
  Save,
  Zap,
} from "lucide-react";
import { BatteryPaletteCard } from "@/components/settings/battery-palette-card";
import { useDeviceConnection } from "@/components/providers/device-provider";
import {
  batteryPaletteQueryKey,
  customKeysQueryKey,
  customKeysQueryOptions,
  powerSettingsQueryKey,
  powerSettingsQueryOptions,
} from "@/lib/queries";
import {
  CUSTOM_KEY_ACTION_OPTIONS,
  saveCustomKeys,
  savePowerSettings,
  type CustomKeysState,
  type PowerSettingsState,
} from "@/lib/tauri";

const LIGHTS_OFF_PRESETS: ReadonlyArray<{ label: string; seconds: number }> = [
  { label: "不熄灯", seconds: 0 },
  { label: "1 分钟", seconds: 60 },
  { label: "3 分钟", seconds: 180 },
  { label: "5 分钟", seconds: 300 },
  { label: "15 分钟", seconds: 900 },
];

const STANDBY_PRESETS: ReadonlyArray<{ label: string; seconds: number }> = [
  { label: "关闭伪关机", seconds: 0 },
  { label: "5 分钟", seconds: 300 },
  { label: "10 分钟", seconds: 600 },
  { label: "15 分钟", seconds: 900 },
  { label: "30 分钟", seconds: 1800 },
  { label: "1 小时", seconds: 3600 },
];

const SHUTDOWN_PRESETS: ReadonlyArray<{ label: string; seconds: number }> = [
  { label: "仅伪关机（不真关机）", seconds: 0 },
  { label: "30 分钟", seconds: 1800 },
  { label: "1 小时", seconds: 3600 },
  { label: "2 小时", seconds: 7200 },
  { label: "4 小时", seconds: 14400 },
];

function formatDurationLabel(seconds: number, zeroLabel = "已关闭"): string {
  if (seconds === 0) return zeroLabel;
  const h = Math.floor(seconds / 3600);
  const m = Math.floor((seconds % 3600) / 60);
  const s = seconds % 60;
  const parts: string[] = [];
  if (h > 0) parts.push(`${h} 小时`);
  if (m > 0) parts.push(`${m} 分`);
  if (s > 0) parts.push(`${s} 秒`);
  return parts.join(" ");
}

export function SettingsPage() {
  const { toast } = useToast();
  const queryClient = useQueryClient();
  const { desktopReady, resolvedTarget, usbConfigPort, overview, capabilities } =
    useDeviceConnection();

  const usbReady = Boolean(desktopReady && usbConfigPort);

  // 1. 自定义双键
  const keysEnabled = usbReady && capabilities.customKeys;
  const keysQuery = useQuery(customKeysQueryOptions(usbConfigPort, keysEnabled));

  const [keysDraft, setKeysDraft] = useState<CustomKeysState>({
    leftAction: 0x4b, // PageUp
    rightAction: 0x4e, // PageDown
  });

  useEffect(() => {
    if (keysQuery.data) {
      setKeysDraft(keysQuery.data);
    }
  }, [keysQuery.data]);

  const keysDirty =
    Boolean(keysQuery.data) &&
    (keysDraft.leftAction !== keysQuery.data!.leftAction ||
      keysDraft.rightAction !== keysQuery.data!.rightAction);

  const saveKeysMutation = useMutation({
    mutationFn: () =>
      saveCustomKeys({
        port: usbConfigPort,
        desired: keysDraft,
      }),
    onSuccess: (verified) => {
      queryClient.setQueryData(customKeysQueryKey(usbConfigPort), verified);
      setKeysDraft(verified);
      toast({
        title: "方向簇自定义双键已保存并校验通过",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存自定义键失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const actionSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      CUSTOM_KEY_ACTION_OPTIONS.map((item) => ({
        value: String(item.code),
        label: item.label,
        description: item.detail,
      })),
    []
  );

  // 2. 电源与节能策略
  const powerEnabled = usbReady && capabilities.powerPolicy;
  const powerQuery = useQuery(powerSettingsQueryOptions(usbConfigPort, powerEnabled));

  const [powerDraft, setPowerDraft] = useState<PowerSettingsState>({
    lightsOffSeconds: 180,
    standbySeconds: 600,
    shutdownSeconds: 1800,
    lowBatteryPercent: 20,
    standbySupported: true,
  });

  useEffect(() => {
    if (powerQuery.data) {
      setPowerDraft(powerQuery.data);
    }
  }, [powerQuery.data]);

  const standbySupported = powerQuery.data?.standbySupported ?? true;

  const powerDirty =
    Boolean(powerQuery.data) &&
    (powerDraft.lightsOffSeconds !== powerQuery.data!.lightsOffSeconds ||
      powerDraft.standbySeconds !== powerQuery.data!.standbySeconds ||
      powerDraft.shutdownSeconds !== powerQuery.data!.shutdownSeconds ||
      powerDraft.lowBatteryPercent !== powerQuery.data!.lowBatteryPercent);

  const powerValidationError = useMemo<string | undefined>(() => {
    if (powerDraft.lightsOffSeconds > 12 * 3600) {
      return "空闲自动熄灯时间不能超过 12 小时（43200 秒）。";
    }
    if (powerDraft.standbySeconds > 24 * 3600) {
      return "伪关机深度待机时间不能超过 24 小时（86400 秒）。";
    }
    if (powerDraft.shutdownSeconds > 24 * 3600) {
      return "空闲自动关机时间不能超过 24 小时（86400 秒）。";
    }
    if (!standbySupported && powerDraft.standbySeconds > 0) {
      return "当前键盘固件版本较旧，暂不支持伪关机深度待机，请前往「固件烧录」升级最新固件或将伪关机设为 0。";
    }
    if (
      powerDraft.lightsOffSeconds > 0 &&
      powerDraft.standbySeconds > 0 &&
      powerDraft.standbySeconds < powerDraft.lightsOffSeconds
    ) {
      return "伪关机深度待机时间不能早于空闲熄灯时间，请调大伪关机时间或调小熄灯时间。";
    }
    if (
      powerDraft.standbySeconds > 0 &&
      powerDraft.shutdownSeconds > 0 &&
      powerDraft.shutdownSeconds < powerDraft.standbySeconds
    ) {
      return "彻底断电真关机时间不能早于伪关机深度待机时间（若想保持按任意键秒醒，可将真关机设为 0）。";
    }
    if (
      powerDraft.lightsOffSeconds > 0 &&
      powerDraft.shutdownSeconds > 0 &&
      powerDraft.shutdownSeconds < powerDraft.lightsOffSeconds
    ) {
      return "自动关机时间不能早于空闲熄灯时间，请调大关机时间或调小熄灯时间。";
    }
    if (powerDraft.lowBatteryPercent < 0 || powerDraft.lowBatteryPercent > 100) {
      return "低电量关灯百分比需在 0%～100% 之间。";
    }
    return undefined;
  }, [powerDraft, standbySupported]);

  const savePowerMutation = useMutation({
    mutationFn: () =>
      savePowerSettings({
        port: usbConfigPort,
        desired: powerDraft,
      }),
    onSuccess: (verified) => {
      queryClient.setQueryData(powerSettingsQueryKey(usbConfigPort), verified);
      setPowerDraft(verified);
      toast({
        title: "电源节能策略已保存并回读校验通过",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "保存电源策略失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const findActionShortLabel = (code: number) =>
    CUSTOM_KEY_ACTION_OPTIONS.find((a) => a.code === code)?.label.split("（")[0] ??
    `0x${code.toString(16)}`;

  return (
    <div className="mx-auto flex w-full max-w-5xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="Hardware Preferences · NVS Persistence"
        title="自定义按键与电源节能策略"
        description="配置方向簇上方的两颗自定义功能键与无线续航节能超时阈值（写入时自动执行固件 NVS 回读校验）。"
        actions={
          usbReady && (
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={keysQuery.isFetching || powerQuery.isFetching}
              onClick={() => {
                if (keysEnabled) void keysQuery.refetch();
                if (powerEnabled) void powerQuery.refetch();
                void queryClient.invalidateQueries({
                  queryKey: batteryPaletteQueryKey(usbConfigPort),
                });
              }}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${
                  keysQuery.isFetching || powerQuery.isFetching ? "animate-spin" : ""
                }`}
              />
              重新读取
            </Button>
          )
        }
      />

      {!usbReady && (
        <Card>
          <EmptyState
            empty
            icon={<Keyboard className="h-8 w-8" />}
            emptyTitle={
              resolvedTarget?.transport === "ble"
                ? "自定义键与电源策略需通过 USB CDC 读写"
                : "未检测到键盘 USB CDC 接口"
            }
            emptyDescription={
              resolvedTarget?.transport === "ble"
                ? "请插上 USB 数据线以读写此页 NVS 配置；若您想保持蓝牙无线打字，可在「模式与蓝牙」页将 USB 策略设为「仅 CDC 管理」。"
                : "请将蓝星键盘产品 USB 口连接至电脑，系统识别后即可读取和保存按键及电源设置。"
            }
          />
        </Card>
      )}

      {usbReady && (
        <>
          {/* 方向簇自定义双键卡片 */}
          {capabilities.customKeys && (
            <Card>
              <CardHeader className="pb-4">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <Keyboard className="h-4 w-4 text-primary" />
                    <CardTitle className="text-base">方向簇上方自定义双键</CardTitle>
                  </div>
                  <div className="flex items-center gap-2">
                    {keysDirty && <Badge variant="warning">未保存修改</Badge>}
                    <Badge variant="outline">USB · {usbConfigPort}</Badge>
                  </div>
                </div>
                <CardDescription>
                  对应方向键 `↑` 左右两侧的两颗独立可编程按键，修改后即时写入键盘并在所有连接通道（USB / 蓝牙 / 接收器）下生效。
                </CardDescription>
              </CardHeader>

              <CardContent className="space-y-5">
                {keysQuery.error instanceof Error && (
                  <EmptyState
                    error={keysQuery.error.message}
                    retryLabel="重试读取自定义键"
                    onRetry={() => void keysQuery.refetch()}
                  />
                )}

                {!keysQuery.error && (
                  <>
                    <div className="grid grid-cols-1 items-center gap-5 lg:grid-cols-12">
                      {/* 6 键方向簇示意图 */}
                      <div className="rounded-xl border border-border/80 bg-muted/30 p-4 lg:col-span-5">
                        <div className="mb-2.5 text-center text-xs font-medium text-muted-foreground">
                          方向键区物理键位示意
                        </div>
                        <div className="mx-auto grid max-w-[252px] grid-cols-3 gap-2">
                          <div className="flex h-16 flex-col items-center justify-center rounded-xl border-2 border-primary bg-primary/10 px-1.5 text-center shadow-sm">
                            <span className="text-[10px] font-medium text-primary">
                              左自定义键
                            </span>
                            <span className="mt-0.5 truncate text-xs font-semibold">
                              {findActionShortLabel(keysDraft.leftAction)}
                            </span>
                          </div>
                          <div className="flex h-16 items-center justify-center rounded-xl border border-border bg-background/80 text-base font-semibold text-muted-foreground">
                            ↑
                          </div>
                          <div className="flex h-16 flex-col items-center justify-center rounded-xl border-2 border-primary bg-primary/10 px-1.5 text-center shadow-sm">
                            <span className="text-[10px] font-medium text-primary">
                              右自定义键
                            </span>
                            <span className="mt-0.5 truncate text-xs font-semibold">
                              {findActionShortLabel(keysDraft.rightAction)}
                            </span>
                          </div>

                          <div className="flex h-14 items-center justify-center rounded-xl border border-border bg-background/80 text-base font-semibold text-muted-foreground">
                            ←
                          </div>
                          <div className="flex h-14 items-center justify-center rounded-xl border border-border bg-background/80 text-base font-semibold text-muted-foreground">
                            ↓
                          </div>
                          <div className="flex h-14 items-center justify-center rounded-xl border border-border bg-background/80 text-base font-semibold text-muted-foreground">
                            →
                          </div>
                        </div>
                      </div>

                      {/* 左右键下拉选择 */}
                      <div className="space-y-4 lg:col-span-7">
                        <FormField
                          label="左自定义键（↑ 左侧）"
                          hint="出厂默认一般为 PageUp（上一页）"
                        >
                          <SelectMenu
                            fullWidth
                            searchable={false}
                            ariaLabel="选择左自定义键功能"
                            value={String(keysDraft.leftAction)}
                            options={actionSelectOptions}
                            disabled={keysQuery.isFetching || saveKeysMutation.isPending}
                            onValueChange={(val) =>
                              setKeysDraft((prev) => ({
                                ...prev,
                                leftAction: Number(val),
                              }))
                            }
                          />
                        </FormField>

                        <FormField
                          label="右自定义键（↑ 右侧）"
                          hint="出厂默认一般为 PageDown（下一页）"
                        >
                          <SelectMenu
                            fullWidth
                            searchable={false}
                            ariaLabel="选择右自定义键功能"
                            value={String(keysDraft.rightAction)}
                            options={actionSelectOptions}
                            disabled={keysQuery.isFetching || saveKeysMutation.isPending}
                            onValueChange={(val) =>
                              setKeysDraft((prev) => ({
                                ...prev,
                                rightAction: Number(val),
                              }))
                            }
                          />
                        </FormField>
                      </div>
                    </div>

                    <div className="flex flex-wrap items-center justify-end gap-2 border-t border-border/70 pt-3">
                      <Button
                        type="button"
                        variant="ghost"
                        size="sm"
                        disabled={!keysDirty || saveKeysMutation.isPending}
                        onClick={() => keysQuery.data && setKeysDraft(keysQuery.data)}
                      >
                        <RotateCcw className="mr-1.5 h-3.5 w-3.5" />
                        撤销
                      </Button>
                      <Button
                        type="button"
                        size="sm"
                        disabled={
                          !keysDirty ||
                          keysQuery.isFetching ||
                          saveKeysMutation.isPending
                        }
                        onClick={() => saveKeysMutation.mutate()}
                      >
                        <Save className="mr-1.5 h-3.5 w-3.5" />
                        {saveKeysMutation.isPending ? "正在保存…" : "保存自定义键"}
                      </Button>
                    </div>
                  </>
                )}
              </CardContent>
            </Card>
          )}

          {/* 电源与节能策略卡片 */}
          {capabilities.powerPolicy && (
            <Card>
              <CardHeader className="pb-4">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <Power className="h-4 w-4 text-primary" />
                    <CardTitle className="text-base">三级空闲节能与伪关机秒醒策略</CardTitle>
                  </div>
                  <div className="flex items-center gap-1.5">
                    {standbySupported ? (
                      <Badge variant="success">支持伪关机任意键秒醒</Badge>
                    ) : (
                      <Badge variant="outline">旧版两级电源固件</Badge>
                    )}
                    {powerDirty && <Badge variant="warning">未保存修改</Badge>}
                  </div>
                </div>
                <CardDescription>
                  按「一级熄灯 → 二级伪关机深度待机（彻底断灯带/旋钮/语音电，蓝牙高跳帧不断连，按任意键 &lt;20ms 秒醒且不丢首键）→ 三级彻底断电真关机」顺序生效；任意级别设为 0 即关闭该级。
                </CardDescription>
              </CardHeader>

              <CardContent className="space-y-5">
                {powerQuery.error instanceof Error && (
                  <EmptyState
                    error={powerQuery.error.message}
                    retryLabel="重试读取电源策略"
                    onRetry={() => void powerQuery.refetch()}
                  />
                )}

                {!powerQuery.error && (
                  <>
                    {/* 一键场景方案 */}
                    <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-primary/25 bg-primary/5 px-3.5 py-2.5">
                      <div className="flex items-center gap-2 text-xs">
                        <Zap className="h-3.5 w-3.5 shrink-0 text-primary" />
                        <span className="font-medium">快捷续航方案：</span>
                      </div>
                      <div className="flex flex-wrap gap-1.5">
                        <Button
                          type="button"
                          size="sm"
                          variant={
                            powerDraft.lightsOffSeconds === 180 &&
                            powerDraft.standbySeconds === 600 &&
                            powerDraft.shutdownSeconds === 0
                              ? "default"
                              : "outline"
                          }
                          disabled={!standbySupported}
                          onClick={() =>
                            setPowerDraft((prev) => ({
                              ...prev,
                              lightsOffSeconds: 180,
                              standbySeconds: 600,
                              shutdownSeconds: 0,
                            }))
                          }
                        >
                          传统无线键盘体验（3分熄灯 · 10分伪关机 · 按键即醒不真关机）
                        </Button>
                        <Button
                          type="button"
                          size="sm"
                          variant={
                            powerDraft.lightsOffSeconds === 180 &&
                            powerDraft.standbySeconds === 600 &&
                            powerDraft.shutdownSeconds === 3600
                              ? "default"
                              : "outline"
                          }
                          disabled={!standbySupported}
                          onClick={() =>
                            setPowerDraft((prev) => ({
                              ...prev,
                              lightsOffSeconds: 180,
                              standbySeconds: 600,
                              shutdownSeconds: 3600,
                            }))
                          }
                        >
                          均衡三级省电（3分熄灯 · 10分伪关机 · 1小时真关机）
                        </Button>
                      </div>
                    </div>

                    <div className="grid grid-cols-1 gap-4 lg:grid-cols-3">
                      {/* 1. 一级：空闲熄灯时间 */}
                      <div className="space-y-2.5 rounded-xl border border-border/75 bg-muted/25 p-4">
                        <div className="flex items-center justify-between gap-2">
                          <span className="text-xs font-semibold">① 空闲自动熄灯</span>
                          <span className="text-xs font-medium text-primary">
                            {formatDurationLabel(powerDraft.lightsOffSeconds, "不熄灯（常亮）")}
                          </span>
                        </div>
                        <p className="text-[11px] leading-relaxed text-muted-foreground">
                          熄灭主键区与灯环装饰背光、关闭旋钮屏，保留状态指示与满速扫描响应。
                        </p>
                        <div className="flex flex-wrap gap-1.5">
                          {LIGHTS_OFF_PRESETS.map((preset) => (
                            <Button
                              key={preset.seconds}
                              type="button"
                              size="sm"
                              variant={
                                powerDraft.lightsOffSeconds === preset.seconds
                                  ? "default"
                                  : "outline"
                              }
                              onClick={() =>
                                setPowerDraft((prev) => ({
                                  ...prev,
                                  lightsOffSeconds: preset.seconds,
                                }))
                              }
                            >
                              {preset.label}
                            </Button>
                          ))}
                        </div>
                        <FormField label="精确秒数（0=关闭，最大 43200）">
                          <Input
                            type="number"
                            min={0}
                            max={43200}
                            value={powerDraft.lightsOffSeconds}
                            onChange={(e) =>
                              setPowerDraft((prev) => ({
                                ...prev,
                                lightsOffSeconds: Math.max(
                                  0,
                                  Math.floor(Number(e.target.value) || 0)
                                ),
                              }))
                            }
                          />
                        </FormField>
                      </div>

                      {/* 2. 二级：伪关机深度待机 */}
                      <div className="space-y-2.5 rounded-xl border border-primary/35 bg-primary/[0.04] p-4">
                        <div className="flex items-center justify-between gap-2">
                          <span className="inline-flex items-center gap-1.5 text-xs font-semibold">
                            <Moon className="h-3.5 w-3.5 text-primary" />
                            ② 伪关机深度待机
                          </span>
                          <span className="text-xs font-medium text-primary">
                            {formatDurationLabel(powerDraft.standbySeconds, "已关闭伪关机")}
                          </span>
                        </div>
                        <p className="text-[11px] leading-relaxed text-muted-foreground">
                          物理切断 96 颗灯珠 5V 总电源与语音供电，蓝牙高跳帧低功耗不断连，主控降频 + 50 Hz 巡检，按任意键秒醒不丢首键。
                        </p>
                        <div className="flex flex-wrap gap-1.5">
                          {STANDBY_PRESETS.map((preset) => (
                            <Button
                              key={preset.seconds}
                              type="button"
                              size="sm"
                              disabled={!standbySupported && preset.seconds > 0}
                              variant={
                                powerDraft.standbySeconds === preset.seconds
                                  ? "default"
                                  : "outline"
                              }
                              onClick={() =>
                                setPowerDraft((prev) => ({
                                  ...prev,
                                  standbySeconds: preset.seconds,
                                }))
                              }
                            >
                              {preset.label}
                            </Button>
                          ))}
                        </div>
                        <FormField label="精确秒数（0=关闭，最大 86400）">
                          <Input
                            type="number"
                            min={0}
                            max={86400}
                            disabled={!standbySupported}
                            value={powerDraft.standbySeconds}
                            onChange={(e) =>
                              setPowerDraft((prev) => ({
                                ...prev,
                                standbySeconds: Math.max(
                                  0,
                                  Math.floor(Number(e.target.value) || 0)
                                ),
                              }))
                            }
                          />
                        </FormField>
                      </div>

                      {/* 3. 三级：彻底断电真关机 */}
                      <div className="space-y-2.5 rounded-xl border border-border/75 bg-muted/25 p-4">
                        <div className="flex items-center justify-between gap-2">
                          <span className="text-xs font-semibold">③ 彻底断电真关机</span>
                          <span className="text-xs font-medium text-primary">
                            {formatDurationLabel(
                              powerDraft.shutdownSeconds,
                              "仅伪关机（不真关机）"
                            )}
                          </span>
                        </div>
                        <p className="text-[11px] leading-relaxed text-muted-foreground">
                          关断电源管理芯片输出（真关机后需按电源键重新开机；设为 0 可长期停留在伪关机随时按键唤醒）。
                        </p>
                        <div className="flex flex-wrap gap-1.5">
                          {SHUTDOWN_PRESETS.map((preset) => (
                            <Button
                              key={preset.seconds}
                              type="button"
                              size="sm"
                              variant={
                                powerDraft.shutdownSeconds === preset.seconds
                                  ? "default"
                                  : "outline"
                              }
                              onClick={() =>
                                setPowerDraft((prev) => ({
                                  ...prev,
                                  shutdownSeconds: preset.seconds,
                                }))
                              }
                            >
                              {preset.label}
                            </Button>
                          ))}
                        </div>
                        <FormField label="精确秒数（0=不真关机，最大 86400）">
                          <Input
                            type="number"
                            min={0}
                            max={86400}
                            value={powerDraft.shutdownSeconds}
                            onChange={(e) =>
                              setPowerDraft((prev) => ({
                                ...prev,
                                shutdownSeconds: Math.max(
                                  0,
                                  Math.floor(Number(e.target.value) || 0)
                                ),
                              }))
                            }
                          />
                        </FormField>
                      </div>
                    </div>

                    {/* 3. 低电量关灯阈值 */}
                    <div className="space-y-2 rounded-xl border border-border/75 bg-muted/25 p-4">
                      <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
                        <span className="font-semibold">低电量自动关闭装饰背光阈值</span>
                        <span className="font-mono font-medium text-primary">
                          {powerDraft.lowBatteryPercent === 0
                            ? "0%（已关闭百分比阈值）"
                            : `电量低于 ${powerDraft.lowBatteryPercent}% 时自动关灯省电`}
                        </span>
                      </div>
                      <input
                        type="range"
                        min={0}
                        max={100}
                        step={5}
                        value={powerDraft.lowBatteryPercent}
                        onChange={(e) =>
                          setPowerDraft((prev) => ({
                            ...prev,
                            lowBatteryPercent: Number(e.target.value),
                          }))
                        }
                        className="accent-primary h-2 w-full cursor-pointer rounded-lg bg-muted"
                      />
                      <div className="flex justify-between text-[11px] text-muted-foreground">
                        <span>0%（不按百分比限制）</span>
                        <span>20%（推荐日常续航）</span>
                        <span>50%</span>
                        <span>100%</span>
                      </div>
                    </div>

                    {powerValidationError && (
                      <div className="rounded-xl border border-destructive/40 bg-destructive/10 px-3.5 py-2.5 text-xs text-destructive">
                        {powerValidationError}
                      </div>
                    )}

                    <div className="flex flex-wrap items-center justify-end gap-2 border-t border-border/70 pt-3">
                      <Button
                        type="button"
                        variant="ghost"
                        size="sm"
                        disabled={!powerDirty || savePowerMutation.isPending}
                        onClick={() => powerQuery.data && setPowerDraft(powerQuery.data)}
                      >
                        <RotateCcw className="mr-1.5 h-3.5 w-3.5" />
                        撤销
                      </Button>
                      <Button
                        type="button"
                        size="sm"
                        disabled={
                          !powerDirty ||
                          Boolean(powerValidationError) ||
                          powerQuery.isFetching ||
                          savePowerMutation.isPending
                        }
                        onClick={() => savePowerMutation.mutate()}
                      >
                        <Save className="mr-1.5 h-3.5 w-3.5" />
                        {savePowerMutation.isPending ? "正在保存…" : "保存电源策略"}
                      </Button>
                    </div>
                  </>
                )}
              </CardContent>
            </Card>
          )}
          {/* 环形电量条 7 色可定制调色板卡片 */}
          <BatteryPaletteCard
            usbConfigPort={usbConfigPort}
            usbReady={usbReady}
            liveBatteryPercent={overview?.battery?.percent ?? null}
            liveCharging={overview?.battery?.charging ?? null}
          />
        </>
      )}
    </div>
  );
}
