import React, { useEffect, useState } from "react";
import { useMutation, useQuery, useQueryClient } from "@tanstack/react-query";
import {
  Badge,
  Button,
  Card,
  CardContent,
  CardDescription,
  CardHeader,
  CardTitle,
  CopyButton,
  EmptyState,
  Input,
  StatusBadge,
  Switch,
  useToast,
} from "@nayaccr/ui";
import {
  BellRing,
  ExternalLink,
  Globe,
  RefreshCw,
  Send,
  Server,
  Sparkles,
  Wifi,
  WifiOff,
} from "lucide-react";
import {
  notifyConfigQueryKey,
  notifyConfigQueryOptions,
  wifiStatusQueryKey,
  wifiStatusQueryOptions,
} from "@/lib/queries";
import {
  NOTIFY_EFFECT_OPTIONS,
  executeV3WifiAction,
  knobExecuteAction,
  openLanUrl,
  saveV3NotifyConfig,
  triggerV3Notify,
  type ConnectionTarget,
  type V3NotifyConfig,
  type V3WifiStatus,
  type WifiActionInput,
} from "@/lib/tauri";

function hexToRgbTuple(hex: string): [number, number, number] {
  const clean = hex.trim().replace(/^#/, "");
  if (!/^[0-9a-fA-F]{6}$/.test(clean)) return [0, 229, 160];
  return [
    parseInt(clean.slice(0, 2), 16),
    parseInt(clean.slice(2, 4), 16),
    parseInt(clean.slice(4, 6), 16),
  ];
}

function formatWebUrl(host: string, port: number): string {
  return port === 80 ? `http://${host}` : `http://${host}:${port}`;
}

export function WifiNotifySection({
  target,
  enabled,
}: {
  target: ConnectionTarget | null;
  enabled: boolean;
}) {
  const { toast } = useToast();
  const queryClient = useQueryClient();

  const wifiQuery = useQuery(wifiStatusQueryOptions(target, enabled));
  const notifyQuery = useQuery(notifyConfigQueryOptions(target, enabled));

  const [ssidInput, setSsidInput] = useState("");
  const [passInput, setPassInput] = useState("");

  useEffect(() => {
    if (wifiQuery.data?.ssid && !ssidInput) {
      setSsidInput(wifiQuery.data.ssid);
    }
  }, [wifiQuery.data?.ssid]);

  // Notify & MQTT form draft
  const [webEnabled, setWebEnabled] = useState(true);
  const [httpPort, setHttpPort] = useState("80");
  const [mqttEnabled, setMqttEnabled] = useState(false);
  const [haDiscovery, setHaDiscovery] = useState(true);
  const [knobHaptic, setKnobHaptic] = useState(true);
  const [mqttUri, setMqttUri] = useState("");
  const [mqttTopic, setMqttTopic] = useState("lx/keyboard");
  const [mqttUser, setMqttUser] = useState("");
  const [mqttPass, setMqttPass] = useState("");
  const [passTouched, setPassTouched] = useState(false);

  useEffect(() => {
    const c = notifyQuery.data;
    if (!c) return;
    setWebEnabled(c.webEnabled);
    setHttpPort(String(c.httpPort || 80));
    setMqttEnabled(c.mqttEnabled);
    setHaDiscovery(c.haDiscovery);
    setKnobHaptic(c.knobHaptic);
    setMqttUri(c.mqttUri);
    setMqttTopic(c.mqttTopic || "lx/keyboard");
    setMqttUser(c.mqttUser);
    setMqttPass("");
    setPassTouched(false);
  }, [notifyQuery.data]);

  // Test bench state
  const [testColor, setTestColor] = useState("#00E5A0");
  const [testEffect, setTestEffect] = useState(0);
  const [testDurationMs, setTestDurationMs] = useState(2200);
  const [testPulse, setTestPulse] = useState(2);
  const [testTitle, setTestTitle] = useState("Build OK");
  const [testBody, setTestBody] = useState("Nova & Knob passed");
  const [testIconId, setTestIconId] = useState(2);

  const wifiMutation = useMutation({
    mutationFn: (action: WifiActionInput) => executeV3WifiAction({ target, action }),
    onSuccess: (next, vars) => {
      queryClient.setQueryData<V3WifiStatus>(wifiStatusQueryKey(target), next);
      if (vars.kind === "setCredentials") {
        setPassInput("");
        toast({
          title: "Wi-Fi 凭据已保存并开始热连接",
          description: "约 2～4 秒后将自动刷新 IP 与网页控制台状态。",
          variant: "success",
        });
        window.setTimeout(() => {
          void wifiQuery.refetch();
          void notifyQuery.refetch();
        }, 3200);
      } else if (vars.kind === "reconnect") {
        toast({ title: "已请求重连路由器", variant: "success" });
        window.setTimeout(() => void wifiQuery.refetch(), 2500);
      } else if (vars.kind === "disconnect") {
        toast({ title: "已断开 Wi-Fi 路由器连接", variant: "warning" });
      }
    },
    onError: (err) => {
      toast({
        title: "Wi-Fi 操作失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const saveNotifyMutation = useMutation({
    mutationFn: () => {
      const parsedPort = Math.max(1, Math.min(65535, Number(httpPort) || 80));
      return saveV3NotifyConfig({
        target,
        input: {
          webEnabled,
          mqttEnabled,
          haDiscovery,
          knobHaptic,
          httpPort: parsedPort,
          mqttUri: mqttUri.trim(),
          mqttTopic: mqttTopic.trim() || "lx/keyboard",
          mqttUser: mqttUser.trim(),
          mqttPass: passTouched ? mqttPass : null,
        },
      });
    },
    onSuccess: (next) => {
      queryClient.setQueryData<V3NotifyConfig>(notifyConfigQueryKey(target), next);
      toast({
        title: "局域网服务与 MQTT 配置已保存",
        description: "固件后台将热重载 Web 控制台与 MQTT 连接（无需重启）。",
        variant: "success",
      });
      window.setTimeout(() => {
        void wifiQuery.refetch();
        void notifyQuery.refetch();
      }, 1500);
    },
    onError: (err) => {
      toast({
        title: "保存局域网服务配置失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  const fireNotifyMutation = useMutation({
    mutationFn: async (override?: {
      hex?: string;
      effect?: number;
      pulse?: number;
      durationMs?: number;
      title?: string;
      body?: string;
      iconId?: number;
    }) => {
      const [r, g, b] = hexToRgbTuple(override?.hex ?? testColor);
      const pulse = override?.pulse ?? testPulse;
      await triggerV3Notify({
        target,
        input: {
          effect: override?.effect ?? testEffect,
          r,
          g,
          b,
          durationMs: override?.durationMs ?? testDurationMs,
          knobPulse: pulse,
        },
      });
      const title = (override?.title ?? testTitle).trim();
      const body = (override?.body ?? testBody).trim();
      if (title.length > 0) {
        await knobExecuteAction({
          target,
          action: {
            kind: "pushNotifyCard",
            iconId: override?.iconId ?? testIconId,
            r,
            g,
            b,
            pulseLevel: pulse,
            durationSecs: Math.max(3, Math.min(15, Math.round((override?.durationMs ?? testDurationMs) / 1000) + 4)),
            title,
            body,
          },
        }).catch(() => {
          /* 旧版固件可忽略旋钮卡片扩展 */
        });
      }
    },
    onSuccess: () => {
      toast({
        title: "已触发键盘光波 + 旋钮震动 & 圆屏卡片",
        description: "叠加光效播放完毕后会自动恢复原背光，圆屏卡片可按压关闭。",
        variant: "success",
      });
    },
    onError: (err) => {
      toast({
        title: "触发通知失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    },
  });

  if (!enabled) return null;

  const wifi = wifiQuery.data;
  const ncfg = notifyQuery.data;
  const port = wifi?.httpPort ?? ncfg?.httpPort ?? 80;
  const ipUrl = wifi?.ip ? formatWebUrl(wifi.ip, port) : null;
  const mdnsUrl = wifi?.mdnsHost ? formatWebUrl(wifi.mdnsHost, port) : null;
  const webhookHost = wifi?.ip ?? wifi?.mdnsHost ?? "lx-keyboard.local";
  const safeCurlTitle = testTitle.trim().replace(/"/g, "'") || "Notify";
  const safeCurlBody = testBody.trim().replace(/"/g, "'") || "From Webhook";
  const webhookCurl = `curl -X POST ${formatWebUrl(webhookHost, port)}/api/notify -H "Content-Type: application/json" -d '{"color":"${testColor}","effect":"wave","duration_ms":${testDurationMs},"knob_pulse":${testPulse},"icon":${testIconId},"title":"${safeCurlTitle}","body":"${safeCurlBody}"}'`;

  return (
    <>
      {/* 卡片 1：Wi-Fi 连接状态与在线配网 */}
      <Card>
        <CardHeader className="pb-4">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <div className="flex items-center gap-2">
              <Wifi className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">Wi-Fi 连接状态与无线配网</CardTitle>
            </div>
            <div className="flex flex-wrap items-center gap-1.5">
              {wifi && (
                <>
                  <StatusBadge
                    status={wifi.ready ? "healthy" : wifi.connecting ? "running" : "idle"}
                    label={
                      wifi.ready
                        ? `已联网 · ${wifi.ip ?? "获取中"}`
                        : wifi.connecting
                          ? "正在连接路由器…"
                          : wifi.profilePresent
                            ? "未连接路由器"
                            : "尚未配网"
                    }
                  />
                  {wifi.rssi !== null && (
                    <Badge variant="outline" className="font-mono text-[11px]">
                      CH{wifi.channel} · {wifi.rssi} dBm
                    </Badge>
                  )}
                </>
              )}
              <Button
                type="button"
                variant="outline"
                size="sm"
                disabled={wifiQuery.isFetching || notifyQuery.isFetching}
                onClick={() => {
                  void wifiQuery.refetch();
                  void notifyQuery.refetch();
                }}
              >
                <RefreshCw
                  className={`mr-1 h-3.5 w-3.5 ${wifiQuery.isFetching ? "animate-spin" : ""}`}
                />
                刷新
              </Button>
            </div>
          </div>
          <CardDescription>
            查看键盘局域网 IP、Wi-Fi 信号强度，随时在线修改路由器凭据，或一键打开键盘内置网页控制台。
          </CardDescription>
        </CardHeader>

        <CardContent className="space-y-4">
          {wifiQuery.isLoading && <EmptyState loading loadingLabel="正在查询键盘 Wi-Fi 状态…" />}
          {wifiQuery.error instanceof Error && (
            <EmptyState
              error={wifiQuery.error.message}
              retryLabel="重试读取"
              onRetry={() => void wifiQuery.refetch()}
            />
          )}

          {wifi && (
            <>
              <div className="grid grid-cols-1 gap-2.5 text-xs sm:grid-cols-2 lg:grid-cols-4">
                <div className="rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                  <div className="text-muted-foreground">当前路由器 SSID</div>
                  <div className="mt-1 truncate font-medium text-foreground">
                    {wifi.ssid || "未配置"}
                  </div>
                </div>
                <div className="rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                  <div className="text-muted-foreground">局域网 IP 地址</div>
                  <div className="mt-1 flex items-center justify-between gap-1 font-mono font-medium">
                    <span>{wifi.ip ?? "—"}</span>
                    {wifi.ip && (
                      <CopyButton
                        value={wifi.ip}
                        label="复制 IP"
                        copiedLabel="已复制"
                        className="h-6 w-6"
                      />
                    )}
                  </div>
                </div>
                <div className="rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                  <div className="text-muted-foreground">mDNS 局域网域名</div>
                  <div className="mt-1 flex items-center justify-between gap-1 font-mono font-medium">
                    <span className="truncate">{wifi.mdnsHost}</span>
                    <CopyButton
                      value={wifi.mdnsHost}
                      label="复制域名"
                      copiedLabel="已复制"
                      className="h-6 w-6"
                    />
                  </div>
                </div>
                <div className="rounded-xl border border-border/75 bg-muted/30 px-3 py-2.5">
                  <div className="text-muted-foreground">局域网服务状态</div>
                  <div className="mt-1 flex flex-wrap items-center gap-1">
                    <Badge variant={wifi.webRunning ? "success" : "secondary"} className="text-[10px]">
                      Web :{port} {wifi.webRunning ? "在线" : "待机"}
                    </Badge>
                    <Badge
                      variant={wifi.mqttConnected ? "success" : "outline"}
                      className="text-[10px]"
                    >
                      MQTT {wifi.mqttConnected ? "已连" : wifi.mqttEnabled ? "重连中" : "关"}
                    </Badge>
                  </div>
                </div>
              </div>

              {/* 快捷打开内置网页控制台 & 重连/断开 */}
              <div className="flex flex-wrap items-center justify-between gap-2 rounded-xl border border-primary/25 bg-primary/5 px-3.5 py-2.5">
                <div className="flex items-center gap-2 text-xs">
                  <Globe className="h-4 w-4 shrink-0 text-primary" />
                  <span className="text-muted-foreground">
                    内置轻网页控制台（无需安装 EXE，手机/Mac/Linux 同局域网浏览器直连，支持 80 键无线改键、灯效遥控与通知测试）
                  </span>
                </div>
                <div className="flex flex-wrap items-center gap-2">
                  <Button
                    type="button"
                    size="sm"
                    disabled={!wifi.ready || !wifi.webRunning || (!ipUrl && !mdnsUrl)}
                    onClick={() => {
                      const u = ipUrl ?? mdnsUrl;
                      if (u) {
                        void openLanUrl(u).catch((err) =>
                          toast({
                            title: "打开浏览器失败",
                            description: String(err),
                            variant: "error",
                          })
                        );
                      }
                    }}
                  >
                    <ExternalLink className="mr-1.5 h-3.5 w-3.5" />
                    打开网页控制台
                  </Button>
                  {wifi.ready ? (
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={wifiMutation.isPending}
                      onClick={() => wifiMutation.mutate({ kind: "disconnect" })}
                    >
                      <WifiOff className="mr-1.5 h-3.5 w-3.5" />
                      断开 Wi-Fi
                    </Button>
                  ) : (
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={!wifi.profilePresent || wifiMutation.isPending}
                      onClick={() => wifiMutation.mutate({ kind: "reconnect" })}
                    >
                      立即重连
                    </Button>
                  )}
                </div>
              </div>

              {/* 在线更新 Wi-Fi 凭据 */}
              <div className="grid grid-cols-1 gap-2.5 border-t border-border/70 pt-3 sm:grid-cols-12">
                <div className="sm:col-span-5">
                  <label className="mb-1 block text-xs text-muted-foreground">
                    2.4GHz Wi-Fi 名称 (SSID)
                  </label>
                  <Input
                    value={ssidInput}
                    onChange={(e) => setSsidInput(e.target.value)}
                    placeholder="输入路由器名称"
                    disabled={wifiMutation.isPending}
                  />
                </div>
                <div className="sm:col-span-5">
                  <label className="mb-1 block text-xs text-muted-foreground">
                    Wi-Fi 密码（留空表示开放热点）
                  </label>
                  <Input
                    type="password"
                    value={passInput}
                    onChange={(e) => setPassInput(e.target.value)}
                    placeholder="8～63 位密码（已保存密码不会回显）"
                    disabled={wifiMutation.isPending}
                  />
                </div>
                <div className="flex items-end sm:col-span-2">
                  <Button
                    type="button"
                    size="sm"
                    className="w-full"
                    disabled={!ssidInput.trim() || wifiMutation.isPending}
                    onClick={() =>
                      wifiMutation.mutate({
                        kind: "setCredentials",
                        ssid: ssidInput.trim(),
                        password: passInput,
                      })
                    }
                  >
                    {wifiMutation.isPending ? "连接中…" : "保存并连接"}
                  </Button>
                </div>
              </div>
            </>
          )}
        </CardContent>
      </Card>

      {/* 卡片 2：局域网 WebSocket / MQTT 通知联动与实时测试台 */}
      <Card>
        <CardHeader className="pb-4">
          <div className="flex flex-wrap items-center justify-between gap-2">
            <div className="flex items-center gap-2">
              <BellRing className="h-4 w-4 text-primary" />
              <CardTitle className="text-base">局域网 Web / MQTT 通知联动（闪键盘 + 震旋钮）</CardTitle>
            </div>
            {ncfg && (
              <div className="flex flex-wrap items-center gap-1.5">
                <Badge variant={ncfg.storageReady ? "success" : "secondary"} className="text-[10px]">
                  16MB 扩展存储：{ncfg.storageReady ? "已挂载" : "旧分区兼容模式"}
                </Badge>
                {ncfg.coredumpPresent && (
                  <Badge variant="warning" className="text-[10px]">
                    检测到 Crash CoreDump
                  </Badge>
                )}
              </div>
            )}
          </div>
          <CardDescription>
            接入 Home Assistant、CI 编译通知或自定义 Webhook：键盘收到推送后弹出非阻塞 RGB 光波并触发旋钮 FOC 触觉震动，结束后自动恢复原灯效。
          </CardDescription>
        </CardHeader>

        <CardContent className="space-y-5">
          {notifyQuery.isLoading && <EmptyState loading loadingLabel="正在读取局域网通知与 MQTT 配置…" />}
          {notifyQuery.error instanceof Error && (
            <EmptyState
              error={notifyQuery.error.message}
              retryLabel="重试读取"
              onRetry={() => void notifyQuery.refetch()}
            />
          )}

          {ncfg && (
            <>
              {/* 开关行 */}
              <div className="grid grid-cols-1 gap-3 sm:grid-cols-2 lg:grid-cols-4">
                <label className="flex items-center justify-between gap-2 rounded-xl border border-border/75 bg-muted/25 px-3 py-2.5 text-xs">
                  <div>
                    <div className="font-medium">内置 HTTP / WS 控制台</div>
                    <div className="text-[11px] text-muted-foreground">局域网网页与 Webhook</div>
                  </div>
                  <Switch size="sm" checked={webEnabled} onCheckedChange={setWebEnabled} />
                </label>

                <label className="flex items-center justify-between gap-2 rounded-xl border border-border/75 bg-muted/25 px-3 py-2.5 text-xs">
                  <div>
                    <div className="font-medium">启用 MQTT 客户端</div>
                    <div className="text-[11px] text-muted-foreground">关闭时零内存占用</div>
                  </div>
                  <Switch size="sm" checked={mqttEnabled} onCheckedChange={setMqttEnabled} />
                </label>

                <label className="flex items-center justify-between gap-2 rounded-xl border border-border/75 bg-muted/25 px-3 py-2.5 text-xs">
                  <div>
                    <div className="font-medium">HA 自动发现</div>
                    <div className="text-[11px] text-muted-foreground">Home Assistant 实体注册</div>
                  </div>
                  <Switch size="sm" checked={haDiscovery} onCheckedChange={setHaDiscovery} />
                </label>

                <label className="flex items-center justify-between gap-2 rounded-xl border border-border/75 bg-muted/25 px-3 py-2.5 text-xs">
                  <div>
                    <div className="font-medium">联动旋钮震动</div>
                    <div className="text-[11px] text-muted-foreground">通知触发 FOC 触觉脉冲</div>
                  </div>
                  <Switch size="sm" checked={knobHaptic} onCheckedChange={setKnobHaptic} />
                </label>
              </div>

              {/* HTTP 端口 + MQTT Broker 参数 */}
              <div className="grid grid-cols-1 gap-3 sm:grid-cols-12">
                <div className="sm:col-span-2">
                  <label className="mb-1 block text-xs text-muted-foreground">Web 端口</label>
                  <Input
                    type="number"
                    min={1}
                    max={65535}
                    value={httpPort}
                    onChange={(e) => setHttpPort(e.target.value)}
                  />
                </div>
                <div className="sm:col-span-6">
                  <label className="mb-1 block text-xs text-muted-foreground">
                    MQTT Broker URI（例如 mqtt://192.168.1.10:1883）
                  </label>
                  <Input
                    value={mqttUri}
                    onChange={(e) => setMqttUri(e.target.value)}
                    placeholder="mqtt://192.168.1.10:1883"
                  />
                </div>
                <div className="sm:col-span-4">
                  <label className="mb-1 block text-xs text-muted-foreground">MQTT 主题前缀</label>
                  <Input
                    value={mqttTopic}
                    onChange={(e) => setMqttTopic(e.target.value)}
                    placeholder="lx/keyboard"
                  />
                </div>
                <div className="sm:col-span-5">
                  <label className="mb-1 block text-xs text-muted-foreground">
                    MQTT 用户名（可选）
                  </label>
                  <Input
                    value={mqttUser}
                    onChange={(e) => setMqttUser(e.target.value)}
                    placeholder="留空表示匿名连接"
                  />
                </div>
                <div className="sm:col-span-5">
                  <label className="mb-1 block text-xs text-muted-foreground">
                    MQTT 密码（{ncfg.hasPassword ? "已保存，留空不修改" : "可选"}）
                  </label>
                  <Input
                    type="password"
                    value={mqttPass}
                    onChange={(e) => {
                      setMqttPass(e.target.value);
                      setPassTouched(true);
                    }}
                    placeholder={ncfg.hasPassword ? "••••••••（如需修改请输入新密码）" : "留空表示无密码"}
                  />
                </div>
                <div className="flex items-end sm:col-span-2">
                  <Button
                    type="button"
                    size="sm"
                    className="w-full"
                    disabled={saveNotifyMutation.isPending}
                    onClick={() => saveNotifyMutation.mutate()}
                  >
                    <Server className="mr-1.5 h-3.5 w-3.5" />
                    {saveNotifyMutation.isPending ? "保存中…" : "保存配置"}
                  </Button>
                </div>
              </div>

              {/* 一键「闪键盘 + 震旋钮」实时测试台 */}
              <div className="space-y-3 rounded-xl border border-border/80 bg-muted/20 p-3.5">
                <div className="flex flex-wrap items-center justify-between gap-2">
                  <div className="flex items-center gap-2 text-xs font-semibold">
                    <Sparkles className="h-4 w-4 text-primary" />
                    <span>实时通知测试台（无需配 MQTT 也能立即试玩！）</span>
                  </div>
                  <div className="flex flex-wrap items-center gap-1.5">
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={fireNotifyMutation.isPending}
                      onClick={() =>
                        fireNotifyMutation.mutate({
                          hex: "#38BDF8",
                          effect: 0,
                          pulse: 1,
                          iconId: 3,
                          title: "New Msg",
                          body: "WeChat / Slack ping",
                        })
                      }
                    >
                      消息蓝
                    </Button>
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={fireNotifyMutation.isPending}
                      onClick={() =>
                        fireNotifyMutation.mutate({
                          hex: "#34D399",
                          effect: 0,
                          pulse: 2,
                          iconId: 2,
                          title: "Build OK",
                          body: "All tests green",
                        })
                      }
                    >
                      编译绿
                    </Button>
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={fireNotifyMutation.isPending}
                      onClick={() =>
                        fireNotifyMutation.mutate({
                          hex: "#F87171",
                          effect: 3,
                          pulse: 3,
                          iconId: 4,
                          title: "Alert!",
                          body: "High CPU / Disk",
                        })
                      }
                    >
                      告警红
                    </Button>
                    <Button
                      type="button"
                      size="sm"
                      variant="outline"
                      disabled={fireNotifyMutation.isPending}
                      onClick={() =>
                        fireNotifyMutation.mutate({
                          hex: "#FBBF24",
                          effect: 2,
                          pulse: 1,
                          iconId: 5,
                          title: "Standup",
                          body: "Starts in 5 min",
                        })
                      }
                    >
                      顶排暖提醒
                    </Button>
                  </div>
                </div>

                <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-12">
                  <div className="sm:col-span-2">
                    <label className="mb-1 block text-[11px] text-muted-foreground">通知颜色</label>
                    <input
                      type="color"
                      value={testColor}
                      onChange={(e) => setTestColor(e.target.value.toUpperCase())}
                      className="h-9 w-full cursor-pointer rounded-lg border border-border bg-background p-1"
                    />
                  </div>
                  <div className="sm:col-span-4">
                    <label className="mb-1 block text-[11px] text-muted-foreground">光效样式</label>
                    <div className="grid grid-cols-2 gap-1">
                      {NOTIFY_EFFECT_OPTIONS.map((opt) => (
                        <button
                          key={opt.value}
                          type="button"
                          onClick={() => setTestEffect(opt.value)}
                          className={`rounded-lg border px-2 py-1.5 text-xs transition-colors ${
                            testEffect === opt.value
                              ? "border-primary bg-primary/10 font-medium text-primary"
                              : "border-border/70 bg-background/70 text-muted-foreground hover:bg-muted/50"
                          }`}
                        >
                          {opt.label}
                        </button>
                      ))}
                    </div>
                  </div>
                  <div className="sm:col-span-3">
                    <label className="mb-1 block text-[11px] text-muted-foreground">
                      持续时间（{(testDurationMs / 1000).toFixed(1)} 秒）
                    </label>
                    <input
                      type="range"
                      min={400}
                      max={6000}
                      step={200}
                      value={testDurationMs}
                      onChange={(e) => setTestDurationMs(Number(e.target.value))}
                      className="mt-2 w-full accent-primary"
                    />
                  </div>
                  <div className="sm:col-span-3">
                    <label className="mb-1 block text-[11px] text-muted-foreground">
                      旋钮 FOC 震动强度
                    </label>
                    <div className="grid grid-cols-4 gap-1">
                      {[0, 1, 2, 3].map((p) => (
                        <button
                          key={p}
                          type="button"
                          onClick={() => setTestPulse(p)}
                          className={`rounded-lg border py-1.5 text-xs transition-colors ${
                            testPulse === p
                              ? "border-primary bg-primary/10 font-medium text-primary"
                              : "border-border/70 bg-background/70 text-muted-foreground hover:bg-muted/50"
                          }`}
                        >
                          {p === 0 ? "无" : `${p}级`}
                        </button>
                      ))}
                    </div>
                  </div>
                </div>

                <div className="grid grid-cols-1 gap-2.5 sm:grid-cols-12">
                  <div className="sm:col-span-4">
                    <label className="mb-1 block text-[11px] text-muted-foreground">
                      旋钮圆屏卡片标题（ASCII ≤23）
                    </label>
                    <Input
                      maxLength={23}
                      value={testTitle}
                      onChange={(e) => setTestTitle(e.target.value)}
                      placeholder="例如 Build OK"
                    />
                  </div>
                  <div className="sm:col-span-5">
                    <label className="mb-1 block text-[11px] text-muted-foreground">
                      旋钮圆屏卡片正文（ASCII ≤47）
                    </label>
                    <Input
                      maxLength={47}
                      value={testBody}
                      onChange={(e) => setTestBody(e.target.value)}
                      placeholder="例如 CI passed in 38s"
                    />
                  </div>
                  <div className="sm:col-span-3">
                    <label className="mb-1 block text-[11px] text-muted-foreground">
                      卡片图标类别
                    </label>
                    <div className="grid grid-cols-5 gap-1">
                      {(
                        [
                          { id: 1, label: "通" },
                          { id: 2, label: "码" },
                          { id: 3, label: "聊" },
                          { id: 4, label: "警" },
                          { id: 5, label: "钟" },
                        ] as const
                      ).map((ic) => (
                        <button
                          key={ic.id}
                          type="button"
                          onClick={() => setTestIconId(ic.id)}
                          className={`rounded-lg border py-1.5 text-xs transition-colors ${
                            testIconId === ic.id
                              ? "border-primary bg-primary/10 font-medium text-primary"
                              : "border-border/70 bg-background/70 text-muted-foreground hover:bg-muted/50"
                          }`}
                        >
                          {ic.label}
                        </button>
                      ))}
                    </div>
                  </div>
                </div>

                <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/60 pt-2.5">
                  <div className="flex min-w-0 flex-1 items-center gap-1.5 rounded-lg border border-border/70 bg-background/80 px-2.5 py-1.5 font-mono text-[11px] text-muted-foreground">
                    <span className="truncate">{webhookCurl}</span>
                    <CopyButton
                      value={webhookCurl}
                      label="复制 Webhook 命令"
                      copiedLabel="已复制"
                      className="h-6 w-6 shrink-0"
                    />
                  </div>
                  <Button
                    type="button"
                    size="sm"
                    disabled={fireNotifyMutation.isPending}
                    onClick={() => fireNotifyMutation.mutate(undefined)}
                  >
                    <Send className="mr-1.5 h-3.5 w-3.5" />
                    闪键盘 + 震旋钮！
                  </Button>
                </div>
              </div>
            </>
          )}
        </CardContent>
      </Card>
    </>
  );
}
