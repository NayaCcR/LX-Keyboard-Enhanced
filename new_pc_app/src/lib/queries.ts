import { QueryClient, queryOptions } from "@tanstack/react-query";
import {
  discoverTargets,
  probeDeviceOverview,
  readBatteryPalette,
  readCustomKeys,
  readKeyboardLighting,
  readPowerSettings,
  readV3BleStatus,
  readV3NotifyConfig,
  readV3WifiStatus,
  type ConnectionTarget,
} from "@/lib/tauri";

export function createAppQueryClient() {
  return new QueryClient({
    defaultOptions: {
      queries: {
        // 硬件总线不能因窗口失焦/获焦自动抢占串口或蓝牙会话。
        refetchOnWindowFocus: false,
        refetchOnReconnect: false,
        retry: false,
        staleTime: 15_000,
      },
      mutations: {
        retry: false,
      },
    },
  });
}

export function targetKey(target?: ConnectionTarget | null): string {
  return target ? `${target.transport}:${target.id}` : "none";
}

export const discoveredTargetsQueryKey = ["lx", "targets"] as const;

export function discoveredTargetsQueryOptions() {
  return queryOptions({
    queryKey: discoveredTargetsQueryKey,
    queryFn: discoverTargets,
  });
}

export function deviceOverviewQueryKey(target?: ConnectionTarget | null) {
  return ["lx", "overview", targetKey(target)] as const;
}

export function deviceOverviewQueryOptions(target?: ConnectionTarget | null) {
  return queryOptions({
    queryKey: deviceOverviewQueryKey(target),
    queryFn: () => probeDeviceOverview(target),
    enabled: Boolean(target),
  });
}

export function bleStatusQueryKey(target?: ConnectionTarget | null) {
  return ["lx", "ble-status", targetKey(target)] as const;
}

export function bleStatusQueryOptions(target?: ConnectionTarget | null, enabled = true) {
  return queryOptions({
    queryKey: bleStatusQueryKey(target),
    queryFn: () => readV3BleStatus(target),
    enabled: Boolean(target) && enabled,
  });
}

export function lightingStateQueryKey(port?: string | null) {
  return ["lx", "lighting", port ?? "none"] as const;
}

export function lightingStateQueryOptions(port?: string | null, enabled = true) {
  return queryOptions({
    queryKey: lightingStateQueryKey(port),
    queryFn: () => readKeyboardLighting(port),
    enabled: Boolean(port) && enabled,
  });
}

export function customKeysQueryKey(port?: string | null) {
  return ["lx", "custom-keys", port ?? "none"] as const;
}

export function customKeysQueryOptions(port?: string | null, enabled = true) {
  return queryOptions({
    queryKey: customKeysQueryKey(port),
    queryFn: () => readCustomKeys(port),
    enabled: Boolean(port) && enabled,
  });
}

export function powerSettingsQueryKey(port?: string | null) {
  return ["lx", "power-settings", port ?? "none"] as const;
}

export function powerSettingsQueryOptions(port?: string | null, enabled = true) {
  return queryOptions({
    queryKey: powerSettingsQueryKey(port),
    queryFn: () => readPowerSettings(port),
    enabled: Boolean(port) && enabled,
  });
}

export function batteryPaletteQueryKey(port?: string | null) {
  return ["lx", "battery-palette", port ?? "none"] as const;
}

export function batteryPaletteQueryOptions(port?: string | null, enabled = true) {
  return queryOptions({
    queryKey: batteryPaletteQueryKey(port),
    queryFn: () => readBatteryPalette(port),
    enabled: Boolean(port) && enabled,
  });
}

export function wifiStatusQueryKey(target?: ConnectionTarget | null) {
  return ["lx", "wifi-status", targetKey(target)] as const;
}

export function wifiStatusQueryOptions(target?: ConnectionTarget | null, enabled = true) {
  return queryOptions({
    queryKey: wifiStatusQueryKey(target),
    queryFn: () => readV3WifiStatus(target),
    enabled: Boolean(target) && enabled,
  });
}

export function notifyConfigQueryKey(target?: ConnectionTarget | null) {
  return ["lx", "notify-config", targetKey(target)] as const;
}

export function notifyConfigQueryOptions(target?: ConnectionTarget | null, enabled = true) {
  return queryOptions({
    queryKey: notifyConfigQueryKey(target),
    queryFn: () => readV3NotifyConfig(target),
    enabled: Boolean(target) && enabled,
  });
}
