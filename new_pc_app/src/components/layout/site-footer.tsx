import React, { useEffect, useState } from "react";
import { listen } from "@tauri-apps/api/event";
import { Cpu, Disc3, Github, Keyboard, Magnet, Monitor, Radio } from "lucide-react";
import { useDeviceConnection } from "@/components/providers/device-provider";
import { useKeypadHub } from "@/components/providers/keypad-provider";
import {
  DEFAULT_CHANNEL_WEB_URLS,
  isTauriRuntime,
  knobGetState,
  openLanUrl,
  type KnobStateSnapshot,
} from "@/lib/tauri";

const APP_VERSION = "v1.1.0";
const GITHUB_REPO_URL = DEFAULT_CHANNEL_WEB_URLS.github;
const GITHUB_REPO_SLUG = "NayaCcR/LX-Keyboard-Enhanced";

interface VersionLine {
  key: string;
  icon: React.ReactNode;
  label: string;
  value: string;
  connected?: boolean;
}

export function SiteFooter() {
  const { resolvedTarget, overview, usbReceivers } = useDeviceConnection();
  const { hardwareAttached, hardwareModule, hardwareSide, hub } = useKeypadHub();
  const [knobSnap, setKnobSnap] = useState<KnobStateSnapshot | null>(null);

  useEffect(() => {
    if (!isTauriRuntime()) return;
    let active = true;
    const sync = () => {
      void knobGetState()
        .then((snap) => {
          if (active) setKnobSnap(snap);
        })
        .catch(() => {
          /* ignore */
        });
    };
    sync();

    let unlisten: (() => void) | undefined;
    void listen("lx://knob-event", () => {
      sync();
    }).then((fn) => {
      unlisten = fn;
    });

    return () => {
      active = false;
      unlisten?.();
    };
  }, [resolvedTarget?.transport, resolvedTarget?.id]);

  const handleOpenGitHub = (event: React.MouseEvent<HTMLAnchorElement>) => {
    if (!isTauriRuntime()) return;
    event.preventDefault();
    void openLanUrl(GITHUB_REPO_URL);
  };

  const versionLines: VersionLine[] = [
    {
      key: "app",
      icon: <Monitor className="h-3 w-3 shrink-0 text-primary" aria-hidden="true" />,
      label: "上位机",
      value: APP_VERSION,
      connected: true,
    },
  ];

  let hasHardware = false;

  if (resolvedTarget) {
    hasHardware = true;
    const linkLabel =
      resolvedTarget.transport === "usb" ? `USB ${resolvedTarget.id}` : "BLE";
    const detail = overview?.info
      ? `${overview.info.hwLabel} · ${overview.info.flavorLabel} · FW ${overview.info.fwVersion} (${linkLabel})`
      : `${linkLabel} · ${overview?.v3Supported === false ? "旧版 v2" : "探测中…"}`;
    versionLines.push({
      key: "keyboard",
      icon: <Keyboard className="h-3 w-3 shrink-0 text-emerald-500" aria-hidden="true" />,
      label: "主键盘",
      value: detail,
      connected: true,
    });
  }

  if (usbReceivers.length > 0) {
    hasHardware = true;
    versionLines.push({
      key: "receiver",
      icon: <Radio className="h-3 w-3 shrink-0 text-sky-500" aria-hidden="true" />,
      label: "接收器",
      value: usbReceivers.map((r) => `USB ${r.port}`).join(" / "),
      connected: true,
    });
  }

  if (knobSnap && (knobSnap.knobUartOnline || knobSnap.wirelessRf)) {
    hasHardware = true;
    const linkText = knobSnap.wirelessRf ? "离座 2.4G RF" : "底座 UART";
    const battText =
      typeof knobSnap.knobBattPct === "number" ? ` · ${knobSnap.knobBattPct}%` : "";
    versionLines.push({
      key: "knob",
      icon: <Disc3 className="h-3 w-3 shrink-0 text-violet-400" aria-hidden="true" />,
      label: "智能旋钮",
      value: `${linkText}${battText}`,
      connected: true,
    });
  }

  if (hardwareAttached) {
    hasHardware = true;
    const modLabel = hardwareModule === "matrix" ? "磁吸轴座" : "磁吸副屏";
    const sideText = hardwareSide === "left" ? "左侧吸附" : "右侧吸附";
    const ipText = hub.status?.ip ? ` · ${hub.status.ip}` : "";
    versionLines.push({
      key: "keypad",
      icon: <Magnet className="h-3 w-3 shrink-0 text-amber-500" aria-hidden="true" />,
      label: modLabel,
      value: `${sideText}${ipText}`,
      connected: true,
    });
  }

  if (!hasHardware) {
    versionLines.push({
      key: "none",
      icon: <Cpu className="h-3 w-3 shrink-0 text-muted-foreground/75" aria-hidden="true" />,
      label: "已连接硬件",
      value: "暂未连接",
      connected: false,
    });
  }

  return (
    <footer className="flex min-h-[56px] items-center border-t border-border/75 bg-background/50 px-4 py-3 text-xs text-muted-foreground backdrop-blur-md sm:px-6 md:py-3.5">
      <div className="grid w-full items-center gap-3 md:grid-cols-[minmax(0,1fr)_auto] md:gap-4">
        <div
          data-footer-left=""
          className="flex flex-wrap items-center justify-center gap-2 md:w-fit md:justify-start md:justify-self-start"
        >
          <span>🐾 蓝星键盘上位机 由 NayaCcR 倾心制作</span>
          <a
            href={GITHUB_REPO_URL}
            target="_blank"
            rel="noreferrer"
            onClick={handleOpenGitHub}
            aria-label="LX-Keyboard-Enhanced GitHub 仓库"
            title={GITHUB_REPO_URL}
            className="control-glow focus-ring inline-flex h-7 items-center gap-1.5 rounded-lg border border-border/80 bg-muted/40 px-2 text-muted-foreground hover:border-primary/40 hover:bg-primary/10 hover:text-primary"
          >
            <Github className="h-3.5 w-3.5 shrink-0" aria-hidden="true" />
            <span className="font-mono text-[11px] font-medium">{GITHUB_REPO_SLUG}</span>
          </a>
        </div>

        <div
          data-footer-right=""
          className="flex flex-col items-center gap-1.5 md:items-end md:justify-self-end"
        >
          {versionLines.map((line) => (
            <div
              key={line.key}
              className="inline-flex min-h-[26px] max-w-full items-center gap-1.5 rounded-lg border border-border/80 bg-muted/35 px-2.5 py-0.5 text-[11px] leading-4"
            >
              {line.icon}
              <span className="shrink-0 text-muted-foreground">{line.label}</span>
              <span
                className={
                  line.connected
                    ? "truncate font-mono font-medium text-foreground"
                    : "truncate font-mono text-muted-foreground/80"
                }
              >
                {line.value}
              </span>
            </div>
          ))}
        </div>
      </div>
    </footer>
  );
}
