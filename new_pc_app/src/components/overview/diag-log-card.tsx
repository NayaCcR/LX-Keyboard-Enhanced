import React, { useMemo, useState } from "react";
import { useMutation, useQuery } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  useToast,
} from "@nayaccr/ui";
import { Copy, FileText, RefreshCw, Trash2 } from "lucide-react";
import {
  clearV3DiagLog,
  readV3DiagLog,
  type ConnectionTarget,
} from "@/lib/tauri";

function fmtUptime(ms: number): string {
  const s = Math.floor(ms / 1000);
  const rem = ms % 1000;
  return `${s}.${String(rem).padStart(3, "0")}s`;
}

export function DiagLogCard({
  target,
  enabled,
}: {
  target: ConnectionTarget | null;
  enabled: boolean;
}) {
  const { toast } = useToast();
  const [catFilter, setCatFilter] = useState<string>("ALL");

  const logQuery = useQuery({
    queryKey: ["v3-diag-log", target?.transport ?? "none", target?.id ?? "none"],
    queryFn: () => readV3DiagLog(target),
    enabled: enabled && Boolean(target),
    refetchOnWindowFocus: false,
  });

  const clearMutation = useMutation({
    mutationFn: () => clearV3DiagLog(target),
    onSuccess: async () => {
      await logQuery.refetch();
      toast({ title: "设备环形诊断日志已清空", variant: "success" });
    },
    onError: (err) => {
      toast({
        title: "清空日志失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const data = logQuery.data;
  const filteredEntries = useMemo(() => {
    const list = data?.entries ?? [];
    if (catFilter === "ALL") return list;
    return list.filter((e) => e.category === catFilter);
  }, [catFilter, data?.entries]);

  const handleCopyAll = () => {
    if (!data) return;
    const header = `# LX Keyboard Ring Diagnostic Log (seq=${data.totalSeq}, stored=${data.storedCount}/${data.capacity}, reset=${data.resetReasonLabel}, int_free=${data.heapIntKb}KB, psram_free=${data.heapPsramKb}KB)`;
    const lines = data.entries.map(
      (e) => `#${e.seq} [${fmtUptime(e.uptimeMs)}] ${e.level}/${e.category}: ${e.message}`
    );
    const battLines =
      data.batteryHistory.length > 0
        ? [
            "",
            "# Battery History",
            ...data.batteryHistory.map(
              (b) =>
                `t=${b.uptimeS}s ${b.percent}% ${b.voltageMv}mV ${b.charging ? "CHG" : "DIS"}${b.estimated ? " EST" : ""}`
            ),
          ]
        : [];
    void navigator.clipboard?.writeText([header, ...lines, ...battLines].join("\n"));
    toast({
      title: "已复制完整诊断黑匣子日志",
      description: `共 ${data.entries.length} 条事件 + ${data.batteryHistory.length} 条电量记录`,
      variant: "success",
    });
  };

  const sparkPath = useMemo(() => {
    const pts = data?.batteryHistory ?? [];
    if (pts.length < 2) return null;
    const w = 320;
    const h = 44;
    const coords = pts.map((pt, idx) => {
      const x = (idx / (pts.length - 1)) * (w - 8) + 4;
      const pct = Math.max(0, Math.min(100, pt.percent > 100 ? 0 : pt.percent));
      const y = h - 4 - (pct / 100) * (h - 8);
      return `${x.toFixed(1)},${y.toFixed(1)}`;
    });
    return `M ${coords.join(" L ")}`;
  }, [data?.batteryHistory]);

  return (
    <Card>
      <CardHeader className="pb-3">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <FileText className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">设备诊断黑匣子（PSRAM 环形日志与电量轨迹）</CardTitle>
          </div>
          <div className="flex flex-wrap items-center gap-1.5">
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={logQuery.isFetching}
              onClick={() => void logQuery.refetch()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${logQuery.isFetching ? "animate-spin" : ""}`}
              />
              读取日志
            </Button>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={!data || data.entries.length === 0}
              onClick={handleCopyAll}
            >
              <Copy className="mr-1.5 h-3.5 w-3.5" />
              复制导出
            </Button>
            <Button
              type="button"
              size="sm"
              variant="ghost"
              disabled={clearMutation.isPending}
              onClick={() => clearMutation.mutate()}
            >
              <Trash2 className="mr-1.5 h-3.5 w-3.5" />
              清空
            </Button>
          </div>
        </div>
        <CardDescription>
          全版本（Pure / Nova）通用：驻留 PSRAM 记录最近 256 条模式切换、蓝牙断连、旋钮桥接、VIA 改键与 120 点电池轨迹，几乎零片内内存开销。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-3.5">
        {data && (
          <>
            <div className="flex flex-wrap items-center gap-2 text-xs">
              <Badge variant="secondary">复位源：{data.resetReasonLabel}</Badge>
              <Badge variant="outline" className="font-mono">
                片内剩余：{data.heapIntKb} KB
              </Badge>
              <Badge variant="outline" className="font-mono">
                PSRAM 剩余：{data.heapPsramKb} KB
              </Badge>
              <Badge variant="outline" className="font-mono">
                缓存：{data.storedCount} / {data.capacity} 条
              </Badge>
            </div>

            {sparkPath && (
              <div className="flex flex-wrap items-center justify-between gap-3 rounded-xl border border-border/75 bg-muted/25 px-3 py-2">
                <div className="text-xs text-muted-foreground">
                  电量趋势（{data.batteryHistory.length} 点采样）：
                  {data.batteryHistory[0]?.percent}% →{" "}
                  {data.batteryHistory[data.batteryHistory.length - 1]?.percent}%
                </div>
                <svg viewBox="0 0 320 44" className="h-10 w-64">
                  <path
                    d={sparkPath}
                    fill="none"
                    stroke="#34d399"
                    strokeWidth="2"
                    strokeLinecap="round"
                    strokeLinejoin="round"
                  />
                </svg>
              </div>
            )}

            <div className="flex flex-wrap items-center gap-1.5">
              {["ALL", "SYS", "MODE", "BLE", "KNOB", "VIA", "PWR"].map((cat) => (
                <Button
                  key={cat}
                  type="button"
                  size="sm"
                  variant={catFilter === cat ? "default" : "outline"}
                  onClick={() => setCatFilter(cat)}
                >
                  {cat}
                </Button>
              ))}
            </div>

            <div className="max-h-56 overflow-y-auto rounded-xl border border-slate-800 bg-slate-950 p-3 font-mono text-[11.5px] leading-5 text-slate-200">
              {filteredEntries.length === 0 ? (
                <div className="text-slate-500">当前筛选分类下暂无日志记录。</div>
              ) : (
                filteredEntries.map((entry) => {
                  const color =
                    entry.level === "ERR"
                      ? "text-rose-400"
                      : entry.level === "WARN"
                        ? "text-amber-300"
                        : "text-slate-200";
                  return (
                    <div key={entry.seq} className={`whitespace-pre-wrap break-all ${color}`}>
                      <span className="text-slate-500">
                        #{entry.seq} [{fmtUptime(entry.uptimeMs)}]
                      </span>{" "}
                      <span className="text-sky-400">{entry.category}</span>: {entry.message}
                    </div>
                  );
                })
              )}
            </div>
          </>
        )}
      </CardContent>
    </Card>
  );
}
