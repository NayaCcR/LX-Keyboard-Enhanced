import React, { useMemo } from "react";
import { Link, useLocation, useNavigate } from "@tanstack/react-router";
import {
  AppShell,
  Badge,
  Button,
  SelectMenu,
  ThemePopover,
  type AppShellLayoutMode,
  type AppShellNavGroup,
  type SelectMenuOption,
  type ThemePopoverLabels,
} from "@nayaccr/ui";
import {
  Activity,
  Bluetooth,
  Cable,
  Disc3,
  HardDriveDownload,
  Magnet,
  RefreshCw,
  Settings2,
  SlidersHorizontal,
  Sparkles,
} from "lucide-react";
import { MagneticSnapOverlay } from "@/components/keypad/magnetic-snap-overlay";
import { SettingsSheet } from "@/components/layout/settings-sheet";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { useKeypadHub } from "@/components/providers/keypad-provider";
import { useAppPreferences } from "@/components/providers/preferences-provider";

const ALLOWED_LAYOUTS: ReadonlyArray<AppShellLayoutMode> = ["dock"];

const THEME_LABELS: ThemePopoverLabels = {
  trigger: "外观与主题配色",
  modeSection: "外观模式",
  paletteSection: "主题配色",
  modes: { light: "浅色", dark: "深色", system: "跟随系统" },
  accents: {
    cyan: "冰川青",
    rose: "樱花粉",
    violet: "星云紫",
    emerald: "森系绿",
    amber: "琥珀金",
    graphite: "石墨灰",
  },
};

export function DesktopShell({ children }: { children: React.ReactNode }) {
  const location = useLocation();
  const navigate = useNavigate();
  const {
    usbKeyboards,
    bleKeyboards,
    selectedTargetKey,
    setSelectedTargetKey,
    resolvedTarget,
    overview,
    targetsLoading,
    overviewLoading,
    rescanTargets,
  } = useDeviceConnection();
  const { developerMode, openSettings } = useAppPreferences();
  const { hardwareAttached, effectiveModule } = useKeypadHub();

  const navGroups = useMemo<AppShellNavGroup[]>(
    () => [
      {
        id: "lx-workbench",
        label: "键盘工作台",
        items: [
          {
            href: "/",
            label: "总览与电量",
            description: "硬件版本、能力位矩阵、实时电池采样与链路运行态",
            icon: <Activity className="h-4 w-4" />,
            dock: true,
          },
          {
            href: "/connectivity",
            label: "模式与蓝牙",
            description: "切换输入通道与仅 CDC 策略，管理蓝牙 3 主机槽位与发射功率",
            icon: <Bluetooth className="h-4 w-4" />,
            dock: true,
          },
          {
            href: "/lighting",
            label: "灯光工作台",
            description: "键盘实例图实时预览灯效、双侧磁吸联动与写入键盘持久化",
            icon: <Sparkles className="h-4 w-4" />,
            dock: true,
          },
          {
            href: "/knob",
            label: "智能旋钮",
            description:
              "远程驱动无刷 FOC 电机物理旋转与力反馈阻尼，配置 4 组旋钮自定义键盘快捷键、媒体与滚轮预设",
            icon: <Disc3 className="h-4 w-4" />,
            dock: true,
          },
          {
            href: "/keypad",
            label: "磁吸副屏",
            description:
              "管理 ESP32-P4 + C6 模块化磁吸小键盘：5 寸触控副屏 / 机械轴座热更换、RGB565 壁纸、可视化宏与无线 USB HUB",
            icon: <Magnet className="h-4 w-4" />,
            badge: hardwareAttached ? (
              <span className="rounded-full bg-emerald-500/20 px-1.5 py-0.2 text-[10px] font-semibold text-emerald-500">
                {effectiveModule === "matrix" ? "轴座" : "副屏"}
              </span>
            ) : undefined,
            dock: true,
          },
          {
            href: "/settings",
            label: "按键与电源",
            description: "配置方向簇自定义双键、空闲自动熄灯关机与低电量阈值",
            icon: <SlidersHorizontal className="h-4 w-4" />,
            dock: true,
          },
        ],
      },
      {
        id: "lx-maintenance",
        label: "固件维护与烧录",
        items: [
          {
            href: "/firmware",
            label: "固件烧录",
            description:
              "在线拉取 Releases 或自选本地镜像，一键烧录键盘、旋钮、接收器及磁吸小键盘 P4/C6",
            icon: <HardDriveDownload className="h-4 w-4" />,
            dock: true,
          },
        ],
      },
    ],
    [effectiveModule, hardwareAttached]
  );

  const targetOptions = useMemo<SelectMenuOption<string>[]>(() => {
    const totalCount = usbKeyboards.length + bleKeyboards.length;
    const autoDesc =
      totalCount === 0
        ? "未发现已连接键盘"
        : usbKeyboards.length > 0
          ? `优先 USB (${usbKeyboards[0].port})`
          : `蓝牙无线 (${bleKeyboards[0].name})`;

    const opts: SelectMenuOption<string>[] = [
      {
        value: "auto",
        label: "自动选择设备",
        description: autoDesc,
      },
    ];

    for (const usb of usbKeyboards) {
      opts.push({
        value: `usb:${usb.port}`,
        label: `USB · ${usb.port}`,
        description: usb.serial ? `SN: ${usb.serial}` : "产品 USB CDC 接口",
        icon: <Cable className="h-3.5 w-3.5 text-primary" />,
      });
    }

    for (const ble of bleKeyboards) {
      opts.push({
        value: `ble:${ble.id}`,
        label: `BLE · ${ble.name}`,
        description: ble.v3Supported ? "已连接 · 支持 LX v3 管理" : "已连接 · 未暴露 v3 特征",
        icon: <Bluetooth className="h-3.5 w-3.5 text-primary" />,
      });
    }

    return opts;
  }, [bleKeyboards, usbKeyboards]);

  const busy = targetsLoading || overviewLoading;

  const connectionBadge = useMemo(() => {
    if (!resolvedTarget) {
      return <Badge variant="outline">未连接设备</Badge>;
    }
    if (overviewLoading && !overview) {
      return <Badge variant="secondary">探测协议中…</Badge>;
    }
    if (overview?.v3Supported) {
      return (
        <Badge variant="success">
          {resolvedTarget.transport === "usb" ? `USB ${resolvedTarget.id}` : "BLE 无线"} · LX v3
        </Badge>
      );
    }
    if (overview && !overview.v3Supported) {
      return (
        <Badge variant="warning">
          {resolvedTarget.transport === "usb" ? `USB ${resolvedTarget.id}` : "BLE 无线"} · 旧版 v2
        </Badge>
      );
    }
    return (
      <Badge variant="outline">
        {resolvedTarget.transport === "usb" ? resolvedTarget.id : "BLE"}
      </Badge>
    );
  }, [overview, overviewLoading, resolvedTarget]);

  return (
    <AppShell
      branding={{
        appName: "蓝星键盘上位机",
        subtitle: "LX Keyboard · v3 控制中心",
        logoUrl: "/logo.png",
        logoFallback: "LX",
      }}
      groups={navGroups}
      pathname={location.pathname}
      defaultLayout="dock"
      allowedLayouts={ALLOWED_LAYOUTS}
      dockCompactMode="two-row"
      cursorAura={false}
      onNavigate={(href) => void navigate({ to: href as "/" })}
      renderLink={({ href, children: linkChildren, ...rest }) => (
        <Link to={href as "/"} {...rest}>
          {linkChildren}
        </Link>
      )}
      actions={
        <div className="flex min-w-0 items-center gap-1.5">
          <div className="hidden items-center md:flex">{connectionBadge}</div>
          <SelectMenu
            size="sm"
            align="end"
            ariaLabel="选择目标键盘连接通道"
            value={selectedTargetKey}
            onValueChange={setSelectedTargetKey}
            options={targetOptions}
            searchable={false}
            triggerClassName="max-w-[9.5rem] sm:max-w-[14rem]"
          />
          <Button
            type="button"
            variant="outline"
            size="sm"
            disabled={busy}
            onClick={() => void rescanTargets()}
            title="重新扫描 USB CDC 与已连接蓝牙键盘"
          >
            <RefreshCw className={`h-3.5 w-3.5 ${busy ? "animate-spin" : ""}`} />
            <span className="ml-1.5 hidden md:inline">刷新设备</span>
          </Button>
          <Button
            type="button"
            variant="outline"
            size="sm"
            onClick={openSettings}
            title="打开设置面板（固件下载源与开发者选项）"
          >
            <Settings2 className="h-3.5 w-3.5" />
            <span className="ml-1.5 hidden lg:inline">设置</span>
            {developerMode && (
              <span className="ml-1.5 rounded bg-primary/15 px-1 py-0.2 font-mono text-[10px] font-semibold text-primary">
                DEV
              </span>
            )}
          </Button>
          <div className="flex items-center rounded-xl border border-border/80 bg-muted/45 p-0.5 shadow-sm">
            <ThemePopover labels={THEME_LABELS} />
          </div>
        </div>
      }
      footer={
        <div className="mx-auto flex w-full max-w-5xl flex-wrap items-center justify-between gap-2 px-6 text-xs text-muted-foreground">
          <span>LX Keyboard Desktop v1.0.5_patch1 · LX v3 控制中心 + 纯 Rust 内置烧录</span>
          <span>
            {overview?.info
              ? `${overview.info.hwLabel} · ${overview.info.flavorLabel} · FW ${overview.info.fwVersion}`
              : "支持 USB CDC（含仅 CDC 管理模式）与 Windows 已连接蓝牙 GATT"}
          </span>
        </div>
      }
      labels={{
        workspace: "键盘工作台",
        openNavigation: "打开导航",
        closeNavigation: "关闭",
        openDirectory: "目录",
        directoryTitle: "快速跳转",
        directorySearchPlaceholder: "搜索功能页…",
        directoryEmpty: "没有匹配的页面",
        backToTop: "回到顶部",
        layoutModeLabel: "布局模式",
        layoutNames: {
          dock: "底部工作坞",
        },
      }}
    >
      {children}
      <MagneticSnapOverlay />
      <SettingsSheet />
    </AppShell>
  );
}
