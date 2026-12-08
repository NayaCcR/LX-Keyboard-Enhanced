import React, { useCallback, useEffect, useMemo, useState } from "react";
import { listen } from "@tauri-apps/api/event";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  Checkbox,
  ConfirmDialog,
  EmptyState,
  PageHeader,
  ProgressBar,
  SegmentedControl,
  SelectMenu,
  StatusBadge,
  Switch,
  Tabs,
  TabsContent,
  TabsList,
  TabsTrigger,
  useToast,
  type SegmentedOption,
  type SelectMenuOption,
} from "@nayaccr/ui";
import {
  AlertTriangle,
  CheckCircle2,
  CloudDownload,
  Cpu,
  FileArchive,
  FolderOpen,
  HardDriveDownload,
  RefreshCw,
  Settings2,
  ShieldCheck,
  Terminal,
  Zap,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import {
  RELEASE_CHANNEL_META,
  useAppPreferences,
} from "@/components/providers/preferences-provider";
import {
  DEFAULT_CHANNEL_REPOS,
  downloadReleaseFirmware,
  fetchFirmwareReleases,
  flashDeviceFirmware,
  isTauriRuntime,
  listFlashSerialPorts,
  pickLocalFirmware,
  probeFlashSerialChip,
  type DownloadProgressEvent,
  type FlashProgressEvent,
  type FlashSerialPortInfo,
  type ProbedChipInfo,
  type ReleaseChannel,
  type ReleaseListResponse,
  type ResolvedFirmwareBundle,
  type TargetBoard,
} from "@/lib/tauri";

const BOARD_OPTIONS: ReadonlyArray<SegmentedOption<TargetBoard>> = [
  { value: "keyboard", label: "蓝星键盘 (16MB)" },
  { value: "knob", label: "多媒体旋钮 (16MB)" },
  { value: "receiver", label: "无线接收器 (8MB)" },
];

const BOARD_SHORT_NAMES: Record<TargetBoard, string> = {
  keyboard: "蓝星键盘",
  knob: "多媒体旋钮",
  receiver: "无线接收器",
};

const BAUD_OPTIONS: ReadonlyArray<SelectMenuOption<string>> = [
  { value: "921600", label: "921600 bps", description: "高速烧录（CH342/CH343 推荐）" },
  { value: "460800", label: "460800 bps", description: "均衡稳定推荐档" },
  { value: "230400", label: "230400 bps", description: "中速兼容档" },
  { value: "115200", label: "115200 bps", description: "握手基准速率（线材较长时兜底）" },
];

const BOARD_WIRING_HINTS: Record<TargetBoard, string> = {
  keyboard:
    "请连接键盘独立烧录接口（板载或外接 CH342 / CH343 / 3.3V UART）；产品打字/调光 USB 口并非 ROM 下载口。",
  knob: "请使用 3.3V UART0 下载器连接旋钮下载触点（TX/RX 交叉共地）；若由键盘供电，请保持键盘开机不休眠。",
  receiver:
    "请连接接收器 UART 下载口，或按住接收器 BOOT 键插入 USB 进入 ESP32-S3 原生 ROM 下载模式。",
};

function formatBytes(bytes: number): string {
  if (bytes <= 0) return "未知大小";
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

export function FirmwarePage() {
  const { toast } = useToast();
  const desktopReady = isTauriRuntime();
  const { overview, rescanTargets } = useDeviceConnection();
  const {
    developerMode,
    firmwareChannel: channel,
    channelRepos,
    openSettings,
  } = useAppPreferences();

  // 1. 目标硬件端与固件来源页签
  const [targetBoard, setTargetBoard] = useState<TargetBoard>("keyboard");
  const [sourceTab, setSourceTab] = useState<string>("online");

  // 2. 在线 Release 拉取状态（渠道与仓库地址由设置面板统一管理）
  const [releaseLoading, setReleaseLoading] = useState(false);
  const [releaseError, setReleaseError] = useState<string | null>(null);
  const [releaseResponse, setReleaseResponse] = useState<ReleaseListResponse | null>(null);
  const [selectedTag, setSelectedTag] = useState<string>("");

  // 3. 下载与解析后的固件包（在线下载与本地自选共用同一结构）
  const [downloadingAsset, setDownloadingAsset] = useState<string | null>(null);
  const [downloadProgress, setDownloadProgress] = useState<DownloadProgressEvent | null>(null);
  const [bundle, setBundle] = useState<ResolvedFirmwareBundle | null>(null);
  const [flashMode, setFlashMode] = useState<"upgrade" | "full">("upgrade");
  const [eraseAllFirst, setEraseAllFirst] = useState(false);

  // 4. 烧录串口、芯片探测与烧录进度
  const [ports, setPorts] = useState<FlashSerialPortInfo[]>([]);
  const [portsLoading, setPortsLoading] = useState(false);
  const [selectedPort, setSelectedPort] = useState<string>("");
  const [baud, setBaud] = useState<string>("460800");
  const [manualBootMode, setManualBootMode] = useState(false);
  const [probingChip, setProbingChip] = useState(false);
  const [probedChip, setProbedChip] = useState<ProbedChipInfo | null>(null);

  const [confirmFlashOpen, setConfirmFlashOpen] = useState(false);
  const [flashing, setFlashing] = useState(false);
  const [flashProgress, setFlashProgress] = useState<FlashProgressEvent | null>(null);
  const [flashLogs, setFlashLogs] = useState<string[]>([]);

  useEffect(() => {
    if (!developerMode) {
      setManualBootMode(false);
      setEraseAllFirst(false);
      setBaud("460800");
    }
  }, [developerMode]);

  // 订阅后端下载进度与烧录进度实时事件
  useEffect(() => {
    if (!desktopReady) return;
    let unlistenDownload: (() => void) | undefined;
    let unlistenFlash: (() => void) | undefined;

    void listen<DownloadProgressEvent>("lx://firmware-download-progress", (ev) => {
      setDownloadProgress(ev.payload);
    }).then((fn) => {
      unlistenDownload = fn;
    });

    void listen<FlashProgressEvent>("lx://firmware-flash-progress", (ev) => {
      setFlashProgress(ev.payload);
      if (ev.payload.logLine) {
        const line = ev.payload.logLine;
        setFlashLogs((prev) => [...prev.slice(-120), line]);
      }
    }).then((fn) => {
      unlistenFlash = fn;
    });

    return () => {
      unlistenDownload?.();
      unlistenFlash?.();
    };
  }, [desktopReady]);

  // 刷新烧录串口列表
  const refreshPorts = useCallback(async () => {
    if (!desktopReady) return;
    setPortsLoading(true);
    try {
      const list = await listFlashSerialPorts();
      setPorts(list);
      setSelectedPort((prev) => {
        if (prev && list.some((p) => p.port === prev && !p.isProductCdc)) {
          return prev;
        }
        const preferred = list.find((p) => p.isLikelyFlashPort && !p.isProductCdc);
        if (preferred) return preferred.port;
        const firstNonProduct = list.find((p) => !p.isProductCdc);
        return firstNonProduct ? firstNonProduct.port : "";
      });
    } catch (err) {
      toast({
        title: "扫描串口失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setPortsLoading(false);
    }
  }, [desktopReady, toast]);

  useEffect(() => {
    void refreshPorts();
  }, [refreshPorts]);

  // 拉取当前渠道的 Releases
  const handleFetchReleases = useCallback(
    async (ch: ReleaseChannel, repoVal: string) => {
      if (!desktopReady) return;
      if (!repoVal.trim() && !DEFAULT_CHANNEL_REPOS[ch]) {
        setReleaseResponse({
          channel: ch,
          repo: "",
          configured: false,
          releases: [],
        });
        setReleaseError(null);
        return;
      }

      setReleaseLoading(true);
      setReleaseError(null);
      try {
        const res = await fetchFirmwareReleases({
          channel: ch,
          repo: repoVal.trim() || null,
        });
        setReleaseResponse(res);
        if (res.releases.length > 0) {
          setSelectedTag(res.releases[0].tagName);
        } else {
          setSelectedTag("");
        }
      } catch (err) {
        setReleaseError(err instanceof Error ? err.message : String(err));
        setReleaseResponse(null);
      } finally {
        setReleaseLoading(false);
      }
    },
    [desktopReady]
  );

  // 设置面板中切换渠道或仓库地址时自动同步拉取
  const activeRepoValue = channelRepos[channel];
  useEffect(() => {
    if (!desktopReady) return;
    if (!activeRepoValue.trim() && !DEFAULT_CHANNEL_REPOS[channel]) {
      setReleaseResponse({
        channel,
        repo: "",
        configured: false,
        releases: [],
      });
      setReleaseError(null);
      return;
    }
    void handleFetchReleases(channel, activeRepoValue);
  }, [activeRepoValue, channel, desktopReady, handleFetchReleases]);

  // 当载入新的固件包或切换目标板时，自动选择最安全的可用烧录模式
  const activeBoardPlan = useMemo(
    () => bundle?.boards.find((b) => b.board === targetBoard) ?? null,
    [bundle, targetBoard]
  );

  useEffect(() => {
    if (!activeBoardPlan) return;
    if (activeBoardPlan.supportsUpgradeOnly) {
      setFlashMode("upgrade");
      setEraseAllFirst(false);
    } else if (activeBoardPlan.supportsFullFlash) {
      setFlashMode("full");
    }
  }, [activeBoardPlan]);

  // 在线下载选中的固件包附件
  const handleDownloadAsset = async (
    assetName: string,
    downloadUrl: string,
    sha256Hint: string | null
  ) => {
    setDownloadingAsset(assetName);
    setDownloadProgress({
      phase: "connecting",
      percent: 0,
      downloadedBytes: 0,
      totalBytes: null,
      message: `准备下载 ${assetName}…`,
    });
    try {
      const loaded = await downloadReleaseFirmware({
        assetName,
        downloadUrl,
        expectedSha256: sha256Hint,
      });
      setBundle(loaded);
      // 若包内仅包含单一目标板，自动切过去方便操作
      if (loaded.boards.length === 1 && loaded.boards[0].board !== targetBoard) {
        setTargetBoard(loaded.boards[0].board);
      }
      toast({
        title: "固件包已下载并通过结构校验",
        description: `${loaded.sourceLabel}（包含 ${loaded.boards.map((b) => b.boardLabel).join(" / ")}）`,
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "下载或解析固件包失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setDownloadingAsset(null);
    }
  };

  // 本地选择 .zip / .bin
  const handlePickLocal = async () => {
    try {
      const loaded = await pickLocalFirmware();
      if (!loaded) return;
      setBundle(loaded);
      if (loaded.boards.length === 1 && loaded.boards[0].board !== targetBoard) {
        setTargetBoard(loaded.boards[0].board);
      }
      toast({
        title: "已载入本地固件",
        description: loaded.sourceLabel,
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "解析本地固件失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    }
  };

  // 非破坏性探测芯片信息
  const handleProbeChip = async () => {
    if (!selectedPort) return;
    setProbingChip(true);
    setProbedChip(null);
    try {
      const info = await probeFlashSerialChip({
        port: selectedPort,
        manualBootMode,
      });
      setProbedChip(info);
      toast({
        title: `芯片连接成功：${info.chip} (${info.flashSizeLabel})`,
        description: info.macAddress ? `MAC: ${info.macAddress}` : `端口 ${info.port}`,
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "芯片握手检测失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setProbingChip(false);
    }
  };

  const activeSegments = useMemo(() => {
    if (!activeBoardPlan) return [];
    return flashMode === "upgrade"
      ? activeBoardPlan.upgradeSegments
      : activeBoardPlan.fullSegments;
  }, [activeBoardPlan, flashMode]);

  const totalFlashBytes = useMemo(
    () => activeSegments.reduce((acc, s) => acc + s.size, 0),
    [activeSegments]
  );

  // 执行正式烧录（经 ConfirmDialog 二次确认后触发）
  const handleExecuteFlash = async () => {
    if (!selectedPort || activeSegments.length === 0) return;
    setConfirmFlashOpen(false);
    setFlashing(true);
    setFlashLogs([
      `[START] 目标设备=${targetBoard} | 端口=${selectedPort} | 波特率=${baud} | 模式=${
        flashMode === "upgrade" ? "仅升级主程序(保留配置)" : "全量烧录"
      }`,
    ]);
    setFlashProgress({
      phase: "connecting",
      overallPercent: 1,
      segmentIndex: 0,
      segmentCount: activeSegments.length,
      currentAddrHex: "0x0",
      message: "正在准备烧录任务…",
      logLine: null,
    });

    try {
      const res = await flashDeviceFirmware({
        port: selectedPort,
        baud: Number(baud),
        targetBoard,
        manualBootMode,
        eraseAllFirst: flashMode === "full" && eraseAllFirst,
        segments: activeSegments.map((s) => ({
          offset: s.offset,
          fileName: s.fileName,
          filePath: s.filePath,
          expectedSha256: s.sha256,
        })),
      });

      toast({
        title: "固件烧录与 MD5 校验成功！",
        description: `${res.chip} (${res.flashSizeLabel}) · 共写入 ${res.segmentsWritten} 个分区 (${formatBytes(
          res.totalBytes
        )})`,
        variant: "success",
      });

      // 烧录重启后延迟刷新一次设备连接状态
      window.setTimeout(() => {
        void rescanTargets();
      }, 2200);
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      setFlashLogs((prev) => [...prev, `[ERROR] ${msg}`]);
      setFlashProgress((prev) =>
        prev
          ? {
              ...prev,
              phase: "error",
              message: msg,
            }
          : null
      );
      toast({
        title: "烧录未完成",
        description: msg,
        variant: "error",
      });
    } finally {
      setFlashing(false);
    }
  };

  const selectedRelease = useMemo(
    () =>
      releaseResponse?.releases.find((r) => r.tagName === selectedTag) ??
      releaseResponse?.releases[0] ??
      null,
    [releaseResponse, selectedTag]
  );

  const releaseSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      (releaseResponse?.releases ?? []).map((rel, idx) => ({
        value: rel.tagName,
        label: `${rel.name || rel.tagName}${idx === 0 ? " (最新)" : ""}${
          rel.prerelease ? " [预发布]" : ""
        }`,
        description: rel.publishedAt
          ? `${rel.tagName} · ${rel.publishedAt.slice(0, 10)}`
          : rel.tagName,
      })),
    [releaseResponse]
  );

  const portSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      ports.map((p) => ({
        value: p.port,
        label: p.isLikelyFlashPort
          ? `${p.port} · ${p.bridgeLabel} [推荐]`
          : `${p.port} · ${p.bridgeLabel}`,
        description: p.isProductCdc
          ? "产品运行态 USB 配置口，不可用于 ROM 烧录"
          : p.serialNumber
            ? `SN: ${p.serialNumber}`
            : p.product ?? undefined,
        disabled: p.isProductCdc,
      })),
    [ports]
  );

  return (
    <div className="mx-auto flex w-full max-w-5xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="Pure-Rust ESP32-S3 Flasher · Multi-Mirror Releases"
        title="固件获取与内置烧录中心"
        description="无需安装 Python 或外部烧录工具，支持从 GitHub / Gitee / CNB 拉取发行版固件包或自选本地镜像，一键烧录键盘、旋钮与接收器。"
        actions={
          overview?.info && (
            <Badge variant="secondary">
              当前在线键盘：v{overview.info.fwVersion} ({overview.info.flavorLabel})
            </Badge>
          )
        }
      />

      {/* 第一步：选择目标烧录设备 */}
      <Card>
        <CardHeader className="pb-3">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <div className="flex items-center gap-2">
              <Cpu className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">1. 选择目标硬件端</CardTitle>
            </div>
            <div className="flex flex-wrap items-center gap-1.5">
              <Badge variant="secondary">烧录方式：UART 串口 (SLIP)</Badge>
              <Badge variant="outline">ESP32-S3 · DIO 80MHz</Badge>
            </div>
          </div>
          <CardDescription>
            三端外围引脚与 Flash 容量不同，烧录引擎会自动核对固件内 `esp_app_desc` 工程签名与芯片物理 Flash 容量，防止跨端错刷。
          </CardDescription>
        </CardHeader>
        <CardContent className="space-y-3">
          <SegmentedControl
            fullWidth
            ariaLabel="选择烧录目标硬件"
            value={targetBoard}
            options={BOARD_OPTIONS}
            onValueChange={(val) => {
              setTargetBoard(val);
              setProbedChip(null);
            }}
          />
          <div className="rounded-xl border border-border/75 bg-muted/35 px-3.5 py-2.5 text-xs text-muted-foreground">
            {BOARD_WIRING_HINTS[targetBoard]}
          </div>
        </CardContent>
      </Card>

      {/* 第二步：获取或选择固件（在线三渠道 Releases / 本地自选） */}
      <Card>
        <CardHeader className="pb-3">
          <div className="flex items-center gap-2">
            <CloudDownload className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">2. 获取或选择固件包</CardTitle>
          </div>
          <CardDescription>
            支持多渠道在线拉取官方 Releases 压缩包（自动校验 SHA-256），也可直接选择本地编译或下载好的 `.zip` / `.bin` 固件。
          </CardDescription>
        </CardHeader>
        <CardContent>
          <Tabs value={sourceTab} onValueChange={setSourceTab}>
            <TabsList className="mb-4">
              <TabsTrigger value="online">
                <CloudDownload className="mr-1.5 h-3.5 w-3.5" />
                在线拉取 Releases
              </TabsTrigger>
              <TabsTrigger value="local">
                <FolderOpen className="mr-1.5 h-3.5 w-3.5" />
                自行选择本地固件
              </TabsTrigger>
            </TabsList>

            <TabsContent value="online" className="space-y-4">
              {/* 当前下载源状态栏（详细下载源与镜像地址在右上角「设置」中配置） */}
              <div className="flex flex-wrap items-center justify-between gap-2.5 rounded-xl border border-border/80 bg-muted/25 px-3.5 py-2.5 text-xs">
                <div className="flex flex-wrap items-center gap-2">
                  <span className="text-muted-foreground">当前下载源：</span>
                  <Badge variant="secondary">{RELEASE_CHANNEL_META[channel].shortLabel}</Badge>
                  <span className="font-mono text-foreground">
                    {activeRepoValue.trim() ||
                      DEFAULT_CHANNEL_REPOS[channel] ||
                      "未配置镜像仓库地址"}
                  </span>
                </div>
                <div className="flex items-center gap-2">
                  <Button
                    type="button"
                    variant="ghost"
                    size="sm"
                    disabled={releaseLoading || Boolean(downloadingAsset)}
                    onClick={openSettings}
                  >
                    <Settings2 className="mr-1.5 h-3.5 w-3.5" />
                    切换下载源
                  </Button>
                  <Button
                    type="button"
                    variant="outline"
                    size="sm"
                    disabled={releaseLoading || Boolean(downloadingAsset)}
                    onClick={() => void handleFetchReleases(channel, activeRepoValue)}
                  >
                    <RefreshCw
                      className={`mr-1.5 h-3.5 w-3.5 ${releaseLoading ? "animate-spin" : ""}`}
                    />
                    刷新发行版
                  </Button>
                </div>
              </div>

              {releaseLoading && (
                <EmptyState loading loadingLabel="正在从所选渠道拉取 Releases 发行版列表…" />
              )}

              {!releaseLoading && releaseError && (
                <EmptyState
                  error={releaseError}
                  retryLabel="重试拉取"
                  onRetry={() => void handleFetchReleases(channel, activeRepoValue)}
                />
              )}

              {!releaseLoading &&
                !releaseError &&
                releaseResponse &&
                !releaseResponse.configured && (
                  <div className="space-y-3 rounded-xl border border-dashed border-border bg-muted/25 p-5 text-center text-xs text-muted-foreground">
                    <p className="text-sm font-medium text-foreground">
                      {RELEASE_CHANNEL_META[channel].shortLabel} 镜像渠道尚未配置仓库地址
                    </p>
                    <p className="mx-auto max-w-lg leading-5">
                      请在右上角「设置」中填入该渠道的镜像仓库路径，或切回 GitHub 官方主仓；也可点击上方「自行选择本地固件」刷写本地文件。
                    </p>
                    <div>
                      <Button type="button" variant="outline" size="sm" onClick={openSettings}>
                        <Settings2 className="mr-1.5 h-3.5 w-3.5" />
                        打开设置配置下载源
                      </Button>
                    </div>
                  </div>
                )}

              {!releaseLoading &&
                !releaseError &&
                releaseResponse?.configured &&
                releaseResponse.releases.length === 0 && (
                  <EmptyState
                    empty
                    icon={<FileArchive className="h-7 w-7" />}
                    emptyTitle="该仓库暂无已发布的 Release 固件包"
                    emptyDescription="仓库连接正常，但尚未发布任何公开 Release；您可先切到「自行选择本地固件」载入本地编译产物。"
                  />
                )}

              {!releaseLoading &&
                !releaseError &&
                selectedRelease &&
                releaseSelectOptions.length > 0 && (
                  <div className="space-y-3 rounded-xl border border-border/80 bg-muted/20 p-4">
                    <div className="flex flex-col gap-2 sm:flex-row sm:items-center sm:justify-between">
                      <div className="flex-1">
                        <SelectMenu
                          fullWidth
                          searchable={false}
                          ariaLabel="选择固件发行版标签"
                          value={selectedRelease.tagName}
                          options={releaseSelectOptions}
                          onValueChange={setSelectedTag}
                        />
                      </div>
                      <div className="flex items-center gap-1.5">
                        <Badge variant={selectedRelease.prerelease ? "warning" : "success"}>
                          {selectedRelease.prerelease ? "预发布版本" : "正式发行版"}
                        </Badge>
                        {selectedRelease.publishedAt && (
                          <Badge variant="outline">
                            {selectedRelease.publishedAt.slice(0, 10)}
                          </Badge>
                        )}
                      </div>
                    </div>

                    {selectedRelease.body.trim() && (
                      <div className="max-h-32 overflow-y-auto whitespace-pre-wrap rounded-lg border border-border/60 bg-background/70 p-3 text-xs leading-5 text-muted-foreground">
                        {selectedRelease.body.trim()}
                      </div>
                    )}

                    <div className="space-y-2">
                      <div className="text-xs font-medium text-muted-foreground">
                        可下载的固件附件（点击下载后自动解压校验并载入下方烧录台）
                      </div>
                      {selectedRelease.assets.filter((a) => a.isFirmwareCandidate).length ===
                      0 ? (
                        <div className="rounded-lg border border-border/60 bg-background/50 p-3 text-xs text-muted-foreground">
                          此发行版下未检测到 `.zip` 固件包或 `.bin` 镜像附件。
                        </div>
                      ) : (
                        <div className="grid grid-cols-1 gap-2">
                          {selectedRelease.assets
                            .filter((a) => a.isFirmwareCandidate)
                            .map((asset) => {
                              const isDownloadingThis = downloadingAsset === asset.name;
                              return (
                                <div
                                  key={asset.name}
                                  className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-border/80 bg-background/75 px-3.5 py-2.5"
                                >
                                  <div className="min-w-0 flex-1">
                                    <div className="flex flex-wrap items-center gap-2">
                                      <span className="truncate font-mono text-xs font-semibold">
                                        {asset.name}
                                      </span>
                                      <Badge variant="outline" className="text-[10px]">
                                        {formatBytes(asset.size)}
                                      </Badge>
                                      {asset.sha256Hint && (
                                        <Badge variant="secondary" className="text-[10px]">
                                          含 SHA-256 校验
                                        </Badge>
                                      )}
                                    </div>
                                  </div>
                                  <Button
                                    type="button"
                                    size="sm"
                                    disabled={Boolean(downloadingAsset) || flashing}
                                    onClick={() =>
                                      void handleDownloadAsset(
                                        asset.name,
                                        asset.downloadUrl,
                                        asset.sha256Hint
                                      )
                                    }
                                  >
                                    <HardDriveDownload className="mr-1.5 h-3.5 w-3.5" />
                                    {isDownloadingThis ? "正在下载…" : "下载并载入"}
                                  </Button>
                                </div>
                              );
                            })}
                        </div>
                      )}
                    </div>

                    {downloadingAsset && downloadProgress && (
                      <div className="space-y-1.5 pt-1">
                        <div className="flex items-center justify-between text-xs">
                          <span className="text-foreground">{downloadProgress.message}</span>
                          <span className="font-mono text-muted-foreground">
                            {formatBytes(downloadProgress.downloadedBytes)}
                            {downloadProgress.totalBytes
                              ? ` / ${formatBytes(downloadProgress.totalBytes)}`
                              : ""}
                          </span>
                        </div>
                        <ProgressBar
                          value={downloadProgress.percent}
                          max={100}
                          variant="primary"
                          ariaLabel="固件下载进度"
                        />
                      </div>
                    )}
                  </div>
                )}
            </TabsContent>

            <TabsContent value="local" className="space-y-4">
              <div className="flex flex-col items-center justify-center gap-3 rounded-xl border border-dashed border-border bg-muted/20 p-6 text-center">
                <FolderOpen className="h-8 w-8 text-primary/80" />
                <div className="space-y-1">
                  <div className="text-sm font-semibold">选择本地固件压缩包或镜像文件</div>
                  <p className="max-w-xl text-xs leading-5 text-muted-foreground">
                    兼容：(1) 官方打包 <code>LX-Firmware*.zip</code>（含{" "}
                    <code>manifest.json</code> 与三端 <code>*-factory.bin</code>）；(2) 单一合并出厂镜像{" "}
                    <code>*-factory.bin</code>（自动映射 <code>0x0</code>）；(3) 单一主程序升级镜像{" "}
                    <code>lx_keyboard.bin</code> / <code>lx_knob_idf.bin</code> /{" "}
                    <code>lx_receiver.bin</code> / <code>cursor_keyboard.bin</code>（自动映射{" "}
                    <code>0x10000</code> 或旋钮 <code>0x20000</code>）；(4) 社区多分区 <code>.bin</code> 多选或压缩包。
                  </p>
                </div>
                <Button
                  type="button"
                  disabled={!desktopReady || flashing}
                  onClick={() => void handlePickLocal()}
                >
                  <FolderOpen className="mr-1.5 h-4 w-4" />
                  浏览选择 .zip 或 .bin 文件…
                </Button>
              </div>
            </TabsContent>
          </Tabs>
        </CardContent>
      </Card>

      {/* 第三步：已载入固件包校验结果与烧录模式（升级保留配置 vs 全量出厂） */}
      {bundle && (
        <Card className="border-primary/35">
          <CardHeader className="pb-3">
            <div className="flex flex-wrap items-center justify-between gap-2">
              <div className="flex items-center gap-2">
                <ShieldCheck className="h-4 w-4 text-emerald-500" />
                <CardTitle className="text-base">
                  3. 固件镜像解析与烧录模式：{bundle.sourceLabel}
                </CardTitle>
              </div>
              <div className="flex flex-wrap items-center gap-1.5">
                {bundle.version && <Badge variant="success">v{bundle.version}</Badge>}
                {bundle.flavor && <Badge variant="secondary">硬件分支：{bundle.flavor}</Badge>}
                {bundle.keyboardVariant && (
                  <Badge variant="outline">
                    键盘风味：{bundle.keyboardVariant === "no-voice" ? "无语音精简版" : "标准全功能版"}
                  </Badge>
                )}
                {bundle.gitRevision && (
                  <Badge variant="outline" className="font-mono">
                    {bundle.gitRevision}
                  </Badge>
                )}
              </div>
            </div>
            <CardDescription>
              已通过 ESP32-S3 镜像头签名校验；包内包含设备：
              {bundle.boards.map((b) => b.boardLabel).join("、")}。
            </CardDescription>
          </CardHeader>

          <CardContent className="space-y-4">
            {bundle.warnings.map((w) => (
              <div
                key={w}
                className="flex items-center gap-2 rounded-xl border border-amber-500/40 bg-amber-500/10 px-3 py-2 text-xs text-amber-700 dark:text-amber-300"
              >
                <AlertTriangle className="h-4 w-4 shrink-0" />
                <span>{w}</span>
              </div>
            ))}

            {!activeBoardPlan ? (
              <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-amber-500/45 bg-amber-500/10 p-3.5 text-xs text-amber-700 dark:text-amber-300">
                <span>
                  当前载入的固件包中不包含所选目标设备（
                  {BOARD_OPTIONS.find((b) => b.value === targetBoard)?.label}），仅包含：
                  {bundle.boards.map((b) => b.boardLabel).join("、")}。
                </span>
                <Button
                  type="button"
                  size="sm"
                  variant="outline"
                  onClick={() => setTargetBoard(bundle.boards[0].board)}
                >
                  切换至 {bundle.boards[0].boardLabel}
                </Button>
              </div>
            ) : (
              <>
                {/* 升级模式 vs 全量出厂模式卡片 */}
                <div className="grid grid-cols-1 gap-3 md:grid-cols-2">
                  <button
                    type="button"
                    disabled={!activeBoardPlan.supportsUpgradeOnly || flashing}
                    onClick={() => {
                      setFlashMode("upgrade");
                      setEraseAllFirst(false);
                    }}
                    className={`flex flex-col justify-between rounded-xl border p-3.5 text-left transition-colors ${
                      flashMode === "upgrade"
                        ? "border-primary bg-primary/10 shadow-sm"
                        : "border-border/80 bg-background/55 hover:bg-muted/45"
                    } ${
                      !activeBoardPlan.supportsUpgradeOnly
                        ? "cursor-not-allowed opacity-45"
                        : ""
                    }`}
                  >
                    <div>
                      <div className="flex items-center justify-between gap-2">
                        <span className="text-sm font-semibold">
                          仅升级主程序（推荐 · 保留配置）
                        </span>
                        {flashMode === "upgrade" && (
                          <CheckCircle2 className="h-4 w-4 text-primary" />
                        )}
                      </div>
                      <p className="mt-1.5 text-xs leading-5 text-muted-foreground">
                        {activeBoardPlan.supportsUpgradeOnly
                          ? `仅向 ${
                              activeBoardPlan.upgradeSegments[0]?.offsetHex ?? "0x10000"
                            } 应用分区写入新主程序，完整保留键盘/旋钮 NVS 中的蓝牙配对、Wi-Fi、小智绑定、灯光按键设置及校准数据。`
                          : "当前单文件合并镜像未附带 manifest 分段长度信息，不支持单独切分主程序，请使用全量烧录。"}
                      </p>
                    </div>
                  </button>

                  <button
                    type="button"
                    disabled={!activeBoardPlan.supportsFullFlash || flashing}
                    onClick={() => setFlashMode("full")}
                    className={`flex flex-col justify-between rounded-xl border p-3.5 text-left transition-colors ${
                      flashMode === "full"
                        ? "border-primary bg-primary/10 shadow-sm"
                        : "border-border/80 bg-background/55 hover:bg-muted/45"
                    } ${
                      !activeBoardPlan.supportsFullFlash ? "cursor-not-allowed opacity-45" : ""
                    }`}
                  >
                    <div>
                      <div className="flex items-center justify-between gap-2">
                        <span className="text-sm font-semibold">
                          全量 / 出厂烧录（完整分区）
                        </span>
                        {flashMode === "full" && (
                          <CheckCircle2 className="h-4 w-4 text-primary" />
                        )}
                      </div>
                      <p className="mt-1.5 text-xs leading-5 text-muted-foreground">
                        {activeBoardPlan.supportsFullFlash
                          ? activeBoardPlan.fullOverwritesNvs
                            ? "从 0x0 写入完整合并出厂镜像（含引导、分区表、应用与语音模型）；注意合并镜像空隙将重置设备 NVS 配置。"
                            : "按地址表写入全部已选分立分区（引导、分区表、OTA、主程序及资源模型）。"
                          : "当前仅选择了单个 0x10000 主程序文件，不含引导与分区表，仅支持升级主程序。"}
                      </p>
                    </div>
                  </button>
                </div>

                {developerMode && flashMode === "full" && activeBoardPlan.supportsFullFlash && (
                  <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-amber-500/35 bg-amber-500/5 px-3.5 py-2.5 text-xs">
                    <label className="flex cursor-pointer items-center gap-2.5">
                      <Checkbox
                        checked={eraseAllFirst}
                        disabled={flashing}
                        onChange={(e) => setEraseAllFirst(e.target.checked)}
                      />
                      <span className="font-medium text-foreground">
                        烧录前先执行整片擦除 (Erase Entire Flash)
                      </span>
                    </label>
                    <span className="text-muted-foreground">
                      全新空白板或跨分区表大版本恢复出厂时勾选；将彻底清空配对、Wi-Fi 与校准数据
                    </span>
                  </div>
                )}

                {/* 待写入分区透明清单（开发者选项开启时展示） */}
                {developerMode && (
                  <div className="overflow-x-auto rounded-xl border border-border/75 bg-muted/25">
                    <table className="w-full text-left text-xs">
                      <thead className="border-b border-border/70 bg-muted/40 text-muted-foreground">
                        <tr>
                          <th className="px-3 py-2 font-medium">Flash 偏移地址</th>
                          <th className="px-3 py-2 font-medium">镜像文件</th>
                          <th className="px-3 py-2 font-medium">大小</th>
                          <th className="px-3 py-2 font-medium">SHA-256 摘要</th>
                        </tr>
                      </thead>
                      <tbody className="divide-y divide-border/50 font-mono">
                        {activeSegments.map((seg) => (
                          <tr key={`${seg.offsetHex}-${seg.fileName}`}>
                            <td className="px-3 py-2 font-semibold text-primary">{seg.offsetHex}</td>
                            <td className="px-3 py-2">{seg.fileName}</td>
                            <td className="px-3 py-2">{formatBytes(seg.size)}</td>
                            <td className="px-3 py-2 text-muted-foreground">
                              {seg.sha256.slice(0, 16)}…
                            </td>
                          </tr>
                        ))}
                      </tbody>
                    </table>
                  </div>
                )}
              </>
            )}
          </CardContent>
        </Card>
      )}

      {/* 第四步：下载串口、芯片预检与执行烧录 */}
      <Card>
        <CardHeader className="pb-3">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <div className="flex items-center gap-2">
              <Zap className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">4. 烧录串口设置与一键刷写</CardTitle>
            </div>
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={portsLoading || flashing || probingChip}
              onClick={() => void refreshPorts()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${portsLoading ? "animate-spin" : ""}`}
              />
              刷新串口
            </Button>
          </div>
          <CardDescription>
            自动识别 CH342 / CH343 / CP210x / ESP32-S3 原生下载口，并自动锁定拦截产品运行态 USB 口以防误刷。
          </CardDescription>
        </CardHeader>

        <CardContent className="space-y-4">
          <div className="grid grid-cols-1 gap-3 md:grid-cols-12">
            <div className={`space-y-1.5 ${developerMode ? "md:col-span-6" : "md:col-span-12"}`}>
              <div className="text-xs font-medium text-muted-foreground">下载串口 (UART Download Port)</div>
              <SelectMenu
                fullWidth
                searchable={false}
                ariaLabel="选择 ESP32-S3 烧录串口"
                placeholder="未检测到可用烧录口"
                value={selectedPort}
                options={portSelectOptions}
                disabled={flashing || probingChip || portSelectOptions.length === 0}
                onValueChange={(val) => {
                  setSelectedPort(val);
                  setProbedChip(null);
                }}
              />
            </div>

            {developerMode && (
              <>
                <div className="space-y-1.5 md:col-span-3">
                  <div className="text-xs font-medium text-muted-foreground">烧录波特率</div>
                  <SelectMenu
                    fullWidth
                    searchable={false}
                    ariaLabel="选择烧录波特率"
                    value={baud}
                    options={BAUD_OPTIONS}
                    disabled={flashing || probingChip}
                    onValueChange={setBaud}
                  />
                </div>

                <div className="flex items-end md:col-span-3">
                  <label className="flex h-10 w-full items-center justify-between rounded-xl border border-border/80 bg-muted/30 px-3 text-xs">
                    <span title="板载无自动下载电路、已手动按住 BOOT 进入下载模式时开启">
                      手动 BOOT 模式
                    </span>
                    <Switch
                      size="sm"
                      checked={manualBootMode}
                      disabled={flashing || probingChip}
                      onCheckedChange={setManualBootMode}
                    />
                  </label>
                </div>
              </>
            )}
          </div>

          {probedChip && (
            <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-emerald-500/35 bg-emerald-500/10 px-3.5 py-2.5 text-xs">
              <div className="flex flex-wrap items-center gap-2">
                <StatusBadge status="healthy" label={`${probedChip.chip} (${probedChip.revision})`} />
                <span>物理 Flash：{probedChip.flashSizeLabel}</span>
                {probedChip.macAddress && (
                  <span className="font-mono">MAC：{probedChip.macAddress}</span>
                )}
                <span>晶振：{probedChip.crystal}</span>
              </div>
              {(probedChip.secureBootEnabled || probedChip.flashEncryptionEnabled) && (
                <Badge variant="destructive">已启用安全启动/加密（禁止通用烧录）</Badge>
              )}
            </div>
          )}

          <div className="flex flex-wrap items-center justify-between gap-3 border-t border-border/70 pt-3">
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={!desktopReady || !selectedPort || probingChip || flashing}
              onClick={() => void handleProbeChip()}
            >
              <Cpu className="mr-1.5 h-3.5 w-3.5" />
              {probingChip ? "正在握手读取芯片…" : "检测芯片 (不写 Flash)"}
            </Button>

            <Button
              type="button"
              disabled={
                !desktopReady ||
                !selectedPort ||
                activeSegments.length === 0 ||
                flashing ||
                probingChip
              }
              onClick={() => setConfirmFlashOpen(true)}
            >
              <Zap className="mr-1.5 h-4 w-4" />
              {flashing
                ? "正在烧录固件（请勿断开连接）…"
                : !bundle
                  ? "请先在上方载入固件包"
                  : !selectedPort
                    ? "请选择下载串口"
                    : `开始烧录至${BOARD_SHORT_NAMES[targetBoard]}`}
            </Button>
          </div>

          {/* 烧录实时总进度条（开发者选项开启时附加 espflash 终端日志） */}
          {(flashProgress || (developerMode && flashLogs.length > 0)) && (
            <div className="space-y-3 rounded-xl border border-border/80 bg-muted/25 p-4">
              {flashProgress && (
                <div className="space-y-1.5">
                  <div className="flex items-center justify-between gap-2 text-xs">
                    <span className="font-medium text-foreground">{flashProgress.message}</span>
                    <span className="font-mono text-muted-foreground">
                      {flashProgress.overallPercent}%
                    </span>
                  </div>
                  <ProgressBar
                    value={flashProgress.overallPercent}
                    max={100}
                    variant={
                      flashProgress.phase === "error"
                        ? "destructive"
                        : flashProgress.phase === "done"
                          ? "success"
                          : "primary"
                    }
                    ariaLabel="ESP32-S3 烧录进度"
                  />
                </div>
              )}

              {developerMode && flashLogs.length > 0 && (
                <div className="space-y-1.5 rounded-xl bg-slate-950 p-3 text-slate-100">
                  <div className="flex items-center gap-1.5 text-[11px] text-slate-400">
                    <Terminal className="h-3.5 w-3.5" />
                    <span>开发者选项 · espflash 实时校验日志</span>
                  </div>
                  <div className="max-h-44 overflow-y-auto rounded-lg bg-black/50 p-2.5 font-mono text-[11px] leading-5 text-slate-300">
                    {flashLogs.map((line, i) => (
                      <div key={`${i}-${line}`}>{line}</div>
                    ))}
                  </div>
                </div>
              )}
            </div>
          )}
        </CardContent>
      </Card>

      {/* 烧录前强制二次确认对话框 */}
      <ConfirmDialog
        open={confirmFlashOpen}
        onOpenChange={setConfirmFlashOpen}
        variant={
          flashMode === "full" && (eraseAllFirst || activeBoardPlan?.fullOverwritesNvs)
            ? "destructive"
            : "default"
        }
        title={`确认向【${
          BOARD_OPTIONS.find((b) => b.value === targetBoard)?.label
        }】烧录固件？`}
        description={
          <div className="space-y-2 text-xs leading-5">
            <div>
              • <strong>目标串口与速率</strong>：{selectedPort} @ {baud} bps
              {manualBootMode ? "（手动 BOOT 模式）" : "（自动复位进下载模式）"}
            </div>
            <div>
              • <strong>固件来源</strong>：{bundle?.sourceLabel}（共 {activeSegments.length}{" "}
              个分区，{formatBytes(totalFlashBytes)}）
            </div>
            <div>
              • <strong>配置数据影响</strong>：
              {flashMode === "upgrade" ? (
                <span className="text-emerald-600 dark:text-emerald-400">
                  仅更新 0x10000 主程序分区，保留设备原有配对、Wi-Fi、小智与灯光按键设置。
                </span>
              ) : eraseAllFirst || activeBoardPlan?.fullOverwritesNvs ? (
                <span className="font-semibold text-destructive">
                  全量出厂烧录将清除或覆盖设备上的配对记录、Wi-Fi 凭据、灯光按键设置及旋钮校准数据！
                </span>
              ) : (
                <span>按分立地址写入全部分区，未勾选整片擦除。</span>
              )}
            </div>
            <div>烧录期间请保持供电稳定，切勿拔下数据线或关闭电源。</div>
          </div>
        }
        confirmLabel={
          flashMode === "full" && eraseAllFirst ? "确认擦除并全量烧录" : "确认开始烧录"
        }
        cancelLabel="取消"
        closeLabel="关闭"
        loading={flashing}
        onConfirm={handleExecuteFlash}
      />
    </div>
  );
}
