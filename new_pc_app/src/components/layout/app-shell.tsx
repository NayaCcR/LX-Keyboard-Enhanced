import React, { useEffect, useMemo } from "react";
import { Link, useLocation, useNavigate } from "@tanstack/react-router";
import {
  AppShell,
  Badge,
  Button,
  SelectMenu,
  ThemePopover,
  type AppShellLayoutMode,
  type AppShellNavGroup,
  type AppShellPaneRenderProps,
  type DeckWorkspaceLabels,
  type SelectMenuOption,
  type ThemePopoverLabels,
} from "@nayaccr/ui";
import {
  Activity,
  Bluetooth,
  Cable,
  Disc3,
  HardDriveDownload,
  Keyboard,
  Magnet,
  RefreshCw,
  Settings2,
  SlidersHorizontal,
  Sparkles,
} from "lucide-react";
import { MagneticSnapOverlay } from "@/components/keypad/magnetic-snap-overlay";
import { SettingsSheet } from "@/components/layout/settings-sheet";
import { SiteFooter } from "@/components/layout/site-footer";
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

const DECK_LABELS: DeckWorkspaceLabels = {
  defaultSpaceName: (index) => `工作区 ${index}`,
  newSpace: "新建工作区",
  renameSpace: "重命名工作区",
  closeSpace: "关闭工作区",
  windowManager: "窗口管理",
  windowManagerEmpty: "暂无已打开窗口",
  tileWindows: "平铺窗口",
  minimizeAll: "全部最小化",
  closeAllWindows: "关闭全部窗口",
  newTab: "新建标签页",
  closeTab: "关闭标签页",
  splitSideBySide: "左右分屏",
  exitSplit: "退出分屏",
  detachTabToWindow: "拆分为独立窗口",
  closeSplitPane: "关闭分栏",
  moveToSpace: "移动到工作区",
  focusWindow: "置顶窗口",
  minimizeWindow: "最小化",
  restoreWindow: "还原窗口",
  maximizeWindow: "最大化",
  unmaximizeWindow: "退出最大化",
  closeWindow: "关闭窗口",
  backHistory: "后退",
  forwardHistory: "前进",
  switchRoute: "切换功能页",
  openInNewWindow: "在新窗口打开",
  openInWindowTab: "在当前窗口新建标签页",
  blankCanvasHint: "从下方 Dock 或目录选择任意工作台页面即可开启多窗口协同视图。",
};

export function DesktopShell({
  children,
  renderPane,
}: {
  children: React.ReactNode;
  renderPane?: (props: AppShellPaneRenderProps) => React.ReactNode;
}) {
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

  // Footer-aware Dock elevation (matching NyaGallery):
  // Footer stays flush at the very bottom; Dock floats at 22px while scrolling
  // and rises cleanly to rest 16px above the footer's top border whenever the footer enters view.
  useEffect(() => {
    if (typeof window === "undefined") return undefined;
    const baseBottom = 22;
    let raf = 0;

    const update = () => {
      raf = 0;
      const shellEl = document.querySelector<HTMLElement>(".nya-dock-shell");
      if (!shellEl) return;

      const bar = shellEl.querySelector<HTMLElement>(".nya-shell-dock-bar");
      const footerWrap = shellEl.querySelector<HTMLElement>(".nya-dock-footer");
      const dockH = bar ? Math.round(bar.getBoundingClientRect().height) : 54;
      shellEl.style.setProperty("--lx-dock-height", `${dockH}px`);

      if (!footerWrap) {
        shellEl.style.setProperty("--lx-dock-bottom", `${baseBottom}px`);
        return;
      }

      const vh = window.innerHeight;
      const footerRect = footerWrap.getBoundingClientRect();
      const footerIntrusion = Math.max(0, vh - footerRect.top);
      const liftedBottom =
        footerIntrusion > 0
          ? Math.max(baseBottom, Math.ceil(footerIntrusion + 16))
          : baseBottom;
      shellEl.style.setProperty("--lx-dock-bottom", `${liftedBottom}px`);
    };

    const schedule = () => {
      if (!raf) raf = window.requestAnimationFrame(update);
    };

    update();
    window.addEventListener("scroll", schedule, { passive: true });
    window.addEventListener("resize", schedule, { passive: true });

    let ro: ResizeObserver | null = null;
    const observeTargets = () => {
      if (typeof ResizeObserver === "undefined") return;
      ro?.disconnect();
      ro = new ResizeObserver(schedule);
      const shellEl = document.querySelector<HTMLElement>(".nya-dock-shell");
      const bar = shellEl?.querySelector<HTMLElement>(".nya-shell-dock-bar");
      const footerWrap = shellEl?.querySelector<HTMLElement>(".nya-dock-footer");
      if (bar) ro.observe(bar);
      if (footerWrap) ro.observe(footerWrap);
      if (document.body) ro.observe(document.body);
    };
    observeTargets();

    let mo: MutationObserver | null = null;
    const shellRoot = document.querySelector<HTMLElement>(".nya-dock-shell");
    if (typeof MutationObserver !== "undefined" && shellRoot) {
      mo = new MutationObserver(() => {
        observeTargets();
        schedule();
      });
      mo.observe(shellRoot, { childList: true, attributes: true, attributeFilter: ["data-nya-dock-rows", "data-nya-dock-overflow", "class"] });
    }

    return () => {
      if (raf) window.cancelAnimationFrame(raf);
      window.removeEventListener("scroll", schedule);
      window.removeEventListener("resize", schedule);
      ro?.disconnect();
      mo?.disconnect();
    };
  }, [location.pathname, overview?.info?.fwVersion, hardwareAttached, resolvedTarget?.id]);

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
            href: "/keymap",
            label: "可视化改键",
            description:
              "1:1 全键盘 80 键 4 层实时可视化改键、16 组文本宏、自定义双键与前额触摸条横滑手势配置",
            icon: <Keyboard className="h-4 w-4" />,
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
            label: hardwareAttached
              ? `磁吸${effectiveModule === "matrix" ? "轴座" : "副屏"}`
              : "磁吸副屏",
            description:
              "管理 ESP32-P4 + C6 模块化磁吸小键盘：5 寸触控副屏 / 机械轴座热更换、RGB565 壁纸、可视化宏与无线 USB HUB",
            icon: <Magnet className="h-4 w-4" />,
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
      renderPane={renderPane}
      deckLabels={DECK_LABELS}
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
      footer={<SiteFooter />}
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
