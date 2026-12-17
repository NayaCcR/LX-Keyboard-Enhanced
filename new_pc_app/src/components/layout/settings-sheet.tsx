import React from "react";
import {
  Badge,
  Button,
  Input,
  SegmentedControl,
  Sheet,
  SheetBody,
  SheetContent,
  SheetDescription,
  SheetFooter,
  SheetHeader,
  SheetTitle,
  Switch,
  type SegmentedOption,
} from "@nayaccr/ui";
import { CloudDownload, Code2, RotateCcw, Settings2 } from "lucide-react";
import {
  RELEASE_CHANNEL_META,
  useAppPreferences,
} from "@/components/providers/preferences-provider";
import { DEFAULT_CHANNEL_REPOS, type ReleaseChannel } from "@/lib/tauri";

const CHANNEL_OPTIONS: ReadonlyArray<SegmentedOption<ReleaseChannel>> = [
  { value: "github", label: "GitHub" },
  { value: "gitee", label: "Gitee" },
  { value: "cnb", label: "CNB" },
];

export function SettingsSheet() {
  const {
    developerMode,
    setDeveloperMode,
    devApiStatus,
    firmwareChannel,
    setFirmwareChannel,
    channelRepos,
    updateChannelRepo,
    resetDefaultGithubRepo,
    settingsOpen,
    setSettingsOpen,
  } = useAppPreferences();

  const currentMeta = RELEASE_CHANNEL_META[firmwareChannel];
  const currentRepo = channelRepos[firmwareChannel];

  return (
    <Sheet open={settingsOpen} onOpenChange={setSettingsOpen}>
      <SheetContent side="right" closeLabel="关闭设置面板" className="w-full sm:max-w-md">
        <SheetHeader>
          <div className="flex items-center gap-2">
            <Settings2 className="h-4 w-4 text-primary" />
            <SheetTitle>上位机设置</SheetTitle>
          </div>
          <SheetDescription>
            管理固件在线下载源镜像与面向进阶调试的开发者选项。
          </SheetDescription>
        </SheetHeader>

        <SheetBody className="space-y-6">
          {/* 1. 固件下载源配置 */}
          <section className="space-y-3 rounded-2xl border border-border/80 bg-muted/20 p-4">
            <div className="flex items-center justify-between gap-2">
              <div className="flex items-center gap-2 text-sm font-semibold text-foreground">
                <CloudDownload className="h-4 w-4 text-primary" />
                <span>固件下载源</span>
              </div>
              <Badge variant="secondary" className="text-[11px]">
                {currentMeta.shortLabel}
              </Badge>
            </div>

            <p className="text-xs leading-5 text-muted-foreground">
              「固件烧录」页面的在线拉取列表将使用此处选定的下载渠道与仓库地址（所有下载包均自动执行 SHA-256 与芯片签名校验）。
            </p>

            <SegmentedControl
              fullWidth
              size="sm"
              ariaLabel="选择固件发行版下载渠道"
              value={firmwareChannel}
              options={CHANNEL_OPTIONS}
              onValueChange={setFirmwareChannel}
            />

            <div className="space-y-1.5">
              <div className="flex items-center justify-between text-xs">
                <span className="font-medium text-muted-foreground">{currentMeta.label} 仓库路径</span>
                {firmwareChannel === "github" &&
                  currentRepo !== DEFAULT_CHANNEL_REPOS.github && (
                    <button
                      type="button"
                      onClick={resetDefaultGithubRepo}
                      className="inline-flex items-center gap-1 text-[11px] font-medium text-primary hover:underline"
                    >
                      <RotateCcw className="h-3 w-3" />
                      恢复默认主仓
                    </button>
                  )}
              </div>
              <Input
                value={currentRepo}
                onChange={(e) => updateChannelRepo(firmwareChannel, e.target.value)}
                placeholder={currentMeta.placeholder}
              />
              <p className="text-[11px] leading-4 text-muted-foreground">
                {firmwareChannel === "github"
                  ? "默认指向官方主仓 NayaCcR/LX-Keyboard-Enhanced，支持填入 owner/repo 或完整仓库 URL。"
                  : `${currentMeta.shortLabel} 镜像渠道已预留；配置好镜像仓库后填入路径即可直接在烧录页拉取发行版。`}
              </p>
            </div>
          </section>

          {/* 2. 开发者选项 */}
          <section className="space-y-3 rounded-2xl border border-border/80 bg-muted/20 p-4">
            <div className="flex items-center justify-between gap-3">
              <div className="flex items-center gap-2 text-sm font-semibold text-foreground">
                <Code2 className="h-4 w-4 text-primary" />
                <span>开发者选项</span>
              </div>
              <Switch
                checked={developerMode}
                onCheckedChange={setDeveloperMode}
                aria-label="切换开发者选项"
              />
            </div>

            <p className="text-xs leading-5 text-muted-foreground">
              默认关闭以保持日常使用简洁；开启后将在对应页面显示底层调试与高级覆写控件：
            </p>

            <ul className="space-y-1.5 rounded-xl border border-border/65 bg-background/60 p-3 text-xs leading-5 text-muted-foreground">
              <li>• 模式与蓝牙：手动强制覆写 USB 接口角色（强制 CDC / 强制 H1 转发）与蓝牙射频功率档位</li>
              <li>• 总览与电量：显示固件底层 `CAP_*` 协议能力位十六进制矩阵</li>
              <li>• 灯光工作台：显示单键 WS2812 `#灯珠号` 硬件标定浮层开关</li>
              <li>• 固件烧录：显示波特率、手动 BOOT 模式、整片擦除、分区偏移表与 `espflash` 终端日志</li>
              <li>
                • 本地 HTTP 控制 API：开启后激活{" "}
                <span className="font-mono text-foreground">
                  {devApiStatus?.baseUrl ?? "http://127.0.0.1:3233"}
                </span>{" "}
                自动化与调试接口（关闭时一律返回 <span className="font-mono">403 Forbidden</span>，详见{" "}
                <span className="font-mono">docs/HTTP_API.md</span>）
              </li>
            </ul>
          </section>
        </SheetBody>

        <SheetFooter>
          <Button type="button" variant="outline" size="sm" onClick={() => setSettingsOpen(false)}>
            完成
          </Button>
        </SheetFooter>
      </SheetContent>
    </Sheet>
  );
}
