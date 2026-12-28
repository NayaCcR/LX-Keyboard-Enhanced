import React, { useCallback, useEffect, useMemo, useRef, useState } from "react";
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
  Copy,
  Cpu,
  FileArchive,
  FolderOpen,
  HardDriveDownload,
  RefreshCw,
  Settings2,
  ShieldCheck,
  Terminal,
  Trash2,
  Zap,
} from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { WirelessOtaCard } from "@/components/firmware/wireless-ota-card";
import {
  ReleaseNotesMarkdown,
  extractReleaseNotesForBoard,
} from "@/components/firmware/release-notes-markdown";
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
  type ReleaseAssetInfo,
  type ReleaseChannel,
  type ReleaseListResponse,
  type ResolvedFirmwareBundle,
  type TargetBoard,
} from "@/lib/tauri";

const BOARD_OPTIONS: ReadonlyArray<SegmentedOption<TargetBoard>> = [
  { value: "keyboard", label: "蓝星键盘 (S3·16MB)" },
  { value: "knob", label: "多媒体旋钮 (S3·16MB)" },
  { value: "receiver", label: "无线接收器 (S3·8MB)" },
  { value: "keypad", label: "磁吸小键盘 (P4·16MB)" },
  { value: "keypad_c6", label: "小键盘无线 (C6·4MB)" },
];

const BOARD_SHORT_NAMES: Record<TargetBoard, string> = {
  keyboard: "蓝星键盘",
  knob: "多媒体旋钮",
  receiver: "无线接收器",
  keypad: "磁吸小键盘主控 (ESP32-P4)",
  keypad_c6: "小键盘无线协处理器 (ESP32-C6)",
};

const BOARD_CHIP_LABELS: Record<TargetBoard, string> = {
  keyboard: "ESP32-S3 · DIO 80MHz",
  knob: "ESP32-S3 · DIO 80MHz",
  receiver: "ESP32-S3 · DIO 80MHz",
  keypad: "ESP32-P4 · DIO 80MHz",
  keypad_c6: "ESP32-C6 · DIO 80MHz",
};

const BAUD_OPTIONS: ReadonlyArray<SelectMenuOption<string>> = [
  { value: "921600", label: "921600 bps", description: "高速烧录（CH342/CH343 推荐）" },
  { value: "460800", label: "460800 bps", description: "均衡稳定推荐档" },
  { value: "230400", label: "230400 bps", description: "中速兼容档" },
  { value: "115200", label: "115200 bps", description: "握手基准速率（线材较长时兜底）" },
];

const BOARD_WIRING_HINTS: Record<TargetBoard, string> = {
  keyboard:
    "请连接键盘独立烧录接口（双通道 CH342 中 USB-Enhanced-SERIAL-A 一般用于烧录键盘）；产品打字/调光 USB 口并非 ROM 下载口。",
  knob: "请连接旋钮烧录串口（双通道 CH342 中 USB-Enhanced-SERIAL-B 一般用于烧录旋钮，或外接 3.3V UART0）；若由键盘供电，请保持键盘开机不休眠。",
  receiver:
    "请连接接收器 UART 下载口，或按住接收器 BOOT 键插入 USB 进入 ESP32-S3 原生 ROM 下载模式。",
  keypad:
    "请连接磁吸小键盘板载 CH342F 调试/下载口（P4 UART0 GPIO37/38）或 P4 原生 USB-JTAG 下载口；仅升级主程序 (0x10000) 时会完整保留 0x410000 处的副屏壁纸与宏配置。",
  keypad_c6:
    "请连接小键盘板上 ESP32-C6 协处理器下载口（刷写 ESP-Hosted SDIO 从机固件 network_adapter.bin）；日常仅修改 P4 功能时无需重刷 C6。",
};

function detectCh342Channel(p: FlashSerialPortInfo): "A" | "B" | null {
  const hay = `${p.product ?? ""} ${p.bridgeLabel}`.toUpperCase();
  if (hay.includes("SERIAL-A") || hay.includes("SERIAL A")) return "A";
  if (hay.includes("SERIAL-B") || hay.includes("SERIAL B")) return "B";
  return null;
}

function formatBytes(bytes: number): string {
  if (bytes <= 0) return "未知大小";
  if (bytes >= 1024 * 1024) return `${(bytes / (1024 * 1024)).toFixed(2)} MB`;
  if (bytes >= 1024) return `${(bytes / 1024).toFixed(1)} KB`;
  return `${bytes} B`;
}

function assetMatchesBoard(asset: ReleaseAssetInfo, board: TargetBoard): boolean {
  if (!asset.isFirmwareCandidate) return false;
  if (Array.isArray(asset.targetBoards) && asset.targetBoards.length > 0) {
    return asset.targetBoards.includes(board);
  }
  const lower = asset.name.toLowerCase();
  if (lower.includes("keypad_c6") || lower.includes("keypad-c6") || lower.includes("network_adapter")) {
    return board === "keypad_c6";
  }
  if (lower.includes("keypad")) {
    return board === "keypad" || board === "keypad_c6";
  }
  if (lower.includes("knob")) return board === "knob";
  if (lower.includes("receiver")) return board === "receiver";
  if (lower.includes("no-voice") || lower.includes("no_voice") || lower.includes("-pure-")) {
    return board === "keyboard";
  }
  return board === "keyboard" || board === "knob" || board === "receiver";
}

function describeAssetBadge(asset: ReleaseAssetInfo, board: TargetBoard): string | null {
  const lower = asset.name.toLowerCase();
  if (board === "keyboard") {
    if (lower.includes("pure")) return "Pure 纯净极速版（无语音）";
    if (lower.includes("no-voice") || lower.includes("no_voice")) return "无语音精简版";
    if (lower.includes("nova")) return "Nova 全功能语音版";
    if (lower.includes("modded")) return "魔改全功能版（含语音）";
  }
  if ((board === "knob" || board === "receiver") && asset.targetBoards && asset.targetBoards.length > 1) {
    return "ESP32-S3 三端合集（自动提取本端）";
  }
  if ((board === "keypad" || board === "keypad_c6") && asset.targetBoards && asset.targetBoards.length > 1) {
    return "小键盘 P4 + C6 合集（自动提取本端）";
  }
  if (asset.targetBoards && asset.targetBoards.length === 1) {
    return "专用单端固件";
  }
  return null;
}

export function FirmwarePage() {
  const { toast } = useToast();
  const desktopReady = isTauriRuntime();
  const { overview, resolvedTarget, rescanTargets } = useDeviceConnection();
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
  const [showAllReleaseAssets, setShowAllReleaseAssets] = useState(false);
  const [notesScope, setNotesScope] = useState<"board" | "full">("board");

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
  const terminalPanelRef = useRef<HTMLDivElement | null>(null);
  const terminalScrollRef = useRef<HTMLDivElement | null>(null);

  const appendTerminalLines = useCallback((raw: string) => {
    const incoming = raw
      .split(/\r?\n/)
      .map((s) => s.trimEnd())
      .filter((s) => s.length > 0);
    if (incoming.length === 0) return;
    setFlashLogs((prev) => [...prev.slice(-260), ...incoming]);
  }, []);

  useEffect(() => {
    const el = terminalScrollRef.current;
    if (el) {
      el.scrollTop = el.scrollHeight;
    }
  }, [flashLogs, flashProgress]);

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
        appendTerminalLines(ev.payload.logLine);
      }
    }).then((fn) => {
      unlistenFlash = fn;
    });

    return () => {
      unlistenDownload?.();
      unlistenFlash?.();
    };
  }, [appendTerminalLines, desktopReady]);

  const syncPreferredCh342Port = useCallback(
    (board: TargetBoard, portList: FlashSerialPortInfo[]) => {
      if (board !== "keyboard" && board !== "knob") return;
      const wantCh = board === "keyboard" ? "A" : "B";
      const matched = portList.find(
        (p) => !p.isProductCdc && detectCh342Channel(p) === wantCh
      );
      if (matched) {
        setSelectedPort(matched.port);
        setProbedChip(null);
      }
    },
    []
  );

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
        if (targetBoard === "keyboard" || targetBoard === "knob") {
          const wantCh = targetBoard === "keyboard" ? "A" : "B";
          const chMatch = list.find(
            (p) => !p.isProductCdc && detectCh342Channel(p) === wantCh
          );
          if (chMatch) return chMatch.port;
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
  }, [desktopReady, targetBoard, toast]);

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
        syncPreferredCh342Port(loaded.boards[0].board, ports);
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
        syncPreferredCh342Port(loaded.boards[0].board, ports);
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
    appendTerminalLines(
      `> espflash board-info --port ${selectedPort}${manualBootMode ? " --before no-reset" : ""}\nSerial port ${selectedPort}\nConnecting...`
    );
    window.requestAnimationFrame(() => {
      terminalPanelRef.current?.scrollIntoView({ behavior: "smooth", block: "nearest" });
    });
    try {
      const info = await probeFlashSerialChip({
        port: selectedPort,
        manualBootMode,
      });
      setProbedChip(info);
      appendTerminalLines(
        [
          `Chip is ${info.chip} (${info.revision})`,
          info.features.length > 0 ? `Features: ${info.features.join(", ")}` : "",
          `Crystal is ${info.crystal}`,
          info.macAddress ? `MAC: ${info.macAddress}` : "",
          `Auto-detected Flash size: ${info.flashSizeLabel}`,
          "Probe completed (read-only, Flash untouched).",
        ]
          .filter(Boolean)
          .join("\n")
      );
      toast({
        title: `芯片连接成功：${info.chip} (${info.flashSizeLabel})`,
        description: info.macAddress ? `MAC: ${info.macAddress}` : `端口 ${info.port}`,
        variant: "success",
      });
    } catch (err) {
      const msg = err instanceof Error ? err.message : String(err);
      appendTerminalLines(`A fatal error occurred: ${msg}`);
      toast({
        title: "芯片握手检测失败",
        description: msg,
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
    const segArgs = activeSegments
      .map((s) => `${s.offsetHex} ${s.fileName}`)
      .join(" ");
    setFlashLogs([
      `> idf.py -p ${selectedPort} -b ${baud} flash  (${BOARD_SHORT_NAMES[targetBoard]} · ${
        flashMode === "upgrade" ? "仅升级主程序" : "全量烧录"
      })`,
      `Executing: espflash write-flash --port ${selectedPort} --baud ${baud}${
        manualBootMode ? " --before no-reset --after no-reset" : ""
      }${flashMode === "full" && eraseAllFirst ? " --erase-all" : ""} --flash-freq 80m ${segArgs}`,
    ]);
    setFlashProgress({
      phase: "connecting",
      overallPercent: 1,
      segmentIndex: 0,
      segmentCount: activeSegments.length,
      currentAddrHex: "0x0",
      message: `Connecting to ${selectedPort} @ ${baud} bps…`,
      logLine: null,
    });
    window.requestAnimationFrame(() => {
      terminalPanelRef.current?.scrollIntoView({ behavior: "smooth", block: "nearest" });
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
      appendTerminalLines(`A fatal error occurred: ${msg}`);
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

  // 切换目标硬件端时重置防呆过滤状态，并在当前发行版不含该硬件时自动切至最新兼容发行版
  useEffect(() => {
    setShowAllReleaseAssets(false);
    setNotesScope("board");
    const list = releaseResponse?.releases ?? [];
    if (list.length === 0) return;
    setSelectedTag((prevTag) => {
      const current = list.find((r) => r.tagName === prevTag) ?? list[0];
      if (current && current.assets.some((a) => assetMatchesBoard(a, targetBoard))) {
        return prevTag || current.tagName;
      }
      const compatible = list.find((r) => r.assets.some((a) => assetMatchesBoard(a, targetBoard)));
      return compatible ? compatible.tagName : (prevTag || list[0].tagName);
    });
  }, [releaseResponse, targetBoard]);

  const allFirmwareAssets = useMemo(
    () => (selectedRelease?.assets ?? []).filter((a) => a.isFirmwareCandidate),
    [selectedRelease]
  );

  const boardMatchedAssets = useMemo(
    () => allFirmwareAssets.filter((a) => assetMatchesBoard(a, targetBoard)),
    [allFirmwareAssets, targetBoard]
  );

  const hiddenOtherBoardCount = Math.max(0, allFirmwareAssets.length - boardMatchedAssets.length);
  const visibleReleaseAssets = showAllReleaseAssets ? allFirmwareAssets : boardMatchedAssets;

  const parsedReleaseNotes = useMemo(
    () => extractReleaseNotesForBoard(selectedRelease?.body ?? "", targetBoard),
    [selectedRelease?.body, targetBoard]
  );

  const releaseSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      (releaseResponse?.releases ?? []).map((rel, idx) => {
        const matchCount = rel.assets.filter((a) => assetMatchesBoard(a, targetBoard)).length;
        const datePart = rel.publishedAt ? `${rel.tagName} · ${rel.publishedAt.slice(0, 10)}` : rel.tagName;
        const compatPart =
          matchCount > 0
            ? `含 ${matchCount} 个${BOARD_SHORT_NAMES[targetBoard]}固件`
            : `不含${BOARD_SHORT_NAMES[targetBoard]}固件`;
        return {
          value: rel.tagName,
          label: `${rel.name || rel.tagName}${idx === 0 ? " (最新)" : ""}${
            rel.prerelease ? " [预发布]" : ""
          }`,
          description: `${datePart} · ${compatPart}`,
        };
      }),
    [releaseResponse, targetBoard]
  );

  const portSelectOptions = useMemo<SelectMenuOption<string>[]>(
    () =>
      ports.map((p) => {
        const descParts = [
          p.product?.trim() || null,
          p.serialNumber ? `SN: ${p.serialNumber}` : null,
        ].filter(Boolean);
        return {
          value: p.port,
          label: p.isLikelyFlashPort
            ? `${p.port} · ${p.bridgeLabel} [推荐]`
            : `${p.port} · ${p.bridgeLabel}`,
          description: p.isProductCdc
            ? "产品运行态 USB 配置口，不可用于 ROM 烧录"
            : descParts.length > 0
              ? descParts.join(" · ")
              : undefined,
          disabled: p.isProductCdc,
        };
      }),
    [ports]
  );

  const selectedPortInfo = useMemo(
    () => ports.find((p) => p.port === selectedPort) ?? null,
    [ports, selectedPort]
  );

  const recommendedCh342MismatchPort = useMemo(() => {
    if (!selectedPortInfo) return null;
    const curCh = detectCh342Channel(selectedPortInfo);
    if (targetBoard === "keyboard" && curCh === "B") {
      return ports.find((p) => !p.isProductCdc && detectCh342Channel(p) === "A") ?? null;
    }
    if (targetBoard === "knob" && curCh === "A") {
      return ports.find((p) => !p.isProductCdc && detectCh342Channel(p) === "B") ?? null;
    }
    return null;
  }, [ports, selectedPortInfo, targetBoard]);

  return (
    <div className="mx-auto flex w-full max-w-5xl flex-col gap-6 px-4 py-6 sm:px-6">
      <PageHeader
        eyebrow="Pure-Rust Multi-Chip Flasher (ESP32-S3 / P4 / C6)"
        title="固件获取与内置烧录中心"
        description="无需安装 Python 或外部烧录工具，支持从 GitHub / Gitee / CNB 拉取发行版固件包或自选本地镜像，一键烧录主键盘、旋钮、接收器及磁吸小键盘 (P4 主控 / C6 协处理)。"
        actions={
          overview?.info && (
            <Badge variant="secondary">
              当前在线键盘：{overview.info.fwVersion.startsWith("v") ? overview.info.fwVersion : `v${overview.info.fwVersion}`} ({overview.info.flavorLabel})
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
              <Badge variant="outline">{BOARD_CHIP_LABELS[targetBoard]}</Badge>
            </div>
          </div>
          <CardDescription>
            五端芯片架构（ESP32-S3 / ESP32-P4 / ESP32-C6）、引脚与 Flash 容量不同，烧录引擎会自动核对固件内 `chip_id`、`esp_app_desc` 工程签名与芯片物理 Flash 容量，严禁跨芯片或跨端错刷。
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
              syncPreferredCh342Port(val, ports);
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

                    {parsedReleaseNotes.fullMarkdown && (
                      <div className="overflow-hidden rounded-xl border border-border/65 bg-background/75">
                        <div className="flex flex-wrap items-center justify-between gap-2 border-b border-border/60 bg-muted/35 px-3 py-1.5 text-[11px]">
                          <div className="flex flex-wrap items-center gap-1.5">
                            <span className="font-semibold text-foreground">发行说明</span>
                            {parsedReleaseNotes.hasBoardSections ? (
                              <Badge variant="secondary" className="text-[10px]">
                                {notesScope === "board"
                                  ? `当前硬件：${BOARD_SHORT_NAMES[targetBoard]}`
                                  : "全部硬件完整说明"}
                              </Badge>
                            ) : (
                              <Badge variant="outline" className="text-[10px]">
                                Markdown
                              </Badge>
                            )}
                          </div>
                          {parsedReleaseNotes.hasBoardSections && (
                            <div className="inline-flex items-center gap-1 rounded-lg border border-border/70 bg-background/80 p-0.5">
                              <button
                                type="button"
                                onClick={() => setNotesScope("board")}
                                className={`rounded-md px-2 py-0.5 text-[11px] font-medium transition-colors ${
                                  notesScope === "board"
                                    ? "bg-primary text-primary-foreground"
                                    : "text-muted-foreground hover:text-foreground"
                                }`}
                              >
                                仅看当前硬件
                              </button>
                              <button
                                type="button"
                                onClick={() => setNotesScope("full")}
                                className={`rounded-md px-2 py-0.5 text-[11px] font-medium transition-colors ${
                                  notesScope === "full"
                                    ? "bg-primary text-primary-foreground"
                                    : "text-muted-foreground hover:text-foreground"
                                }`}
                              >
                                完整说明
                              </button>
                            </div>
                          )}
                        </div>
                        <div className="max-h-56 overflow-y-auto p-3">
                          {parsedReleaseNotes.hasBoardSections &&
                          notesScope === "board" &&
                          !parsedReleaseNotes.matchedBoard ? (
                            <div className="flex flex-wrap items-center justify-between gap-2 text-xs text-muted-foreground">
                              <span>
                                本发行版未单独列出「{BOARD_SHORT_NAMES[targetBoard]}」的固件变更说明。
                              </span>
                              <button
                                type="button"
                                onClick={() => setNotesScope("full")}
                                className="font-medium text-primary hover:underline"
                              >
                                查看完整说明
                              </button>
                            </div>
                          ) : (
                            <ReleaseNotesMarkdown
                              markdown={
                                parsedReleaseNotes.hasBoardSections && notesScope === "board"
                                  ? parsedReleaseNotes.boardMarkdown
                                  : parsedReleaseNotes.fullMarkdown
                              }
                            />
                          )}
                        </div>
                      </div>
                    )}

                    <div className="space-y-2">
                      <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
                        <div className="flex flex-wrap items-center gap-1.5">
                          <span className="font-medium text-foreground">
                            适用「{BOARD_SHORT_NAMES[targetBoard]}」的可下载固件
                          </span>
                          <Badge variant="outline" className="text-[10px]">
                            防呆过滤
                          </Badge>
                          {hiddenOtherBoardCount > 0 && !showAllReleaseAssets && (
                            <span className="text-[11px] text-muted-foreground">
                              （已自动隐藏 {hiddenOtherBoardCount} 个其他硬件包）
                            </span>
                          )}
                        </div>
                        {hiddenOtherBoardCount > 0 && (
                          <button
                            type="button"
                            onClick={() => setShowAllReleaseAssets((v) => !v)}
                            className="text-[11px] font-medium text-primary hover:underline"
                          >
                            {showAllReleaseAssets
                              ? "恢复仅显示当前硬件"
                              : `显示全部固件 (${allFirmwareAssets.length})`}
                          </button>
                        )}
                      </div>
                      {visibleReleaseAssets.length === 0 ? (
                        <div className="flex flex-wrap items-center justify-between gap-2 rounded-lg border border-amber-500/35 bg-amber-500/10 p-3 text-xs text-amber-800 dark:text-amber-200">
                          <span>
                            此发行版（<code className="font-mono">{selectedRelease.tagName}</code>）未包含适用「
                            <strong>{BOARD_SHORT_NAMES[targetBoard]}</strong>」的固件包，已拦截其他硬件包以防错刷；请切换其他版本或使用「自行选择本地固件」。
                          </span>
                        </div>
                      ) : (
                        <div className="grid grid-cols-1 gap-2">
                          {visibleReleaseAssets.map((asset) => {
                            const isDownloadingThis = downloadingAsset === asset.name;
                            const matchesCurrent = assetMatchesBoard(asset, targetBoard);
                            const editionHint = describeAssetBadge(asset, targetBoard);
                            return (
                              <div
                                key={asset.name}
                                className={`flex flex-wrap items-center justify-between gap-3 rounded-xl border px-3.5 py-2.5 ${
                                  matchesCurrent
                                    ? "border-border/80 bg-background/75"
                                    : "border-amber-500/40 bg-amber-500/5"
                                }`}
                              >
                                <div className="min-w-0 flex-1">
                                  <div className="flex flex-wrap items-center gap-2">
                                    <span className="truncate font-mono text-xs font-semibold">
                                      {asset.name}
                                    </span>
                                    {editionHint && (
                                      <Badge variant="secondary" className="text-[10px]">
                                        {editionHint}
                                      </Badge>
                                    )}
                                    {!matchesCurrent && (
                                      <Badge variant="warning" className="text-[10px]">
                                        非当前所选硬件
                                      </Badge>
                                    )}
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
                                  variant={matchesCurrent ? "default" : "outline"}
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
                    兼容：(1) 官方打包 <code>LX-Firmware*.zip</code>；(2) 单一合并出厂镜像{" "}
                    <code>*-factory.bin</code>（自动映射 <code>0x0</code>）；(3) 单一主程序升级镜像{" "}
                    <code>lx_keyboard.bin</code> / <code>lx_knob_idf.bin</code> /{" "}
                    <code>lx_receiver.bin</code> / <code>lx_keypad.bin</code> /{" "}
                    <code>network_adapter.bin</code>（自动校验 Chip ID 并映射{" "}
                    <code>0x10000</code> 或旋钮 <code>0x20000</code>）；(4) 多分区 <code>.bin</code> 多选或压缩包。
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
                {bundle.version && (
                  <Badge variant="success">
                    {bundle.version.startsWith("v") ? bundle.version : `v${bundle.version}`}
                  </Badge>
                )}
                {bundle.flavor && <Badge variant="secondary">硬件分支：{bundle.flavor}</Badge>}
                {bundle.keyboardVariant && (
                  <Badge variant="outline">
                    键盘风味：
                    {bundle.keyboardVariant === "pure"
                      ? "Pure 纯净极速版（无语音 · 五模热切）"
                      : bundle.keyboardVariant === "no-voice"
                        ? "无语音精简版"
                        : bundle.keyboardVariant === "nova"
                          ? "Nova 魔改全功能语音版"
                          : "标准全功能版"}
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
              已通过 ESP 镜像头 Chip ID 与应用签名校验；包内包含设备：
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
              <p className="text-[11px] leading-4 text-muted-foreground">
                备注：<code>CH342</code> 双串口中，<code>USB-Enhanced-SERIAL-A</code> 一般用于烧录<strong>键盘</strong>，
                <code>USB-Enhanced-SERIAL-B</code> 一般用于烧录<strong>旋钮</strong>。魔改版 V1 硬件需<strong>按住左自定义键</strong>开启板载双串口；烧录旋钮时需<strong>同时按住左 + 右自定义键</strong>切换至{" "}
                <code>SERIAL-B</code>（未按住右自定义键时连接旋钮会报超时失败）。
              </p>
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

          {recommendedCh342MismatchPort && (
            <div className="flex flex-wrap items-center justify-between gap-2.5 rounded-xl border border-amber-500/40 bg-amber-500/10 px-3.5 py-2.5 text-xs text-amber-800 dark:text-amber-200">
              <div className="flex items-center gap-2">
                <AlertTriangle className="h-4 w-4 shrink-0 text-amber-500" />
                <span>
                  当前目标为<strong>{BOARD_SHORT_NAMES[targetBoard]}</strong>，但所选串口{" "}
                  <code>{selectedPort}</code> 为{" "}
                  <code>
                    SERIAL-{detectCh342Channel(selectedPortInfo!)}
                  </code>
                  （一般对应{targetBoard === "knob" ? "键盘" : "旋钮"}）；通常应使用{" "}
                  <code>{recommendedCh342MismatchPort.port}</code>（
                  <code>
                    SERIAL-{detectCh342Channel(recommendedCh342MismatchPort)}
                  </code>
                  ）。
                </span>
              </div>
              <Button
                type="button"
                variant="outline"
                size="sm"
                disabled={flashing || probingChip}
                onClick={() => {
                  setSelectedPort(recommendedCh342MismatchPort.port);
                  setProbedChip(null);
                }}
              >
                切换至 {recommendedCh342MismatchPort.port}
              </Button>
            </div>
          )}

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

          {/* 常驻 IDF / esptool 风格实时烧录终端与高对比进度指示 */}
          <div
            ref={terminalPanelRef}
            className="overflow-hidden rounded-xl border border-slate-800 bg-slate-950 text-slate-100 shadow-inner"
          >
            <div className="flex flex-wrap items-center justify-between gap-2 border-b border-slate-800/90 bg-slate-900/90 px-3.5 py-2">
              <div className="flex items-center gap-2 text-xs">
                <Terminal className="h-3.5 w-3.5 text-sky-400" />
                <span className="font-semibold text-slate-200">
                  ESP-IDF / espflash 烧录终端
                </span>
                {flashProgress && (
                  <span
                    className={`rounded px-1.5 py-0.5 font-mono text-[10px] font-semibold uppercase ${
                      flashProgress.phase === "error"
                        ? "bg-rose-500/20 text-rose-300"
                        : flashProgress.phase === "done"
                          ? "bg-emerald-500/20 text-emerald-300"
                          : "bg-sky-500/20 text-sky-300"
                    }`}
                  >
                    {flashProgress.phase} · {flashProgress.overallPercent}%
                  </span>
                )}
              </div>

              <div className="flex items-center gap-1.5">
                {flashLogs.length > 0 && (
                  <>
                    <button
                      type="button"
                      onClick={() => {
                        void navigator.clipboard?.writeText(flashLogs.join("\n"));
                        toast({
                          title: "已复制终端日志",
                          description: `共 ${flashLogs.length} 行烧录输出`,
                          variant: "success",
                        });
                      }}
                      className="inline-flex items-center gap-1 rounded-md border border-slate-700/80 bg-slate-800/70 px-2 py-1 text-[11px] text-slate-300 transition-colors hover:bg-slate-800 hover:text-white"
                    >
                      <Copy className="h-3 w-3" />
                      复制
                    </button>
                    <button
                      type="button"
                      disabled={flashing || probingChip}
                      onClick={() => {
                        setFlashLogs([]);
                        setFlashProgress(null);
                      }}
                      className="inline-flex items-center gap-1 rounded-md border border-slate-700/80 bg-slate-800/70 px-2 py-1 text-[11px] text-slate-300 transition-colors hover:bg-slate-800 hover:text-white disabled:opacity-40"
                    >
                      <Trash2 className="h-3 w-3" />
                      清空
                    </button>
                  </>
                )}
              </div>
            </div>

            {flashProgress && (
              <div className="border-b border-slate-800/80 bg-slate-900/50 px-3.5 py-2">
                <div className="mb-1.5 flex items-center justify-between gap-2 font-mono text-[11px]">
                  <span className="truncate text-slate-300">{flashProgress.message}</span>
                  <span className="shrink-0 font-semibold text-sky-300">
                    {flashProgress.overallPercent}%
                  </span>
                </div>
                <div
                  role="progressbar"
                  aria-valuenow={flashProgress.overallPercent}
                  aria-valuemin={0}
                  aria-valuemax={100}
                  className="h-2 w-full overflow-hidden rounded-full bg-slate-800"
                >
                  <div
                    className={`h-full rounded-full transition-all duration-150 ${
                      flashProgress.phase === "error"
                        ? "bg-rose-500"
                        : flashProgress.phase === "done"
                          ? "bg-emerald-400"
                          : "bg-sky-400"
                    }`}
                    style={{ width: `${Math.max(2, Math.min(100, flashProgress.overallPercent))}%` }}
                  />
                </div>
              </div>
            )}

            <div
              ref={terminalScrollRef}
              className="max-h-64 min-h-[112px] overflow-y-auto bg-black/70 p-3 font-mono text-[11.5px] leading-5"
            >
              {flashLogs.length === 0 ? (
                <div className="text-slate-500">
                  $ idf.py flash — 就绪。点击上方「检测芯片」或「开始烧录」后，此处将实时滚动输出芯片握手、分区地址擦写进度 (Writing at 0x...) 与 MD5 校验终端日志。
                </div>
              ) : (
                flashLogs.map((line, i) => {
                  const colorCls =
                    line.startsWith("A fatal error") || line.startsWith("[ERROR]")
                      ? "text-rose-400 font-semibold"
                      : line.startsWith(">") || line.startsWith("Executing:")
                        ? "text-sky-300"
                        : line.startsWith("Done!") ||
                            line.startsWith("Hash of data verified") ||
                            line.startsWith("Wrote ") ||
                            line.startsWith("Probe completed")
                          ? "text-emerald-400"
                          : line.startsWith("Erasing") ||
                              line.startsWith("Skipped") ||
                              line.startsWith("Flashing [")
                            ? "text-amber-300"
                            : "text-slate-200";
                  return (
                    <div key={`${i}-${line}`} className={`whitespace-pre-wrap break-all ${colorCls}`}>
                      {line}
                    </div>
                  );
                })
              )}
              {(flashing || probingChip) && (
                <div className="mt-0.5 animate-pulse text-sky-400">▌</div>
              )}
            </div>
          </div>
        </CardContent>
      </Card>

      {/* 烧录前强制二次确认对话框 */}
      {targetBoard === "keyboard" && (
        <WirelessOtaCard
          target={resolvedTarget}
          bundleAppPath={
            activeBoardPlan?.upgradeSegments.find((s) => s.offset === 0x10000)?.filePath ?? null
          }
          bundleAppName={
            activeBoardPlan?.upgradeSegments.find((s) => s.offset === 0x10000)?.fileName ?? null
          }
          onOtaComplete={() => void rescanTargets()}
        />
      )}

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
