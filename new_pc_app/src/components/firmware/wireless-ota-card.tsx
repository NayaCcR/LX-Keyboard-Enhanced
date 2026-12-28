import React, { useEffect, useState } from "react";
import { listen } from "@tauri-apps/api/event";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  Input,
  ProgressBar,
  SegmentedControl,
  StatusBadge,
  useToast,
  type SegmentedOption,
} from "@nayaccr/ui";
import {
  Bluetooth,
  CheckCircle2,
  FolderOpen,
  RefreshCw,
  Rocket,
  ShieldCheck,
  Wifi,
} from "lucide-react";
import {
  isTauriRuntime,
  pickLocalFirmware,
  probeWirelessOta,
  readV3WifiStatus,
  startWirelessOta,
  type ConnectionTarget,
  type OtaProgressEvent,
  type OtaStatusInfo,
} from "@/lib/tauri";

const OTA_MODE_OPTIONS: ReadonlyArray<SegmentedOption<"wifi" | "v3">> = [
  { value: "wifi", label: "Wi-Fi 局域网秒刷（3~8 秒 · 推荐）" },
  { value: "v3", label: "BLE / USB CDC 无线兜底（LX v3）" },
];

export function WirelessOtaCard({
  target,
  bundleAppPath,
  bundleAppName,
  onOtaComplete,
}: {
  target: ConnectionTarget | null;
  bundleAppPath: string | null;
  bundleAppName: string | null;
  onOtaComplete?: () => void;
}) {
  const { toast } = useToast();
  const desktopReady = isTauriRuntime();

  const [mode, setMode] = useState<"wifi" | "v3">("wifi");
  const [wifiHost, setWifiHost] = useState("lx-keyboard.local");
  const [wifiPort, setWifiPort] = useState("80");
  const [customPath, setCustomPath] = useState<string | null>(null);
  const [customName, setCustomName] = useState<string | null>(null);

  const [probing, setProbing] = useState(false);
  const [otaStatus, setOtaStatus] = useState<OtaStatusInfo | null>(null);
  const [uploading, setUploading] = useState(false);
  const [progress, setProgress] = useState<OtaProgressEvent | null>(null);

  const effectivePath = customPath ?? bundleAppPath;
  const effectiveName = customName ?? bundleAppName;

  // 自动从已连接键盘读取其局域网 IP 填到输入框
  useEffect(() => {
    if (!desktopReady || !target) return;
    void readV3WifiStatus(target)
      .then((w) => {
        if (w.ip) setWifiHost(w.ip);
        if (w.httpPort) setWifiPort(String(w.httpPort));
      })
      .catch(() => undefined);
  }, [desktopReady, target]);

  useEffect(() => {
    if (!desktopReady) return;
    let unlisten: (() => void) | undefined;
    void listen<OtaProgressEvent>("lx://ota-progress", (ev) => {
      setProgress(ev.payload);
    }).then((fn) => {
      unlisten = fn;
    });
    return () => {
      unlisten?.();
    };
  }, [desktopReady]);

  const handleProbe = async () => {
    setProbing(true);
    try {
      const info = await probeWirelessOta({
        mode,
        wifiHost: wifiHost.trim() || "lx-keyboard.local",
        wifiPort: Math.max(1, Math.min(65535, Number(wifiPort) || 80)),
        target,
      });
      setOtaStatus(info);
      toast({
        title: info.supported ? "无线 OTA 槽位就绪" : "当前分区表不支持双槽 OTA",
        description: info.supported
          ? `当前运行 ota_${info.runningSlot}，将写入 ${info.nextLabel}（${(
              info.partSize /
              1048576
            ).toFixed(1)} MB）`
          : "请先通过有线烧录一次 16MB 分区表 (0x8000)，此后即可永久无线升级。",
        variant: info.supported ? "success" : "warning",
      });
    } catch (err) {
      toast({
        title: "探测 OTA 状态失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setProbing(false);
    }
  };

  const handlePickBin = async () => {
    try {
      const picked = await pickLocalFirmware();
      const kb = picked?.boards.find((b) => b.board === "keyboard");
      const appSeg = kb?.upgradeSegments.find((s) => s.offset === 0x10000);
      if (!appSeg) {
        toast({
          title: "未在所选文件中找到键盘主程序 (0x10000)",
          description: "无线 OTA 仅需选择 lx_keyboard_*.bin 单主程序文件（不要选 factory 合并包）。",
          variant: "warning",
        });
        return;
      }
      setCustomPath(appSeg.filePath);
      setCustomName(appSeg.fileName);
      toast({ title: `已载入 OTA 镜像：${appSeg.fileName}`, variant: "success" });
    } catch (err) {
      toast({
        title: "选择文件失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    }
  };

  const handleStartOta = async () => {
    if (!effectivePath) {
      toast({ title: "请先在上方选择或载入键盘主程序 .bin 文件", variant: "warning" });
      return;
    }
    setUploading(true);
    setProgress({
      phase: "preparing",
      percent: 1,
      sentBytes: 0,
      totalBytes: 0,
      speedKbps: 0,
      message: "正在初始化无线 OTA…",
    });
    try {
      const res = await startWirelessOta({
        mode,
        filePath: effectivePath,
        wifiHost: mode === "wifi" ? wifiHost.trim() || "lx-keyboard.local" : null,
        wifiPort: mode === "wifi" ? Math.max(1, Math.min(65535, Number(wifiPort) || 80)) : null,
        target: mode === "v3" ? target : null,
      });
      toast({
        title: "无线 OTA 升级成功！",
        description: res.message,
        variant: "success",
      });
      if (onOtaComplete) {
        window.setTimeout(onOtaComplete, 3500);
      }
    } catch (err) {
      toast({
        title: "无线 OTA 未完成（已自动保留原固件）",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setUploading(false);
    }
  };

  return (
    <Card className="border-primary/35 bg-primary/5">
      <CardHeader className="pb-3">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <Rocket className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">无线 OTA 升级（免拆壳 · 免按烧录键）</CardTitle>
            <Badge variant="success" className="text-[10px]">
              SHA-256 + 防变砖自动回滚
            </Badge>
          </div>
          {otaStatus && (
            <StatusBadge
              status={otaStatus.supported ? "healthy" : "warning"}
              label={
                otaStatus.supported
                  ? `当前 ota_${otaStatus.runningSlot} → 写入 ${otaStatus.nextLabel}`
                  : "需先有线更新 16MB 分区表"
              }
            />
          )}
        </div>
        <CardDescription>
          刷完一次新版 16 MB 分区表后，以后更新 Nova / Pure 键盘固件只需在此一键无线推送：Wi-Fi 局域网 3~8 秒完成，无路由器时可切 BLE / USB CDC 兜底。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-4">
        <SegmentedControl
          size="sm"
          fullWidth
          ariaLabel="选择无线 OTA 传输方式"
          value={mode}
          options={OTA_MODE_OPTIONS}
          onValueChange={(v) => setMode(v)}
        />

        {mode === "wifi" ? (
          <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-12">
            <div className="sm:col-span-7">
              <label className="mb-1 block text-xs text-muted-foreground">
                键盘局域网 IP 或 mDNS 域名
              </label>
              <Input
                value={wifiHost}
                onChange={(e) => setWifiHost(e.target.value)}
                placeholder="lx-keyboard.local 或 192.168.1.206"
                disabled={uploading}
              />
            </div>
            <div className="sm:col-span-2">
              <label className="mb-1 block text-xs text-muted-foreground">HTTP 端口</label>
              <Input
                type="number"
                min={1}
                max={65535}
                value={wifiPort}
                onChange={(e) => setWifiPort(e.target.value)}
                disabled={uploading}
              />
            </div>
            <div className="flex items-end sm:col-span-3">
              <Button
                type="button"
                variant="outline"
                size="sm"
                className="w-full"
                disabled={probing || uploading || !desktopReady}
                onClick={() => void handleProbe()}
              >
                <Wifi className="mr-1.5 h-3.5 w-3.5" />
                {probing ? "探测中…" : "探测 OTA 槽位"}
              </Button>
            </div>
          </div>
        ) : (
          <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-border/75 bg-background/70 px-3 py-2.5 text-xs">
            <div className="flex items-center gap-2 text-muted-foreground">
              <Bluetooth className="h-4 w-4 text-primary" />
              <span>
                将通过当前已连接的{" "}
                <strong className="text-foreground">
                  {target ? `${target.transport.toUpperCase()} (${target.id})` : "默认键盘会话"}
                </strong>{" "}
                以 224 B 分块 + 重传校验推送（BLE 速度约 8~15 KB/s，适合无 Wi-Fi 兜底）。
              </span>
            </div>
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={probing || uploading || !desktopReady}
              onClick={() => void handleProbe()}
            >
              <RefreshCw className={`mr-1.5 h-3.5 w-3.5 ${probing ? "animate-spin" : ""}`} />
              探测状态
            </Button>
          </div>
        )}

        {/* 固件文件选择与启动按钮 */}
        <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-border/80 bg-background/80 px-3.5 py-2.5">
          <div className="min-w-0 flex-1 text-xs">
            <div className="flex items-center gap-1.5 font-medium text-foreground">
              <ShieldCheck className="h-4 w-4 shrink-0 text-emerald-500" />
              <span className="truncate">
                {effectiveName ? `待无线刷写镜像：${effectiveName}` : "尚未选择键盘主程序 .bin 文件"}
              </span>
            </div>
            <div className="mt-0.5 text-[11px] text-muted-foreground">
              {effectivePath
                ? "已自动校验为 ESP32-S3 单主程序；自动复用上方已选 Release 或本地镜像。"
                : "可先在上方拉取 Release，或点右侧按钮直接选择本地 lx_keyboard_*.bin。"}
            </div>
          </div>
          <div className="flex flex-wrap items-center gap-2">
            <Button
              type="button"
              variant="outline"
              size="sm"
              disabled={uploading || !desktopReady}
              onClick={() => void handlePickBin()}
            >
              <FolderOpen className="mr-1.5 h-3.5 w-3.5" />
              自选 .bin
            </Button>
            <Button
              type="button"
              size="sm"
              disabled={uploading || !effectivePath || !desktopReady}
              onClick={() => void handleStartOta()}
            >
              <Rocket className="mr-1.5 h-3.5 w-3.5" />
              {uploading ? "无线写入中…" : "开始无线 OTA"}
            </Button>
          </div>
        </div>

        {progress && (
          <div className="space-y-1.5 rounded-xl border border-border/70 bg-background/70 p-3">
            <div className="flex items-center justify-between gap-2 text-xs">
              <span className="flex items-center gap-1.5 truncate font-medium">
                {progress.phase === "rebooting" && (
                  <CheckCircle2 className="h-3.5 w-3.5 shrink-0 text-emerald-500" />
                )}
                {progress.message}
              </span>
              <span className="shrink-0 font-mono text-muted-foreground">
                {progress.percent}%
                {progress.speedKbps > 0 ? ` · ${progress.speedKbps.toFixed(0)} KB/s` : ""}
              </span>
            </div>
            <ProgressBar
              value={progress.percent}
              max={100}
              variant={
                progress.phase === "error"
                  ? "destructive"
                  : progress.phase === "rebooting"
                    ? "success"
                    : "primary"
              }
              ariaLabel="无线 OTA 进度"
            />
          </div>
        )}
      </CardContent>
    </Card>
  );
}
