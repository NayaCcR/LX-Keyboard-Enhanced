import React, { createContext, useCallback, useContext, useMemo, useState } from "react";
import { useQuery, useQueryClient } from "@tanstack/react-query";
import {
  deviceOverviewQueryKey,
  deviceOverviewQueryOptions,
  discoveredTargetsQueryKey,
  discoveredTargetsQueryOptions,
} from "@/lib/queries";
import {
  isTauriRuntime,
  refreshV3StatusAndBattery,
  type BleDeviceInfo,
  type CapabilityFlags,
  type ConnectionTarget,
  type DeviceOverviewSnapshot,
  type UsbDeviceInfo,
} from "@/lib/tauri";

const LEGACY_V2_CAPABILITIES: CapabilityFlags = {
  raw: 0x0380,
  battery: false,
  batteryExact: false,
  sle: false,
  usbCdcOnly: false,
  bleMgmt: false,
  bleBas: false,
  voice: false,
  lighting: true,
  powerPolicy: true,
  customKeys: true,
  knobCtrl: false,
  hotSwitch: false,
  diagLog: false,
  nkroEager: false,
  viaRaw: false,
  typingHud: false,
  touchBar: false,
  keymapV3: false,
  wifiNet: false,
  otaWireless: false,
};

const DISCONNECTED_CAPABILITIES: CapabilityFlags = {
  raw: 0,
  battery: false,
  batteryExact: false,
  sle: false,
  usbCdcOnly: false,
  bleMgmt: false,
  bleBas: false,
  voice: false,
  lighting: true,
  powerPolicy: true,
  customKeys: true,
  knobCtrl: false,
  hotSwitch: false,
  diagLog: false,
  nkroEager: false,
  viaRaw: false,
  typingHud: false,
  touchBar: false,
  keymapV3: false,
  wifiNet: false,
  otaWireless: false,
};

export interface DeviceConnectionContextValue {
  desktopReady: boolean;
  usbKeyboards: UsbDeviceInfo[];
  usbReceivers: UsbDeviceInfo[];
  bleKeyboards: BleDeviceInfo[];
  selectedTargetKey: string;
  setSelectedTargetKey: (key: string) => void;
  resolvedTarget: ConnectionTarget | null;
  /** 可用于 v2 配置帧（灯光 / 自定义键 / 电源策略）的 USB CDC 键盘端口 */
  usbConfigPort: string | null;
  targetsLoading: boolean;
  targetsError: string | undefined;
  overview: DeviceOverviewSnapshot | undefined;
  overviewLoading: boolean;
  overviewError: string | undefined;
  capabilities: CapabilityFlags;
  rescanTargets: () => Promise<void>;
  refreshRuntimeSnapshot: () => Promise<void>;
}

const DeviceConnectionContext = createContext<DeviceConnectionContextValue | null>(null);

function encodeTargetKey(target: ConnectionTarget): string {
  return `${target.transport}:${target.id}`;
}

export function DeviceConnectionProvider({ children }: { children: React.ReactNode }) {
  const desktopReady = isTauriRuntime();
  const queryClient = useQueryClient();
  const [selectedTargetKey, setSelectedTargetKey] = useState<string>("auto");

  const targetsQuery = useQuery({
    ...discoveredTargetsQueryOptions(),
    enabled: desktopReady,
  });

  const usbDevices = targetsQuery.data?.usbDevices ?? [];
  const bleKeyboards = targetsQuery.data?.bleDevices ?? [];

  const usbKeyboards = useMemo(
    () => usbDevices.filter((item) => item.role === "keyboard"),
    [usbDevices]
  );
  const usbReceivers = useMemo(
    () => usbDevices.filter((item) => item.role === "receiver"),
    [usbDevices]
  );

  const resolvedTarget = useMemo<ConnectionTarget | null>(() => {
    if (selectedTargetKey !== "auto") {
      if (selectedTargetKey.startsWith("usb:")) {
        const port = selectedTargetKey.slice(4);
        if (usbKeyboards.some((d) => d.port === port)) {
          return { transport: "usb", id: port };
        }
      } else if (selectedTargetKey.startsWith("ble:")) {
        const id = selectedTargetKey.slice(4);
        if (bleKeyboards.some((d) => d.id === id)) {
          return { transport: "ble", id };
        }
      }
    }
    if (usbKeyboards.length === 1) {
      return { transport: "usb", id: usbKeyboards[0].port };
    }
    if (usbKeyboards.length > 1) {
      return { transport: "usb", id: usbKeyboards[0].port };
    }
    if (bleKeyboards.length >= 1) {
      return { transport: "ble", id: bleKeyboards[0].id };
    }
    return null;
  }, [bleKeyboards, selectedTargetKey, usbKeyboards]);

  const usbConfigPort = useMemo<string | null>(() => {
    if (resolvedTarget?.transport === "usb") {
      return resolvedTarget.id;
    }
    if (usbKeyboards.length === 1) {
      return usbKeyboards[0].port;
    }
    return null;
  }, [resolvedTarget, usbKeyboards]);

  const overviewQuery = useQuery({
    ...deviceOverviewQueryOptions(resolvedTarget),
    enabled: desktopReady && Boolean(resolvedTarget),
  });

  const capabilities = useMemo<CapabilityFlags>(() => {
    if (!overviewQuery.data) {
      return DISCONNECTED_CAPABILITIES;
    }
    if (overviewQuery.data.v3Supported && overviewQuery.data.info) {
      return overviewQuery.data.info.capabilities;
    }
    return LEGACY_V2_CAPABILITIES;
  }, [overviewQuery.data]);

  const rescanTargets = useCallback(async () => {
    if (!desktopReady) return;
    await queryClient.invalidateQueries({ queryKey: discoveredTargetsQueryKey });
    const fresh = await targetsQuery.refetch();
    const nextUsb = (fresh.data?.usbDevices ?? []).filter((d) => d.role === "keyboard");
    const nextBle = fresh.data?.bleDevices ?? [];

    let targetToProbe: ConnectionTarget | null = null;
    if (selectedTargetKey.startsWith("usb:")) {
      const port = selectedTargetKey.slice(4);
      if (nextUsb.some((d) => d.port === port)) targetToProbe = { transport: "usb", id: port };
    } else if (selectedTargetKey.startsWith("ble:")) {
      const id = selectedTargetKey.slice(4);
      if (nextBle.some((d) => d.id === id)) targetToProbe = { transport: "ble", id };
    }
    if (!targetToProbe) {
      if (nextUsb.length > 0) targetToProbe = { transport: "usb", id: nextUsb[0].port };
      else if (nextBle.length > 0) targetToProbe = { transport: "ble", id: nextBle[0].id };
    }

    if (targetToProbe) {
      await queryClient.invalidateQueries({
        queryKey: deviceOverviewQueryKey(targetToProbe),
      });
      await queryClient.fetchQuery(deviceOverviewQueryOptions(targetToProbe));
    }
  }, [desktopReady, queryClient, selectedTargetKey, targetsQuery]);

  const refreshRuntimeSnapshot = useCallback(async () => {
    if (!desktopReady || !resolvedTarget) return;
    const currentOverview = overviewQuery.data;
    if (!currentOverview || !currentOverview.v3Supported) {
      await overviewQuery.refetch();
      return;
    }
    const fresh = await refreshV3StatusAndBattery(resolvedTarget);
    queryClient.setQueryData<DeviceOverviewSnapshot>(
      deviceOverviewQueryKey(resolvedTarget),
      (prev) =>
        prev
          ? {
              ...prev,
              status: fresh.status,
              battery: fresh.battery,
            }
          : prev
    );
  }, [desktopReady, overviewQuery, queryClient, resolvedTarget]);

  const effectiveSelectedKey = useMemo(() => {
    if (selectedTargetKey === "auto") return "auto";
    if (resolvedTarget && encodeTargetKey(resolvedTarget) === selectedTargetKey) {
      return selectedTargetKey;
    }
    return "auto";
  }, [resolvedTarget, selectedTargetKey]);

  const value = useMemo<DeviceConnectionContextValue>(
    () => ({
      desktopReady,
      usbKeyboards,
      usbReceivers,
      bleKeyboards,
      selectedTargetKey: effectiveSelectedKey,
      setSelectedTargetKey,
      resolvedTarget,
      usbConfigPort,
      targetsLoading: targetsQuery.isFetching,
      targetsError: targetsQuery.error instanceof Error ? targetsQuery.error.message : undefined,
      overview: overviewQuery.data,
      overviewLoading: overviewQuery.isFetching,
      overviewError: overviewQuery.error instanceof Error ? overviewQuery.error.message : undefined,
      capabilities,
      rescanTargets,
      refreshRuntimeSnapshot,
    }),
    [
      bleKeyboards,
      capabilities,
      desktopReady,
      effectiveSelectedKey,
      overviewQuery.data,
      overviewQuery.error,
      overviewQuery.isFetching,
      refreshRuntimeSnapshot,
      rescanTargets,
      resolvedTarget,
      targetsQuery.error,
      targetsQuery.isFetching,
      usbConfigPort,
      usbKeyboards,
      usbReceivers,
    ]
  );

  return (
    <DeviceConnectionContext.Provider value={value}>{children}</DeviceConnectionContext.Provider>
  );
}

export function useDeviceConnection(): DeviceConnectionContextValue {
  const ctx = useContext(DeviceConnectionContext);
  if (!ctx) {
    throw new Error("useDeviceConnection 必须在 DeviceConnectionProvider 内部调用");
  }
  return ctx;
}
