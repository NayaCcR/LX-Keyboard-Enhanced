import React, { useEffect, useState } from "react";
import { useNavigate } from "@tanstack/react-router";
import { Badge, Button } from "@nayaccr/ui";
import {
  Grid3X3,
  Magnet,
  MonitorSmartphone,
  Sparkles,
  Volume2,
  VolumeX,
  X,
} from "lucide-react";
import { useKeypadHub } from "@/components/providers/keypad-provider";

/**
 * 清秋定制磁吸飞入弹窗（「小键盘吸上去的时候，上位机也跟着弹窗吸上去」）：
 * - 按物理吸附侧向（左侧 / 右侧）从对应屏幕侧边缘带磁吸弹簧过冲（spring overshoot）吸合弹出
 * - 内置动态迷你 80 键 + 磁吸小键盘吸合闪光示意图，直观呈现左右触点与副屏/轴座热更换形态
 */
export function MagneticSnapOverlay() {
  const navigate = useNavigate();
  const {
    snapPopup,
    dismissSnapPopup,
    snapSoundEnabled,
    setSnapSoundEnabled,
  } = useKeypadHub();

  const [hovered, setHovered] = useState(false);
  const [entered, setEntered] = useState(false);

  useEffect(() => {
    if (!snapPopup) {
      setEntered(false);
      return;
    }
    setEntered(false);
    const raf = window.requestAnimationFrame(() => {
      setEntered(true);
    });
    return () => window.cancelAnimationFrame(raf);
  }, [snapPopup]);

  useEffect(() => {
    if (!snapPopup || hovered) return;
    const timer = window.setTimeout(() => {
      dismissSnapPopup();
    }, 5200);
    return () => window.clearTimeout(timer);
  }, [dismissSnapPopup, hovered, snapPopup]);

  if (!snapPopup) return null;

  const isLeft = snapPopup.side === "left";
  const isDetach = snapPopup.kind === "detach";
  const isMatrix = snapPopup.module === "matrix";

  return (
    <div
      key={snapPopup.id}
      onMouseEnter={() => setHovered(true)}
      onMouseLeave={() => setHovered(false)}
      role="status"
      aria-live="polite"
      style={{
        transitionTimingFunction: "cubic-bezier(0.22, 1.42, 0.36, 1)",
      }}
      className={`pointer-events-auto fixed top-20 z-50 w-[22.5rem] max-w-[calc(100vw-2rem)] transition-all duration-500 ${
        isLeft ? "left-4 sm:left-6" : "right-4 sm:right-6"
      } ${
        entered
          ? "translate-x-0 scale-100 opacity-100"
          : isLeft
            ? "-translate-x-24 scale-95 opacity-0"
            : "translate-x-24 scale-95 opacity-0"
      }`}
    >
      <div className="relative overflow-hidden rounded-2xl border border-primary/45 bg-card/92 p-4 shadow-2xl backdrop-blur-xl">
        {/* 吸附侧高能电磁流光灯条 */}
        <div
          className={`absolute top-0 bottom-0 w-1.5 ${
            isLeft ? "left-0" : "right-0"
          } ${
            isDetach
              ? "bg-amber-400/80"
              : "bg-gradient-to-b from-cyan-400 via-primary to-violet-500 shadow-[0_0_16px_rgba(34,211,238,0.85)]"
          }`}
        />

        {/* 背景环境极光晕染 */}
        <div
          className={`pointer-events-none absolute -top-12 h-32 w-32 rounded-full blur-2xl ${
            isLeft ? "-left-10" : "-right-10"
          } ${isDetach ? "bg-amber-500/15" : "bg-primary/25"}`}
        />

        {/* 顶栏标题与音效/关闭按钮 */}
        <div className="relative flex items-start justify-between gap-2">
          <div className="flex items-center gap-2">
            <span
              className={`inline-flex h-8 w-8 shrink-0 items-center justify-center rounded-xl border ${
                isDetach
                  ? "border-amber-500/40 bg-amber-500/15 text-amber-400"
                  : "border-primary/40 bg-primary/15 text-primary"
              }`}
            >
              <Magnet className="h-4 w-4" />
            </span>
            <div className="min-w-0">
              <div className="flex flex-wrap items-center gap-1.5">
                <span className="text-sm font-semibold text-foreground">
                  {snapPopup.title}
                </span>
                <Badge
                  variant={snapPopup.isSimulated ? "outline" : "success"}
                  className="px-1.5 py-0 text-[10px]"
                >
                  {snapPopup.isSimulated ? "预览联动" : "实机磁吸"}
                </Badge>
              </div>
              <p className="mt-0.5 text-xs text-muted-foreground">
                {snapPopup.subtitle}
              </p>
            </div>
          </div>

          <div className="flex shrink-0 items-center gap-0.5">
            <button
              type="button"
              onClick={() => setSnapSoundEnabled(!snapSoundEnabled)}
              title={snapSoundEnabled ? "已开启磁吸咔哒音效（点击静音）" : "已静音磁吸音效（点击开启）"}
              className="rounded-lg p-1.5 text-muted-foreground transition-colors hover:bg-muted hover:text-foreground"
            >
              {snapSoundEnabled ? (
                <Volume2 className="h-3.5 w-3.5 text-primary" />
              ) : (
                <VolumeX className="h-3.5 w-3.5" />
              )}
            </button>
            <button
              type="button"
              onClick={dismissSnapPopup}
              title="关闭提示"
              className="rounded-lg p-1.5 text-muted-foreground transition-colors hover:bg-muted hover:text-foreground"
            >
              <X className="h-3.5 w-3.5" />
            </button>
          </div>
        </div>

        {/* 动态物理磁吸对位示意图（主键盘 + 左/右侧飞入吸合小键盘 + 镀金触点电弧光斑） */}
        <div className="relative mt-3 overflow-hidden rounded-xl border border-slate-800/80 bg-slate-950/90 px-3 py-2.5">
          <div className="flex items-center justify-center gap-1">
            {isLeft && (
              <MiniKeypadModuleSvg
                entered={entered}
                isDetach={isDetach}
                isMatrix={isMatrix}
                side="left"
              />
            )}

            {/* 磁吸接缝光柱（左吸时） */}
            {isLeft && !isDetach && (
              <div className="h-12 w-1 animate-pulse rounded-full bg-gradient-to-b from-cyan-300 via-primary to-violet-400 shadow-[0_0_12px_rgba(34,211,238,0.9)]" />
            )}

            {/* 80 键主键盘缩略轮廓（左右两侧均带 4 颗镀金磁吸触点） */}
            <div className="relative flex h-14 w-36 items-center justify-between rounded-lg border border-slate-700/90 bg-slate-900/95 px-1.5 shadow-inner">
              {/* 左侧 4 触点 */}
              <div className="flex flex-col gap-1">
                {[0, 1, 2, 3].map((i) => (
                  <span
                    key={i}
                    className={`h-1.5 w-1 rounded-full ${
                      isLeft && !isDetach
                        ? "bg-cyan-300 shadow-[0_0_6px_rgba(34,211,238,0.9)]"
                        : "bg-amber-400/75"
                    }`}
                  />
                ))}
              </div>
              {/* 键帽阵列纹理 + 右上圆旋钮 */}
              <div className="flex flex-1 flex-col gap-1 px-1.5">
                <div className="flex items-center justify-between">
                  <div className="grid flex-1 grid-cols-7 gap-0.5 pr-1.5">
                    {Array.from({ length: 14 }).map((_, idx) => (
                      <span
                        key={idx}
                        className="h-1.5 rounded-[1.5px] bg-slate-700/80"
                      />
                    ))}
                  </div>
                  <span className="h-3.5 w-3.5 shrink-0 rounded-full border border-cyan-400/70 bg-slate-800 shadow-[0_0_6px_rgba(34,211,238,0.45)]" />
                </div>
                <div className="grid grid-cols-8 gap-0.5">
                  {Array.from({ length: 16 }).map((_, idx) => (
                    <span
                      key={idx}
                      className="h-1.5 rounded-[1.5px] bg-slate-700/75"
                    />
                  ))}
                </div>
                <div className="flex gap-0.5">
                  <span className="h-1.5 w-3 rounded-[1.5px] bg-slate-700/80" />
                  <span className="h-1.5 flex-1 rounded-[1.5px] bg-primary/45" />
                  <span className="h-1.5 w-4 rounded-[1.5px] bg-slate-700/80" />
                </div>
              </div>
              {/* 右侧 4 触点 */}
              <div className="flex flex-col gap-1">
                {[0, 1, 2, 3].map((i) => (
                  <span
                    key={i}
                    className={`h-1.5 w-1 rounded-full ${
                      !isLeft && !isDetach
                        ? "bg-cyan-300 shadow-[0_0_6px_rgba(34,211,238,0.9)]"
                        : "bg-amber-400/75"
                    }`}
                  />
                ))}
              </div>
            </div>

            {/* 磁吸接缝光柱（右吸时） */}
            {!isLeft && !isDetach && (
              <div className="h-12 w-1 animate-pulse rounded-full bg-gradient-to-b from-cyan-300 via-primary to-violet-400 shadow-[0_0_12px_rgba(34,211,238,0.9)]" />
            )}

            {!isLeft && (
              <MiniKeypadModuleSvg
                entered={entered}
                isDetach={isDetach}
                isMatrix={isMatrix}
                side="right"
              />
            )}
          </div>

          {/* 形态与链路状态小条 */}
          <div className="mt-2 flex items-center justify-between text-[11px] text-slate-300">
            <span className="inline-flex items-center gap-1 font-medium text-cyan-300">
              {isMatrix ? (
                <>
                  <Grid3X3 className="h-3 w-3" />
                  机械轴座模块 (74HC165D)
                </>
              ) : (
                <>
                  <MonitorSmartphone className="h-3 w-3" />
                  5.0&quot; 480×854 触控副屏
                </>
              )}
            </span>
            <span className="font-mono text-[10px] text-slate-400">
              {snapPopup.hostLabel}
            </span>
          </div>
        </div>

        {/* 快捷跳转操作栏 */}
        <div className="mt-3 flex items-center justify-end gap-2">
          <Button
            type="button"
            variant="ghost"
            size="sm"
            onClick={() => {
              void navigate({ to: "/lighting" as "/" });
              dismissSnapPopup();
            }}
          >
            <Sparkles className="mr-1 h-3.5 w-3.5 text-primary" />
            联动灯效预览
          </Button>
          <Button
            type="button"
            variant="default"
            size="sm"
            onClick={() => {
              void navigate({ to: "/keypad" as "/" });
              dismissSnapPopup();
            }}
          >
            打开磁吸副屏工作台
          </Button>
        </div>
      </div>
    </div>
  );
}

function MiniKeypadModuleSvg({
  entered,
  isDetach,
  isMatrix,
  side,
}: {
  entered: boolean;
  isDetach: boolean;
  isMatrix: boolean;
  side: "left" | "right";
}) {
  const offsetClass = isDetach
    ? side === "left"
      ? "-translate-x-3 opacity-55"
      : "translate-x-3 opacity-55"
    : entered
      ? "translate-x-0 opacity-100"
      : side === "left"
        ? "-translate-x-5 opacity-40"
        : "translate-x-5 opacity-40";

  return (
    <div
      style={{
        transitionTimingFunction: "cubic-bezier(0.2, 1.5, 0.35, 1)",
      }}
      className={`flex h-14 w-11 flex-col justify-between rounded-lg border p-1.5 transition-all duration-500 ${
        isDetach
          ? "border-slate-700 bg-slate-900/70"
          : "border-cyan-400/75 bg-slate-900 shadow-[0_0_14px_rgba(34,211,238,0.28)]"
      } ${offsetClass}`}
    >
      {isMatrix ? (
        <div className="grid h-full grid-cols-3 gap-0.5">
          {Array.from({ length: 12 }).map((_, i) => (
            <span
              key={i}
              className="rounded-[1.5px] border border-cyan-400/35 bg-slate-800"
            />
          ))}
        </div>
      ) : (
        <div className="flex h-full flex-col justify-between rounded-[4px] border border-cyan-400/40 bg-gradient-to-br from-cyan-950 via-slate-900 to-violet-950 p-1">
          <div className="h-1.5 w-5 rounded-full bg-cyan-300/80" />
          <div className="flex items-end gap-0.5">
            <span className="h-2.5 w-1 rounded-t bg-cyan-400/80" />
            <span className="h-4 w-1 rounded-t bg-primary/90" />
            <span className="h-3 w-1 rounded-t bg-violet-400/85" />
            <span className="h-2 w-1 rounded-t bg-cyan-300/75" />
          </div>
        </div>
      )}
    </div>
  );
}
