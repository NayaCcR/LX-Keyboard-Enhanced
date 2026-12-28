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
  SelectMenu,
  StatusBadge,
  Switch,
  useToast,
  type SelectMenuOption,
} from "@nayaccr/ui";
import { AppWindow, Plus, Save, Trash2 } from "lucide-react";
import {
  appWatchGetState,
  appWatchUpdateConfig,
  isTauriRuntime,
  type AppPresetRule,
  type AppWatchSnapshot,
  type ConnectionTarget,
} from "@/lib/tauri";

export function AutoPresetCard({
  target,
  presetNames,
}: {
  target: ConnectionTarget | null;
  presetNames: string[];
}) {
  const { toast } = useToast();
  const desktopReady = isTauriRuntime();
  const [snap, setSnap] = useState<AppWatchSnapshot | null>(null);
  const [rules, setRules] = useState<AppPresetRule[]>([]);
  const [enabled, setEnabled] = useState(false);
  const [saving, setSaving] = useState(false);

  const presetOptions: SelectMenuOption<string>[] = [0, 1, 2, 3].map((i) => ({
    value: String(i),
    label: `预设 #${i + 1} · ${presetNames[i] || `PRESET${i + 1}`}`,
  }));

  useEffect(() => {
    if (!desktopReady) return;
    void appWatchGetState()
      .then((s) => {
        setSnap(s);
        setRules(s.rules);
        setEnabled(s.enabled);
      })
      .catch(() => undefined);

    let unlisten: (() => void) | undefined;
    void listen<AppWatchSnapshot>("lx://app-watch", (ev) => {
      setSnap(ev.payload);
    }).then((fn) => {
      unlisten = fn;
    });
    return () => {
      unlisten?.();
    };
  }, [desktopReady]);

  const persist = async (nextEnabled: boolean, nextRules: AppPresetRule[]) => {
    if (!desktopReady) return;
    setSaving(true);
    try {
      const updated = await appWatchUpdateConfig({
        config: { enabled: nextEnabled, rules: nextRules },
        target,
      });
      setSnap(updated);
      setRules(updated.rules);
      setEnabled(updated.enabled);
      toast({
        title: nextEnabled ? "已开启前台应用自动切旋钮预设" : "已暂停前台应用感知",
        variant: "success",
      });
    } catch (err) {
      toast({
        title: "保存应用联动规则失败",
        description: err instanceof Error ? err.message : String(err),
        variant: "error",
      });
    } finally {
      setSaving(false);
    }
  };

  if (!desktopReady) return null;

  return (
    <Card>
      <CardHeader className="pb-3">
        <div className="flex flex-wrap items-center justify-between gap-2">
          <div className="flex items-center gap-2">
            <AppWindow className="h-4 w-4 text-primary" />
            <CardTitle className="text-base">前台应用自动切换旋钮预设</CardTitle>
            {snap?.currentProcess && enabled && (
              <Badge variant="outline" className="font-mono text-[11px]">
                当前前台：{snap.currentProcess}
              </Badge>
            )}
          </div>
          <div className="flex items-center gap-3">
            <StatusBadge
              status={enabled ? "healthy" : "idle"}
              label={enabled ? "后台感知中" : "已关闭 (0% 占用)"}
            />
            <Switch
              checked={enabled}
              disabled={saving}
              onCheckedChange={(v) => {
                setEnabled(v);
                void persist(v, rules);
              }}
            />
          </div>
        </div>
        <CardDescription>
          自动识别 Windows 当前活动窗口（如剪映、Premiere、Photoshop、Figma、VS Code），无感切换旋钮自定义预设与 FOC 阻尼手感。
        </CardDescription>
      </CardHeader>

      <CardContent className="space-y-3">
        {snap?.message && (
          <div className="rounded-lg border border-border/70 bg-muted/25 px-3 py-1.5 text-xs text-muted-foreground">
            {snap.message}
          </div>
        )}

        <div className="space-y-2">
          {rules.map((rule, idx) => (
            <div
              key={rule.id}
              className="grid grid-cols-1 items-center gap-2 rounded-xl border border-border/75 bg-background/70 p-2.5 sm:grid-cols-12"
            >
              <div className="flex items-center gap-2 sm:col-span-3">
                <Switch
                  size="sm"
                  checked={rule.enabled}
                  onCheckedChange={(v) =>
                    setRules((prev) =>
                      prev.map((r, i) => (i === idx ? { ...r, enabled: v } : r))
                    )
                  }
                />
                <Input
                  value={rule.label}
                  onChange={(e) =>
                    setRules((prev) =>
                      prev.map((r, i) => (i === idx ? { ...r, label: e.target.value } : r))
                    )
                  }
                  placeholder="场景名"
                  className="h-8 text-xs"
                />
              </div>

              <div className="sm:col-span-5">
                <Input
                  value={rule.processNames}
                  onChange={(e) =>
                    setRules((prev) =>
                      prev.map((r, i) =>
                        i === idx ? { ...r, processNames: e.target.value } : r
                      )
                    )
                  }
                  placeholder="逗号分隔进程名，如 Photoshop.exe,Figma.exe"
                  className="h-8 font-mono text-xs"
                />
              </div>

              <div className="sm:col-span-3">
                <SelectMenu
                  fullWidth
                  size="sm"
                  searchable={false}
                  ariaLabel="选择目标预设"
                  value={String(rule.presetIndex)}
                  options={presetOptions}
                  onValueChange={(val) =>
                    setRules((prev) =>
                      prev.map((r, i) =>
                        i === idx ? { ...r, presetIndex: Number(val) } : r
                      )
                    )
                  }
                />
              </div>

              <div className="flex justify-end sm:col-span-1">
                <Button
                  type="button"
                  size="sm"
                  variant="ghost"
                  onClick={() => setRules((prev) => prev.filter((_, i) => i !== idx))}
                  title="删除规则"
                >
                  <Trash2 className="h-3.5 w-3.5 text-destructive" />
                </Button>
              </div>
            </div>
          ))}
        </div>

        <div className="flex flex-wrap items-center justify-between gap-2 border-t border-border/60 pt-2.5">
          <Button
            type="button"
            variant="outline"
            size="sm"
            onClick={() =>
              setRules((prev) => [
                ...prev,
                {
                  id: `custom_${Date.now()}`,
                  label: "自定义场景",
                  processNames: "app.exe",
                  presetIndex: 0,
                  enabled: true,
                },
              ])
            }
          >
            <Plus className="mr-1.5 h-3.5 w-3.5" />
            新增规则
          </Button>
          <Button
            type="button"
            size="sm"
            disabled={saving}
            onClick={() => void persist(enabled, rules)}
          >
            <Save className="mr-1.5 h-3.5 w-3.5" />
            {saving ? "保存中…" : "保存应用联动规则"}
          </Button>
        </div>
      </CardContent>
    </Card>
  );
}
