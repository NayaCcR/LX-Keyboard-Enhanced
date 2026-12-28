import React, { createContext, useCallback, useContext, useEffect, useMemo, useState } from "react";
import {
  DEFAULT_CHANNEL_REPOS,
  setBackendDeveloperMode,
  type DeveloperApiStatus,
  type ReleaseChannel,
} from "@/lib/tauri";

const PREFS_STORAGE_KEY = "lx_app_preferences_v1";
const LEGACY_REPO_STORAGE_KEY = "lx_firmware_channel_repos_v1";

export const RELEASE_CHANNEL_META: Record<
  ReleaseChannel,
  { label: string; shortLabel: string; placeholder: string; defaultUrl: string }
> = {
  github: {
    label: "GitHub（官方主仓）",
    shortLabel: "GitHub",
    placeholder: "NayaCcR/LX-Keyboard-Enhanced",
    defaultUrl: "https://github.com/NayaCcR/LX-Keyboard-Enhanced",
  },
  gitee: {
    label: "Gitee（国内镜像）",
    shortLabel: "Gitee",
    placeholder: "liu-xueyang/LX-Keyboard-Enhanced",
    defaultUrl: "https://gitee.com/liu-xueyang/LX-Keyboard-Enhanced",
  },
  cnb: {
    label: "CNB（云原生镜像）",
    shortLabel: "CNB",
    placeholder: "NayaCcR/LX-Keyboard-Enhanced",
    defaultUrl: "https://cnb.cool/NayaCcR/LX-Keyboard-Enhanced",
  },
};

interface StoredPreferences {
  developerMode: boolean;
  firmwareChannel: ReleaseChannel;
  channelRepos: Record<ReleaseChannel, string>;
}

function loadInitialPreferences(): StoredPreferences {
  let legacyRepos: Partial<Record<ReleaseChannel, string>> = {};
  try {
    const legacyRaw = window.localStorage.getItem(LEGACY_REPO_STORAGE_KEY);
    if (legacyRaw) {
      legacyRepos = JSON.parse(legacyRaw) as Partial<Record<ReleaseChannel, string>>;
    }
  } catch {
    /* ignore */
  }

  try {
    const raw = window.localStorage.getItem(PREFS_STORAGE_KEY);
    if (raw) {
      const parsed = JSON.parse(raw) as Partial<StoredPreferences>;
      const ch =
        parsed.firmwareChannel === "github" ||
        parsed.firmwareChannel === "gitee" ||
        parsed.firmwareChannel === "cnb"
          ? parsed.firmwareChannel
          : "github";
      return {
        developerMode: Boolean(parsed.developerMode),
        firmwareChannel: ch,
        channelRepos: {
          github:
            parsed.channelRepos?.github?.trim() ||
            legacyRepos.github?.trim() ||
            DEFAULT_CHANNEL_REPOS.github,
          gitee:
            parsed.channelRepos?.gitee?.trim() ||
            legacyRepos.gitee?.trim() ||
            DEFAULT_CHANNEL_REPOS.gitee,
          cnb:
            parsed.channelRepos?.cnb?.trim() ||
            legacyRepos.cnb?.trim() ||
            DEFAULT_CHANNEL_REPOS.cnb,
        },
      };
    }
  } catch {
    /* ignore */
  }

  return {
    developerMode: false,
    firmwareChannel: "github",
    channelRepos: {
      github: legacyRepos.github?.trim() || DEFAULT_CHANNEL_REPOS.github,
      gitee: legacyRepos.gitee?.trim() || DEFAULT_CHANNEL_REPOS.gitee,
      cnb: legacyRepos.cnb?.trim() || DEFAULT_CHANNEL_REPOS.cnb,
    },
  };
}

function persistPreferences(next: StoredPreferences) {
  try {
    window.localStorage.setItem(PREFS_STORAGE_KEY, JSON.stringify(next));
  } catch {
    /* ignore quota error */
  }
}

export interface AppPreferencesContextValue {
  developerMode: boolean;
  setDeveloperMode: (enabled: boolean) => void;
  devApiStatus: DeveloperApiStatus | null;
  firmwareChannel: ReleaseChannel;
  setFirmwareChannel: (channel: ReleaseChannel) => void;
  channelRepos: Record<ReleaseChannel, string>;
  updateChannelRepo: (channel: ReleaseChannel, repo: string) => void;
  resetDefaultChannelRepo: (channel: ReleaseChannel) => void;
  resetDefaultGithubRepo: () => void;
  settingsOpen: boolean;
  setSettingsOpen: (open: boolean) => void;
  openSettings: () => void;
}

const AppPreferencesContext = createContext<AppPreferencesContextValue | null>(null);

export function AppPreferencesProvider({ children }: { children: React.ReactNode }) {
  const [prefs, setPrefs] = useState<StoredPreferences>(loadInitialPreferences);
  const [settingsOpen, setSettingsOpen] = useState(false);
  const [devApiStatus, setDevApiStatus] = useState<DeveloperApiStatus | null>(null);

  useEffect(() => {
    void setBackendDeveloperMode(prefs.developerMode)
      .then((st) => setDevApiStatus(st))
      .catch(() => {
        /* ignore in browser preview */
      });
  }, [prefs.developerMode]);

  const setDeveloperMode = useCallback((enabled: boolean) => {
    setPrefs((prev) => {
      const next = { ...prev, developerMode: enabled };
      persistPreferences(next);
      return next;
    });
  }, []);

  const setFirmwareChannel = useCallback((channel: ReleaseChannel) => {
    setPrefs((prev) => {
      const next = { ...prev, firmwareChannel: channel };
      persistPreferences(next);
      return next;
    });
  }, []);

  const updateChannelRepo = useCallback((channel: ReleaseChannel, repo: string) => {
    setPrefs((prev) => {
      const next = {
        ...prev,
        channelRepos: { ...prev.channelRepos, [channel]: repo },
      };
      persistPreferences(next);
      return next;
    });
  }, []);

  const resetDefaultChannelRepo = useCallback((channel: ReleaseChannel) => {
    setPrefs((prev) => {
      const next = {
        ...prev,
        channelRepos: { ...prev.channelRepos, [channel]: DEFAULT_CHANNEL_REPOS[channel] },
      };
      persistPreferences(next);
      return next;
    });
  }, []);

  const resetDefaultGithubRepo = useCallback(() => {
    resetDefaultChannelRepo("github");
  }, [resetDefaultChannelRepo]);

  const openSettings = useCallback(() => setSettingsOpen(true), []);

  const value = useMemo<AppPreferencesContextValue>(
    () => ({
      developerMode: prefs.developerMode,
      setDeveloperMode,
      devApiStatus,
      firmwareChannel: prefs.firmwareChannel,
      setFirmwareChannel,
      channelRepos: prefs.channelRepos,
      updateChannelRepo,
      resetDefaultChannelRepo,
      resetDefaultGithubRepo,
      settingsOpen,
      setSettingsOpen,
      openSettings,
    }),
    [
      openSettings,
      devApiStatus,
      prefs.channelRepos,
      prefs.developerMode,
      prefs.firmwareChannel,
      resetDefaultChannelRepo,
      resetDefaultGithubRepo,
      setDeveloperMode,
      setFirmwareChannel,
      settingsOpen,
      updateChannelRepo,
    ]
  );

  return (
    <AppPreferencesContext.Provider value={value}>
      {children}
    </AppPreferencesContext.Provider>
  );
}

export function useAppPreferences(): AppPreferencesContextValue {
  const ctx = useContext(AppPreferencesContext);
  if (!ctx) {
    throw new Error("useAppPreferences must be used within AppPreferencesProvider");
  }
  return ctx;
}
