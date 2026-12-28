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
  ConfirmDialog,
  EmptyState,
  Input,
  PageHeader,
  SegmentedControl,
  StatusBadge,
  useToast,
  type SegmentedOption,
} from "@nayaccr/ui";
import {
  AlertTriangle,
  Bluetooth,
  Cable,
  CheckCircle2,
  Mouse,
  Radio,
  RefreshCw,
  Trash2,
  Wifi,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { useAppPreferences } from "@/components/providers/preferences-provider";
import { WifiNotifySection } from "@/components/connectivity/wifi-notify-section";
import { bleStatusQueryKey, bleStatusQueryOptions } from "@/lib/queries";
import {
  BLE_POWER_MODE_OPTIONS,
  INPUT_TRANSPORT_OPTIONS,
  USB_POLICY_AUTO,
  USB_POLICY_CDC_ONLY,
  USB_POLICY_HID_CDC,
  USB_POLICY_HOST,
  USB_POLICY_OPTIONS,
  executeV3BleAction,
  setV3ModePolicy,
  type BleActionInput,
  type V3BleStatus,
} from "@/lib/tauri";

function utf8ByteLength(str: string): number {
  return new TextEncoder().encode(str).length;
}

function defaultPolicyForInput(inputMode: number, pureHotSwitch: boolean): number {
  if (inputMode === 0) return USB_POLICY_HID_CDC;
  return pureHotSwitch ? USB_POLICY_CDC_ONLY : USB_POLICY_AUTO;
}

export function ConnectivityPage() {
  const { toast } = useToast();
  const queryClient = useQueryClient();
  const { developerMode } = useAppPreferences();
  const {
    desktopReady,
    resolvedTarget,
    overview,
    capabilities,
    rescanTargets,
    refreshRuntimeSnapshot,
  } = useDeviceConnection();

  const status = overview?.status;
  const v3Ready = Boolean(desktopReady && resolvedTarget && overview?.v3Supported);
  const isPureHotSwitch = Boolean(capabilities.hotSwitch);

  const [draftInput, setDraftInput] = useState<number>(status?.activeInput ?? 0);
  const [draftUsbPolicy, setDraftUsbPolicy] = useState<number>(
    status?.activeUsbPolicy ?? defaultPolicyForInput(status?.activeInput ?? 0, isPureHotSwitch)
  );
  const [rebootBanner, setRebootBanner] = useState<string | null>(null);

  useEffect(() => {
    if (status) {
      setDraftInput(status.activeInput);
      setDraftUsbPolicy(status.activeUsbPolicy);
    }
  }, [status?.activeInput, status?.activeUsbPolicy]);

  // 普通模式下：选择输入模式自动匹配推荐 USB 策略（有线 -> HID+CDC，Pure 无线 -> 常驻 CDC，Nova/Origin 无线 -> AUTO）
  // 开发者模式下：Pure 仅支持常驻 TinyUSB Device；其余版本无线之间切换保留开发者当前选的无线 USB 策略
  const handleSelectInput = (nextInput: number) => {
    setDraftInput(nextInput);
    if (nextInput === 0) {
      setDraftUsbPolicy(USB_POLICY_HID_CDC);
    } else if (isPureHotSwitch) {
      setDraftUsbPolicy(USB_POLICY_CDC_ONLY);
    } else if (!developerMode || draftUsbPolicy === USB_POLICY_HID_CDC) {
      setDraftUsbPolicy(USB_POLICY_AUTO);
    }
  };

  const targetPolicyToApply = developerMode
    ? isPureHotSwitch && draftInput !== 0 && draftUsbPolicy === USB_POLICY_HOST
      ? USB_POLICY_CDC_ONLY
      : draftUsbPolicy
    : defaultPolicyForInput(draftInput, isPureHotSwitch);

  const modeDirty =
    Boolean(status) &&
    (draftInput !== status!.activeInput || targetPolicyToApply !== status!.activeUsbPolicy);

  const modeMutation = useMutation({
    mutationFn: (override?: { input: number; policy: number }) =>
      setV3ModePolicy({
        target: resolvedTarget,
        inputTransport: override ? override.input : draftInput,
        usbPolicy: override ? override.policy : targetPolicyToApply,
      }),
    onSuccess: async (res) => {
      if (res.rebootRequired) {
        setRebootBanner(res.message);
        toast({
          title: "模式已下发，键盘正在切换传输链路",
          description: "约 1.5～3 秒后自动重连同步最新状态…",
          variant: "warning",
        });
        window.setTimeout(() => {
          void rescanTargets().finally(() => {
            window.setTimeout(() => {
              void rescanTargets().finally(() => setRebootBanner(null));
            }, 1600);
          });
        }, 1600);
      } else {
        const bleLinkClosing = resolvedTarget?.transport === "ble" && res.targetInput !== 1;
        if (bleLinkClosing) {
          toast({
            title: isPureHotSwitch ? "已零重启秒切连接模式" : "连接模式已生效",
            description: "键盘已离开蓝牙模式，当前蓝牙管理链路将自动断开；如插有 USB 数据线将自动切至 USB CDC。",
            variant: "success",
          });
          window.setTimeout(() => {
            void rescanTargets();
          }, 500);
        } else {
          await refreshRuntimeSnapshot();
          if (bleEnabled) {
            void bleQuery.refetch();
          }
          toast({
            title: isPureHotSwitch ? "已零重启秒切连接模式" : "连接模式已生效",
            description: isPureHotSwitch
              ? "TinyUSB CDC 保持不断线，目标传输链路已即时激活。"
              : res.message,
            variant: "success",
          });
        }
      }
    },
    onError: (err) => {
      toast({
        title: "切换模式失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  // 蓝牙日常管理与 3 主机槽位
  const bleEnabled = v3Ready && capabilities.bleMgmt;
  const bleQuery = useQuery(bleStatusQueryOptions(resolvedTarget, bleEnabled));

  const [nameInput, setNameInput] = useState("");
  useEffect(() => {
    if (bleQuery.data?.deviceName) {
      setNameInput(bleQuery.data.deviceName);
    }
  }, [bleQuery.data?.deviceName]);

  const [confirmClearSlot, setConfirmClearSlot] = useState<number | null>(null);
  const [confirmClearAll, setConfirmClearAll] = useState(false);

  const bleActionMutation = useMutation({
    mutationFn: (action: BleActionInput) =>
      executeV3BleAction({
        target: resolvedTarget,
        action,
      }),
    onSuccess: async (result, variables) => {
      if (result.refreshed) {
        queryClient.setQueryData<V3BleStatus>(
          bleStatusQueryKey(resolvedTarget),
          result.refreshed
        );
      } else {
        await bleQuery.refetch();
      }
      await refreshRuntimeSnapshot().catch(() => undefined);

      const actionDesc: Record<BleActionInput["kind"], string> = {
        pairingStart: "已开启蓝牙配对广播窗口",
        selectSlot: `已切换至蓝牙主机槽位 #${result.activeSlot + 1}`,
        clearSlot: "已清除指定槽位的蓝牙绑定记录",
        clearAll: "已清空全部蓝牙主机绑定",
        disconnect: "已主动断开当前蓝牙主机连接",
        setPowerMode: "蓝牙发射功率档位已更新",
        setName: "蓝牙广播名称已保存",
      };

      toast({
        title: actionDesc[variables.kind],
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "蓝牙操作未完成",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const powerOptions = useMemo<SegmentedOption<string>[]>(
    () =>
      BLE_POWER_MODE_OPTIONS.map((item) => ({
        value: String(item.value),
        label: item.label,
      })),
    []
  );

  const nameBytes = utf8ByteLength(nameInput.trim());
  const nameValid = nameBytes >= 1 && nameBytes <= 24;
  const nameChanged =
    Boolean(bleQuery.data) && nameInput.trim() !== bleQuery.data!.deviceName;

  // 当前 USB CDC 与 H1 外接鼠标的自动路由说明
  const usbAndMouseRoutingSummary = useMemo(() => {
    if (!status) return null;
    if (isPureHotSwitch) {
      if (status.activeInput === 0) {
        return {
          badge: "Pure · 零重启热切（有线）",
          detail:
            "常驻 TinyUSB Device（HID + CDC），在 USB / BLE / Wi-Fi / ESP-NOW / SLE 间任意切换均无需重启且不断开 USB 串口；H1 外接鼠标通过内置 USB Hub 直连插线电脑。",
        };
      }
      return {
        badge: "Pure · 零重启热切（常驻 CDC）",
        detail: `当前正使用【${status.activeInputLabel}】无线输出，USB HID 已静默隔离，USB CDC 调参口持续在线不掉线；可零重启秒切回有线或其它无线模式（H1 鼠标插电脑时仍经内置 Hub 直连）。`,
      };
    }
    if (status.activeInput === 0) {
      return {
        badge: "有线直连",
        detail:
          "USB CDC 配置口常驻；H1 外接鼠标通过键盘内置 USB Hub 直连当前插线电脑。",
      };
    }
    if (status.usbRole === 0) {
      return {
        badge: "已接入电脑 USB（优先）",
        detail:
          "已保留 USB CDC 配置口随时调参，H1 外接鼠标正通过内置 Hub 直连插线电脑；拔下电脑 USB 后将自动关闭 CDC 并切至 H1 鼠标无线转发。",
      };
    }
    if (status.activeInput === 4) {
      return {
        badge: "纯无线模式（CDC 已关闭）",
        detail:
          "未检测到电脑 USB 枚举，已关闭 CDC 节能（外置星闪模组暂不支持鼠标报文转发；插入电脑 USB 时 H1 鼠标将自动经内置 Hub 直连电脑）。",
      };
    }
    return {
      badge: "纯无线模式 · H1 无线转发",
      detail: `未检测到电脑 USB 枚举，已关闭 CDC 节能；H1 外接鼠标已自动跟随【${status.activeInputLabel}】无线转发${
        status.usbHostMouseConnected ? "（已识别外接鼠标）" : "（等待外接鼠标接入）"
      }。插入电脑 USB 时自动优先恢复 CDC 与内置 Hub 直连。`,
    };
  }, [isPureHotSwitch, status]);

  return (
    <div className="mx-auto flex w-full max-w-5xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="LX Protocol v3 · Connectivity"
        title="连接模式与蓝牙设备管理"
        description="一键切换键盘工作模式：插电脑时自动保留 USB CDC 配置口并让 H1 鼠标走内置 Hub 直连电脑，拔线纯无线时自动关闭 CDC 并无线转发 H1 鼠标。"
        actions={
          v3Ready && (
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={bleQuery.isFetching || modeMutation.isPending}
              onClick={() => {
                void refreshRuntimeSnapshot();
                if (bleEnabled) void bleQuery.refetch();
              }}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${bleQuery.isFetching ? "animate-spin" : ""}`}
              />
              刷新状态
            </Button>
          )
        }
      />

      {!v3Ready && (
        <Card>
          <EmptyState
            empty
            icon={<Radio className="h-8 w-8" />}
            emptyTitle={
              !resolvedTarget
                ? "请先连接蓝星键盘"
                : "当前固件不支持 LX v3 模式与蓝牙管理"
            }
            emptyDescription={
              !resolvedTarget
                ? "通过 USB 连接键盘，或在 Windows 蓝牙中连接已配对的 LX Keyboard 后，即可在此切换连接模式与管理 3 个蓝牙槽位。"
                : "检测到旧版 LX v2 固件；前往「固件烧录」升级至最新 LX v3 固件后即可解锁一键模式切换、USB/H1 鼠标自动路由与蓝牙多设备管理。"
            }
            action={
              <Button variant="outline" size="sm" onClick={() => void rescanTargets()}>
                重新检测设备
              </Button>
            }
          />
        </Card>
      )}

      {rebootBanner && (
        <Card className="border-amber-500/45 bg-amber-500/10">
          <CardContent className="flex items-center gap-3 p-4 text-sm text-amber-700 dark:text-amber-300">
            <RefreshCw className="h-4 w-4 shrink-0 animate-spin" />
            <span>{rebootBanner}</span>
          </CardContent>
        </Card>
      )}

      {v3Ready && status && (
        <>
          {/* 连接模式切换卡片 */}
          <Card>
            <CardHeader className="pb-4">
              <div className="flex flex-wrap items-center justify-between gap-2">
                <div className="flex items-center gap-2">
                  <Cable className="h-4 w-4 text-primary" />
                  <CardTitle className="text-base">键盘连接模式</CardTitle>
                </div>
                <div className="flex flex-wrap items-center gap-1.5">
                  <Badge variant="secondary">当前模式：{status.activeInputLabel}</Badge>
                  {usbAndMouseRoutingSummary && (
                    <Badge variant="outline">{usbAndMouseRoutingSummary.badge}</Badge>
                  )}
                </div>
              </div>
              <CardDescription>
                {isPureHotSwitch
                  ? "Pure 版常驻 TinyUSB Device，五模之间一键零重启秒切，USB 串口与上位机保持在线不断连。"
                  : "选择键盘的目标连接方式；USB 配置口与 H1 外接鼠标通路将按插线状态自动协同切换。"}
              </CardDescription>
            </CardHeader>

            <CardContent className="space-y-4">
              <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-2 lg:grid-cols-5">
                {INPUT_TRANSPORT_OPTIONS.map((opt) => {
                  const unsupported = Boolean(opt.requiresSleCap && !capabilities.sle);
                  const selected = draftInput === opt.value;
                  const activeNow = status.activeInput === opt.value;
                  return (
                    <button
                      key={opt.value}
                      type="button"
                      disabled={unsupported || modeMutation.isPending}
                      onClick={() => handleSelectInput(opt.value)}
                      className={`flex flex-col justify-between rounded-xl border p-3 text-left transition-colors ${
                        selected
                          ? "border-primary bg-primary/10 shadow-sm"
                          : "border-border/80 bg-background/55 hover:bg-muted/45"
                      } ${unsupported ? "cursor-not-allowed opacity-45" : ""}`}
                    >
                      <div>
                        <div className="flex items-center justify-between gap-1">
                          <span className="text-sm font-semibold">{opt.label}</span>
                          {activeNow && (
                            <CheckCircle2 className="h-3.5 w-3.5 shrink-0 text-emerald-500" />
                          )}
                        </div>
                        <p className="mt-1 text-[11px] leading-4 text-muted-foreground">
                          {unsupported ? "当前原版硬件未搭载星闪模组" : opt.description}
                        </p>
                      </div>
                    </button>
                  );
                })}
              </div>

              {/* 实时 USB CDC & H1 鼠标路由状态说明条 */}
              {usbAndMouseRoutingSummary && (
                <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-border/75 bg-muted/30 px-3.5 py-2.5 text-xs">
                  <div className="flex items-start gap-2.5">
                    <Mouse className="mt-0.5 h-4 w-4 shrink-0 text-primary" />
                    <span className="leading-5 text-muted-foreground">
                      {usbAndMouseRoutingSummary.detail}
                    </span>
                  </div>
                  {!developerMode &&
                    !isPureHotSwitch &&
                    status.activeInput !== 0 &&
                    status.activeUsbPolicy !== USB_POLICY_AUTO && (
                      <Button
                        type="button"
                        size="sm"
                        variant="outline"
                        disabled={modeMutation.isPending}
                        onClick={() =>
                          modeMutation.mutate({
                            input: status.activeInput,
                            policy: USB_POLICY_AUTO,
                          })
                        }
                      >
                        恢复自动检测
                      </Button>
                    )}
                </div>
              )}

              {/* 开发者选项：手动强制覆写 USB 接口角色 */}
              {developerMode && (
                <div className="space-y-2.5 rounded-xl border border-dashed border-primary/35 bg-primary/5 p-3.5">
                  <div className="flex items-center justify-between gap-2">
                    <span className="text-xs font-semibold text-foreground">
                      开发者选项 · USB 接口与 H1 鼠标策略覆写
                    </span>
                    <Badge variant="outline" className="font-mono text-[10px]">
                      DEV
                    </Badge>
                  </div>
                  <div className="grid grid-cols-1 gap-2 md:grid-cols-2">
                    {USB_POLICY_OPTIONS.filter((pol) =>
                      draftInput === 0 ? pol.value === 0 : pol.value !== 0
                    ).map((pol) => {
                      const selected = draftUsbPolicy === pol.value;
                      const pureUnsupportedHost = isPureHotSwitch && pol.value === USB_POLICY_HOST;
                      return (
                        <button
                          key={pol.value}
                          type="button"
                          disabled={modeMutation.isPending || pureUnsupportedHost}
                          onClick={() => setDraftUsbPolicy(pol.value)}
                          className={`flex flex-col justify-between rounded-xl border p-3 text-left transition-colors ${
                            selected
                              ? "border-primary bg-background shadow-sm"
                              : "border-border/75 bg-background/60 hover:bg-background/90"
                          } ${pureUnsupportedHost ? "cursor-not-allowed opacity-45" : ""}`}
                        >
                          <div className="flex items-center justify-between gap-2">
                            <span className="text-xs font-semibold">{pol.shortLabel}</span>
                            {pureUnsupportedHost ? (
                              <Badge variant="outline" className="text-[10px]">
                                Pure 不启用 Host
                              </Badge>
                            ) : status.activeUsbPolicy === pol.value ? (
                              <Badge variant="success" className="text-[10px]">
                                当前生效
                              </Badge>
                            ) : null}
                          </div>
                          <p className="mt-1 text-[11px] leading-4 text-muted-foreground">
                            {pureUnsupportedHost
                              ? "Pure 版为保障五模零重启热切，固定常驻 TinyUSB Device（USB CDC + Hub），不切入 USB Host。"
                              : pol.description}
                          </p>
                        </button>
                      );
                    })}
                  </div>

                  {draftUsbPolicy === USB_POLICY_HOST && resolvedTarget?.transport === "usb" && (
                    <div className="flex items-start gap-2 rounded-lg border border-amber-500/40 bg-amber-500/10 p-2.5 text-xs text-amber-700 dark:text-amber-300">
                      <AlertTriangle className="mt-0.5 h-3.5 w-3.5 shrink-0" />
                      <span>
                        强制为 USB Host 后将关闭当前电脑上的 USB CDC 串口；日常使用建议保持「自动检测（默认）」。
                      </span>
                    </div>
                  )}
                </div>
              )}

              <div className="flex flex-wrap items-center justify-between gap-3 border-t border-border/70 pt-3">
                <span className="text-xs text-muted-foreground">
                  {modeDirty
                    ? "已选择新连接模式，点击右侧按钮立即应用。"
                    : "当前选择与键盘实际运行模式一致。"}
                </span>
                <div className="flex items-center gap-2">
                  {modeDirty && (
                    <Button
                      type="button"
                      variant="ghost"
                      size="sm"
                      disabled={modeMutation.isPending}
                      onClick={() => {
                        setDraftInput(status.activeInput);
                        setDraftUsbPolicy(status.activeUsbPolicy);
                      }}
                    >
                      取消更改
                    </Button>
                  )}
                  <Button
                    type="button"
                    size="sm"
                    disabled={!modeDirty || modeMutation.isPending}
                    onClick={() => modeMutation.mutate(undefined)}
                  >
                    {modeMutation.isPending
                      ? "正在切换模式…"
                      : isPureHotSwitch
                        ? "零重启切换模式"
                        : "应用连接模式"}
                  </Button>
                </div>
              </div>
            </CardContent>
          </Card>

          {/* 蓝牙日常管理与 3 主机槽位 */}
          {capabilities.bleMgmt && (
            <Card>
              <CardHeader className="pb-4">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2">
                    <Bluetooth className="h-4 w-4 text-primary" />
                    <CardTitle className="text-base">蓝牙多设备槽位管理</CardTitle>
                  </div>
                  {bleQuery.data && (
                    <div className="flex flex-wrap items-center gap-1.5">
                      <StatusBadge
                        status={
                          bleQuery.data.connected
                            ? "healthy"
                            : bleQuery.data.advertising
                              ? "running"
                              : "idle"
                        }
                        label={
                          bleQuery.data.connected
                            ? `已连接${bleQuery.data.encrypted ? " · 已加密" : ""}`
                            : bleQuery.data.pairingOpen
                              ? "公开配对广播中"
                              : bleQuery.data.advertising
                                ? "回连广播中"
                                : "蓝牙待机"
                        }
                      />
                      {bleQuery.data.rssi !== null && (
                        <Badge variant="outline" className="font-mono text-[11px]">
                          <Wifi className="mr-1 h-3 w-3" />
                          {bleQuery.data.rssi} dBm
                        </Badge>
                      )}
                      {developerMode && (
                        <Badge variant="secondary" className="font-mono text-[11px]">
                          TX +{bleQuery.data.currentTxDbm} dBm
                        </Badge>
                      )}
                    </div>
                  )}
                </div>
                <CardDescription>
                  最多绑定 3 台蓝牙主机（电脑 / 平板 / 手机）并一键切换；槽位 #1 兼容原版地址并同步系统蓝牙电量。
                </CardDescription>
              </CardHeader>

              <CardContent className="space-y-5">
                {bleQuery.isLoading && (
                  <EmptyState loading loadingLabel="正在读取蓝牙槽位状态…" />
                )}

                {bleQuery.error instanceof Error && (
                  <EmptyState
                    error={bleQuery.error.message}
                    retryLabel="重试读取蓝牙状态"
                    onRetry={() => void bleQuery.refetch()}
                  />
                )}

                {bleQuery.data && (
                  <>
                    {/* 3 个主机槽位卡片 */}
                    <div className="grid grid-cols-1 gap-3 md:grid-cols-3">
                      {bleQuery.data.slots.map((slotItem) => {
                        const slotNo = slotItem.slot + 1;
                        return (
                          <div
                            key={slotItem.slot}
                            className={`flex flex-col justify-between rounded-xl border p-3.5 ${
                              slotItem.active
                                ? "border-primary/70 bg-primary/5 shadow-sm"
                                : "border-border/80 bg-muted/25"
                            }`}
                          >
                            <div className="space-y-2">
                              <div className="flex items-center justify-between gap-2">
                                <span className="text-sm font-semibold">
                                  设备槽位 #{slotNo}
                                </span>
                                <div className="flex items-center gap-1">
                                  {slotItem.connected && (
                                    <Badge variant="success" className="text-[10px]">
                                      已连接
                                    </Badge>
                                  )}
                                  {!slotItem.connected && slotItem.active && (
                                    <Badge variant="secondary" className="text-[10px]">
                                      当前槽位
                                    </Badge>
                                  )}
                                  <Badge
                                    variant={slotItem.bonded ? "outline" : "secondary"}
                                    className="text-[10px]"
                                  >
                                    {slotItem.bonded ? "已绑定" : "空槽位"}
                                  </Badge>
                                </div>
                              </div>

                              <div className="rounded-lg bg-background/70 px-2.5 py-2 font-mono text-xs">
                                {slotItem.bonded && slotItem.peerAddr ? (
                                  <span className="text-foreground">{slotItem.peerAddr}</span>
                                ) : (
                                  <span className="text-muted-foreground">尚未绑定主机</span>
                                )}
                              </div>
                            </div>

                            <div className="mt-3 flex flex-wrap items-center gap-1.5 border-t border-border/60 pt-2.5">
                              <Button
                                type="button"
                                size="sm"
                                variant={slotItem.active ? "secondary" : "default"}
                                disabled={slotItem.active || bleActionMutation.isPending}
                                onClick={() =>
                                  bleActionMutation.mutate({
                                    kind: "selectSlot",
                                    slot: slotItem.slot,
                                  })
                                }
                              >
                                {slotItem.active ? "当前使用" : "切换至此"}
                              </Button>

                              <Button
                                type="button"
                                size="sm"
                                variant="outline"
                                disabled={bleActionMutation.isPending}
                                onClick={() =>
                                  bleActionMutation.mutate({
                                    kind: "pairingStart",
                                    slot: slotItem.slot,
                                  })
                                }
                              >
                                配对新设备
                              </Button>

                              {slotItem.bonded && (
                                <Button
                                  type="button"
                                  size="sm"
                                  variant="ghost"
                                  disabled={bleActionMutation.isPending}
                                  onClick={() => setConfirmClearSlot(slotItem.slot)}
                                  title={`清除槽位 #${slotNo} 绑定`}
                                >
                                  <Trash2 className="h-3.5 w-3.5 text-destructive" />
                                </Button>
                              )}
                            </div>
                          </div>
                        );
                      })}
                    </div>

                    {/* 蓝牙改名 + （开发者选项下的）发射功率档位 */}
                    <div className="grid grid-cols-1 gap-4 border-t border-border/70 pt-4 lg:grid-cols-12">
                      <div
                        className={`space-y-2 ${
                          developerMode ? "lg:col-span-6" : "lg:col-span-12"
                        }`}
                      >
                        <div className="flex items-center justify-between text-xs">
                          <span className="font-medium text-muted-foreground">
                            蓝牙广播设备名称
                          </span>
                          <span
                            className={`font-mono ${
                              nameValid ? "text-muted-foreground" : "text-destructive"
                            }`}
                          >
                            {nameBytes} / 24 字节
                          </span>
                        </div>
                        <div className="flex items-center gap-2">
                          <Input
                            value={nameInput}
                            onChange={(e) => setNameInput(e.target.value)}
                            placeholder="例如：LX Keyboard"
                            disabled={bleActionMutation.isPending}
                          />
                          <Button
                            type="button"
                            variant="outline"
                            size="sm"
                            disabled={
                              !nameValid || !nameChanged || bleActionMutation.isPending
                            }
                            onClick={() =>
                              bleActionMutation.mutate({
                                kind: "setName",
                                name: nameInput.trim(),
                              })
                            }
                          >
                            保存名称
                          </Button>
                        </div>
                      </div>

                      {developerMode && (
                        <div className="space-y-2 lg:col-span-6">
                          <div className="flex items-center justify-between text-xs">
                            <span className="font-medium text-muted-foreground">
                              开发者选项 · 蓝牙射频发射功率
                            </span>
                            <Badge variant="outline" className="font-mono text-[10px]">
                              DEV
                            </Badge>
                          </div>
                          <SegmentedControl
                            size="sm"
                            fullWidth
                            ariaLabel="选择蓝牙发射功率策略"
                            value={String(bleQuery.data.txPowerMode)}
                            options={powerOptions}
                            onValueChange={(val) =>
                              bleActionMutation.mutate({
                                kind: "setPowerMode",
                                mode: Number(val),
                              })
                            }
                          />
                          <p className="text-[11px] text-muted-foreground">
                            {
                              BLE_POWER_MODE_OPTIONS.find(
                                (item) => item.value === bleQuery.data!.txPowerMode
                              )?.description
                            }
                          </p>
                        </div>
                      )}
                    </div>

                    <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/70 pt-3">
                      <div className="flex flex-wrap items-center gap-2 text-xs text-muted-foreground">
                        <span>
                          已绑定设备：{bleQuery.data.bondCount} / {bleQuery.data.slotCount}
                        </span>
                        {developerMode && (
                          <>
                            <span>·</span>
                            <span>
                              GATT 0x180F 电量订阅：
                              {bleQuery.data.basSubscribed ? "已订阅" : "未订阅"}
                            </span>
                          </>
                        )}
                      </div>

                      <div className="flex flex-wrap items-center gap-2">
                        {bleQuery.data.connected && (
                          <Button
                            type="button"
                            variant="outline"
                            size="sm"
                            disabled={bleActionMutation.isPending}
                            onClick={() =>
                              bleActionMutation.mutate({ kind: "disconnect" })
                            }
                          >
                            断开当前主机
                          </Button>
                        )}
                        {bleQuery.data.bondCount > 0 && (
                          <Button
                            type="button"
                            variant="outline"
                            size="sm"
                            disabled={bleActionMutation.isPending}
                            onClick={() => setConfirmClearAll(true)}
                          >
                            清空全部绑定
                          </Button>
                        )}
                      </div>
                    </div>
                  </>
                )}
              </CardContent>
            </Card>
          )}

          {/* Wi-Fi 状态与无线配网 + 局域网 Web / MQTT 通知联动 */}
          <WifiNotifySection
            target={resolvedTarget}
            enabled={Boolean(v3Ready && capabilities.wifiNet)}
          />
        </>
      )}

      {/* 清除单槽位二次确认 */}
      <ConfirmDialog
        open={confirmClearSlot !== null}
        onOpenChange={(open) => !open && setConfirmClearSlot(null)}
        variant="destructive"
        title={
          confirmClearSlot !== null
            ? `确认清除蓝牙槽位 #${confirmClearSlot + 1} 的绑定信息？`
            : "确认清除槽位"
        }
        description="清除后，原主机需要在系统蓝牙设置中先「忽略/删除此设备」，才能与该槽位重新完成加密配对。"
        confirmLabel="确认清除槽位"
        cancelLabel="取消"
        closeLabel="关闭"
        loading={bleActionMutation.isPending}
        onConfirm={async () => {
          if (confirmClearSlot === null) return;
          await bleActionMutation.mutateAsync({
            kind: "clearSlot",
            slot: confirmClearSlot,
          });
          setConfirmClearSlot(null);
        }}
      />

      {/* 清空全部绑定二次确认 */}
      <ConfirmDialog
        open={confirmClearAll}
        onOpenChange={setConfirmClearAll}
        variant="destructive"
        title="确认清空键盘上的全部 3 个蓝牙主机绑定？"
        description="此操作将断开当前蓝牙连接并擦除所有槽位的绑定密钥；若您当前正通过纯蓝牙无线连接上位机，执行后连接将立即中断。"
        confirmLabel="确认清空全部绑定"
        cancelLabel="取消"
        closeLabel="关闭"
        loading={bleActionMutation.isPending}
        onConfirm={async () => {
          await bleActionMutation.mutateAsync({ kind: "clearAll" });
          setConfirmClearAll(false);
        }}
      />
    </div>
  );
}
