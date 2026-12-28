import React, { useEffect, useMemo, useState } from "react";
import { useMutation, useQuery } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  Switch,
  useToast,
} from "@nayaccr/ui";
import { Flame, Gauge, RefreshCw, RotateCcw } from "lucide-react";
import { ACTIVE_KEYBOARD_PLATE_LAYOUT } from "@/lib/keyboard-layout";
import {
  readV3TypingStats,
  resetV3TypingStats,
  type ConnectionTarget,
} from "@/lib/tauri";

function heatColor(ratio: number): { fill: string; stroke: string; text: string } {
  if (ratio <= 0) {
    return { fill: "#131b2c", stroke: "#263248", text: "#94a3b8" };
  }
  if (ratio < 0.25) {
    return { fill: "#0c4a6e", stroke: "#38bdf8", text: "#e0f2fe" };
  }
  if (ratio < 0.5) {
    return { fill: "#065f46", stroke: "#34d399", text: "#d1fae5" };
  }
  if (ratio < 0.78) {
    return { fill: "#92400e", stroke: "#fbbf24", text: "#fef3c7" };
  }
  return { fill: "#9f1239", stroke: "#fb7185", text: "#ffe4e6" };
}

export function TypingHeatmapCard({
  target,
  enabled,
}: {
  target: ConnectionTarget | null;
  enabled: boolean;
}) {
  const { toast } = useToast();
  const [livePoll, setLivePoll] = useState(false);
  const [hoveredLed, setHoveredLed] = useState<number | null>(null);

  const statsQuery = useQuery({
    queryKey: ["v3-typing-stats", target?.transport ?? "none", target?.id ?? "none"],
    queryFn: () => readV3TypingStats(target),
    enabled: enabled && Boolean(target),
    refetchOnWindowFocus: false,
  });

  useEffect(() => {
    if (!livePoll || !enabled || !target) return;
    const id = window.setInterval(() => {
      void statsQuery.refetch();
    }, 1500);
    return () => window.clearInterval(id);
  }, [enabled, livePoll, statsQuery, target]);

  const resetMutation = useMutation({
    mutationFn: () => resetV3TypingStats(target),
    onSuccess: async () => {
      await statsQuery.refetch();
      toast({ title: "打字热力图与 WPM 统计已清零", variant: "success" });
    },
    onError: (err) => {
      toast({
        title: "清零失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const data = statsQuery.data;
  const counts = data?.keyCounts ?? [];
  const maxCount = useMemo(
    () => counts.reduce((acc, v) => (v > acc ? v : acc), 0),
    [counts]
  );

  const topKeys = useMemo(() => {
    if (!counts.length) return [];
    return ACTIVE_KEYBOARD_PLATE_LAYOUT.keys
      .map((k) => ({
        led: k.ledIndex,
        label: k.label || (k.id === "space" ? "Space" : k.id.toUpperCase()),
        count: counts[k.ledIndex] ?? 0,
      }))
      .filter((item) => item.count > 0)
      .sort((a, b) => b.count - a.count)
      .slice(0, 6);
  }, [counts]);

  const hoveredKey = useMemo(() => {
    if (hoveredLed === null) return null;
    const def = ACTIVE_KEYBOARD_PLATE_LAYOUT.keys.find((k) => k.ledIndex === hoveredLed);
    if (!def) return null;
    const cnt = counts[hoveredLed] ?? 0;
    const total = data?.totalStrokes ?? 0;
    const pct = total > 0 ? ((cnt * 100) / total).toFixed(1) : "0.0";
    return {
      label: def.label || (def.id === "space" ? "Space" : def.id.toUpperCase()),
      count: cnt,
      pct,
    };
  }, [counts, data?.totalStrokes, hoveredLed]);

  const U = 44;
  const GAP = 3.5;
  const PAD = 12;
  const svgW = ACTIVE_KEYBOARD_PLATE_LAYOUT.widthU * U + PAD * 2;
  const svgH = ACTIVE_KEYBOARD_PLATE_LAYOUT.heightU * U + PAD * 2;

  return (
    <Card>
      <CardHeader className="pb-3">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <Flame className="h-4 w-4 text-rose-400" />
            <CardTitle className="text-base">打字热力图与实时手速表（WPM）</CardTitle>
            {data?.typingNow && (
              <Badge variant="success" className="text-[10px]">
                正在打字 · 同步旋钮圆屏
              </Badge>
            )}
          </div>
          <div className="flex flex-wrap items-center gap-2">
            <label className="flex items-center gap-1.5 rounded-lg border border-border/75 bg-muted/30 px-2.5 py-1 text-xs text-muted-foreground">
              <span>1.5s 实时刷新</span>
              <Switch size="sm" checked={livePoll} onCheckedChange={setLivePoll} />
            </label>
            <Button
              type="button"
              size="sm"
              variant="outline"
              disabled={statsQuery.isFetching}
              onClick={() => void statsQuery.refetch()}
            >
              <RefreshCw
                className={`mr-1.5 h-3.5 w-3.5 ${statsQuery.isFetching ? "animate-spin" : ""}`}
              />
              刷新
            </Button>
            <Button
              type="button"
              size="sm"
              variant="ghost"
              disabled={resetMutation.isPending}
              onClick={() => resetMutation.mutate()}
            >
              <RotateCcw className="mr-1.5 h-3.5 w-3.5" />
              清零
            </Button>
          </div>
        </div>
        <CardDescription>
          按 80 键实测定位板 1:1 渲染敲击热度；旋钮进入「待机 → 仪表」后旋转一格即可切换至 270° 实时 WPM 手速表。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-4">
        <div className="grid grid-cols-2 gap-2.5 sm:grid-cols-4">
          <div className="rounded-xl border border-border/75 bg-muted/30 p-3">
            <div className="flex items-center gap-1.5 text-xs text-muted-foreground">
              <Gauge className="h-3.5 w-3.5 text-sky-400" />
              实时手速
            </div>
            <div className="mt-1 font-mono text-2xl font-bold text-sky-400">
              {data ? `${data.liveWpm}` : "—"}
              <span className="ml-1 text-xs font-normal text-muted-foreground">WPM</span>
            </div>
          </div>
          <div className="rounded-xl border border-border/75 bg-muted/30 p-3">
            <div className="text-xs text-muted-foreground">本次峰值手速</div>
            <div className="mt-1 font-mono text-2xl font-bold text-amber-400">
              {data ? `${data.peakWpm}` : "—"}
              <span className="ml-1 text-xs font-normal text-muted-foreground">WPM</span>
            </div>
          </div>
          <div className="rounded-xl border border-border/75 bg-muted/30 p-3">
            <div className="text-xs text-muted-foreground">累计敲击次数</div>
            <div className="mt-1 font-mono text-2xl font-bold">
              {data ? data.totalStrokes.toLocaleString() : "—"}
            </div>
          </div>
          <div className="rounded-xl border border-border/75 bg-muted/30 p-3">
            <div className="text-xs text-muted-foreground">悬停键位详情</div>
            <div className="mt-1 text-sm font-semibold">
              {hoveredKey
                ? `${hoveredKey.label} · ${hoveredKey.count} 次 (${hoveredKey.pct}%)`
                : "将鼠标移至下方键帽"}
            </div>
          </div>
        </div>

        {/* 1:1 80 键热力图画布 */}
        <div className="overflow-x-auto rounded-xl border border-border/75 bg-slate-950/90 p-3">
          <svg
            viewBox={`0 0 ${svgW} ${svgH}`}
            className="mx-auto block h-auto w-full max-w-[860px]"
            role="img"
            aria-label="80 键打字热力图"
          >
            {ACTIVE_KEYBOARD_PLATE_LAYOUT.keys.map((k) => {
              const cnt = counts[k.ledIndex] ?? 0;
              const ratio = maxCount > 0 ? cnt / maxCount : 0;
              const col = heatColor(ratio);
              const x = PAD + k.x * U + GAP / 2;
              const y = PAD + k.y * U + GAP / 2;
              const w = k.w * U - GAP;
              const h = k.h * U - GAP;
              const label = k.label || (k.id === "space" ? "SPACE" : "");
              return (
                <g
                  key={k.id}
                  onMouseEnter={() => setHoveredLed(k.ledIndex)}
                  onMouseLeave={() => setHoveredLed(null)}
                  className="cursor-pointer"
                >
                  <rect
                    x={x}
                    y={y}
                    width={w}
                    height={h}
                    rx={6}
                    fill={col.fill}
                    stroke={hoveredLed === k.ledIndex ? "#ffffff" : col.stroke}
                    strokeWidth={hoveredLed === k.ledIndex ? 2 : 1.1}
                  />
                  <text
                    x={x + w / 2}
                    y={y + h * (cnt > 0 ? 0.42 : 0.56)}
                    textAnchor="middle"
                    dominantBaseline="middle"
                    fill={col.text}
                    fontSize={label.length > 4 ? 8.5 : 10.5}
                    fontWeight={600}
                  >
                    {label}
                  </text>
                  {cnt > 0 && (
                    <text
                      x={x + w / 2}
                      y={y + h * 0.74}
                      textAnchor="middle"
                      dominantBaseline="middle"
                      fill={col.text}
                      fontSize={8.5}
                      opacity={0.85}
                    >
                      {cnt}
                    </text>
                  )}
                </g>
              );
            })}
          </svg>
        </div>

        <div className="flex flex-wrap items-center justify-between gap-2 text-xs">
          <div className="flex flex-wrap items-center gap-1.5">
            <span className="text-muted-foreground">高频键排行：</span>
            {topKeys.length === 0 ? (
              <span className="text-muted-foreground">暂无敲击记录</span>
            ) : (
              topKeys.map((item) => (
                <Badge key={item.led} variant="secondary" className="font-mono text-[11px]">
                  {item.label}: {item.count}
                </Badge>
              ))
            )}
          </div>
          <div className="flex items-center gap-1.5 text-[11px] text-muted-foreground">
            <span>冷</span>
            <span className="inline-block h-2.5 w-4 rounded bg-[#131b2c] border border-slate-700" />
            <span className="inline-block h-2.5 w-4 rounded bg-[#0c4a6e]" />
            <span className="inline-block h-2.5 w-4 rounded bg-[#065f46]" />
            <span className="inline-block h-2.5 w-4 rounded bg-[#92400e]" />
            <span className="inline-block h-2.5 w-4 rounded bg-[#9f1239]" />
            <span>热</span>
          </div>
        </div>
      </CardContent>
    </Card>
  );
}
