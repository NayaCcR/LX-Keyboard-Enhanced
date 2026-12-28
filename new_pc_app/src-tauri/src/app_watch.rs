//! Windows foreground-window watcher that automatically switches the motorized FOC knob's
//! active preset (MEDIA / TIMELINE / BRUSH / SCROLL) when the user focuses matching apps.

use std::fs;
use std::path::PathBuf;
use std::sync::{Arc, Condvar, Mutex};
use std::thread;
use std::time::Duration;

use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Emitter};
use windows::core::PWSTR;
use windows::Win32::Foundation::CloseHandle;
use windows::Win32::System::Threading::{
    OpenProcess, QueryFullProcessImageNameW, PROCESS_NAME_WIN32, PROCESS_QUERY_LIMITED_INFORMATION,
};
use windows::Win32::UI::WindowsAndMessaging::{GetForegroundWindow, GetWindowThreadProcessId};

use crate::knob::{KnobActionInput, KnobService};
use crate::v3::ConnectionTarget;

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AppPresetRule {
    pub id: String,
    /// Comma-separated process executable names (case-insensitive), e.g. `"JianyingPro.exe,Resolve.exe"`
    pub process_names: String,
    pub label: String,
    pub preset_index: u8,
    pub enabled: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct AppWatchConfig {
    pub enabled: bool,
    pub rules: Vec<AppPresetRule>,
}

impl Default for AppWatchConfig {
    fn default() -> Self {
        Self {
            enabled: false,
            rules: vec![
                AppPresetRule {
                    id: "video".to_string(),
                    process_names: "JianyingPro.exe,Adobe Premiere Pro.exe,Resolve.exe,AfterFX.exe,audacity.exe".to_string(),
                    label: "视频与音频剪辑".to_string(),
                    preset_index: 1, // TIMELINE
                    enabled: true,
                },
                AppPresetRule {
                    id: "design".to_string(),
                    process_names: "Photoshop.exe,Figma.exe,CLIPStudioPaint.exe,blender.exe,Illustrator.exe,krita.exe".to_string(),
                    label: "绘图与 3D 创作".to_string(),
                    preset_index: 2, // BRUSH
                    enabled: true,
                },
                AppPresetRule {
                    id: "code_web".to_string(),
                    process_names: "Code.exe,chrome.exe,msedge.exe,firefox.exe,WeChat.exe,Obsidian.exe".to_string(),
                    label: "编码与网页阅读".to_string(),
                    preset_index: 3, // SCROLL
                    enabled: true,
                },
                AppPresetRule {
                    id: "media".to_string(),
                    process_names: "Spotify.exe,cloudmusic.exe,QQMusic.exe,PotPlayerMini64.exe,vlc.exe".to_string(),
                    label: "音乐与影音播放".to_string(),
                    preset_index: 0, // MEDIA
                    enabled: true,
                },
            ],
        }
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AppWatchSnapshot {
    pub enabled: bool,
    pub rules: Vec<AppPresetRule>,
    pub current_process: Option<String>,
    pub matched_rule_label: Option<String>,
    pub last_switched_preset: Option<u8>,
    pub message: String,
}

fn config_path() -> Option<PathBuf> {
    std::env::var_os("APPDATA").map(|dir| {
        PathBuf::from(dir)
            .join("LXKeyboardDesktop")
            .join("app_watch.json")
    })
}

fn load_config() -> AppWatchConfig {
    config_path()
        .and_then(|p| fs::read_to_string(p).ok())
        .and_then(|s| serde_json::from_str::<AppWatchConfig>(&s).ok())
        .unwrap_or_default()
}

fn save_config(cfg: &AppWatchConfig) {
    if let Some(path) = config_path() {
        if let Some(parent) = path.parent() {
            let _ = fs::create_dir_all(parent);
        }
        if let Ok(json) = serde_json::to_string_pretty(cfg) {
            let _ = fs::write(path, json);
        }
    }
}

pub fn match_process_rule<'a>(
    process_name: &str,
    rules: &'a [AppPresetRule],
) -> Option<&'a AppPresetRule> {
    let target = process_name.trim().to_ascii_lowercase();
    if target.is_empty() {
        return None;
    }
    for rule in rules {
        if !rule.enabled || rule.preset_index >= 4 {
            continue;
        }
        for pat in rule.process_names.split(|c| c == ',' || c == ';' || c == '|') {
            let p = pat.trim().to_ascii_lowercase();
            if !p.is_empty() && (target == p || target == format!("{p}.exe")) {
                return Some(rule);
            }
        }
    }
    None
}

fn query_foreground_process_name() -> Option<String> {
    unsafe {
        let hwnd = GetForegroundWindow();
        if hwnd.0.is_null() {
            return None;
        }
        let mut pid = 0u32;
        GetWindowThreadProcessId(hwnd, Some(&mut pid));
        if pid == 0 {
            return None;
        }
        let Ok(handle) = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, false, pid) else {
            return None;
        };
        let mut buf = vec![0u16; 512];
        let mut len = buf.len() as u32;
        let ok = QueryFullProcessImageNameW(
            handle,
            PROCESS_NAME_WIN32,
            PWSTR(buf.as_mut_ptr()),
            &mut len,
        )
        .is_ok();
        let _ = CloseHandle(handle);
        if !ok || len == 0 {
            return None;
        }
        let full = String::from_utf16_lossy(&buf[..len as usize]);
        full.rsplit(['\\', '/']).next().map(|s| s.to_string())
    }
}

struct WatchState {
    config: AppWatchConfig,
    target: Option<ConnectionTarget>,
    app: Option<AppHandle>,
    current_process: Option<String>,
    matched_rule_label: Option<String>,
    last_switched_preset: Option<u8>,
    message: String,
}

pub struct AppWatchService {
    inner: Arc<(Mutex<WatchState>, Condvar)>,
}

impl AppWatchService {
    pub fn new(device_lock: Arc<Mutex<()>>, knob: Arc<KnobService>) -> Arc<Self> {
        let cfg = load_config();
        let state = WatchState {
            config: cfg,
            target: None,
            app: None,
            current_process: None,
            matched_rule_label: None,
            last_switched_preset: None,
            message: "前台应用自动切换已就绪".to_string(),
        };
        let inner = Arc::new((Mutex::new(state), Condvar::new()));
        let svc = Arc::new(Self {
            inner: Arc::clone(&inner),
        });

        let bg = Arc::clone(&inner);
        thread::spawn(move || {
            let mut pending_preset: Option<u8> = None;
            let mut stable_ticks: u8 = 0;

            loop {
                let (enabled, rules, target) = {
                    let (lock, cvar) = &*bg;
                    let mut st = lock.lock().unwrap_or_else(|e| e.into_inner());
                    while !st.config.enabled {
                        pending_preset = None;
                        stable_ticks = 0;
                        st = cvar.wait(st).unwrap_or_else(|e| e.into_inner());
                    }
                    (
                        st.config.enabled,
                        st.config.rules.clone(),
                        st.target.clone(),
                    )
                };
                if !enabled {
                    continue;
                }

                thread::sleep(Duration::from_millis(700));

                let proc_name = query_foreground_process_name();
                let matched = proc_name
                    .as_deref()
                    .and_then(|p| match_process_rule(p, &rules))
                    .cloned();

                let mut emit_snap: Option<(AppHandle, AppWatchSnapshot)> = None;
                let mut switch_to: Option<(u8, String, String)> = None;

                {
                    let (lock, _) = &*bg;
                    let mut st = lock.lock().unwrap_or_else(|e| e.into_inner());
                    if !st.config.enabled {
                        continue;
                    }
                    let proc_changed = st.current_process != proc_name;
                    st.current_process = proc_name.clone();
                    st.matched_rule_label = matched.as_ref().map(|r| r.label.clone());

                    if let Some(ref rule) = matched {
                        if pending_preset == Some(rule.preset_index) {
                            stable_ticks = stable_ticks.saturating_add(1);
                        } else {
                            pending_preset = Some(rule.preset_index);
                            stable_ticks = 1;
                        }
                        if stable_ticks == 2 && st.last_switched_preset != Some(rule.preset_index) {
                            switch_to = Some((
                                rule.preset_index,
                                rule.label.clone(),
                                proc_name.clone().unwrap_or_default(),
                            ));
                        }
                    } else {
                        pending_preset = None;
                        stable_ticks = 0;
                    }

                    if proc_changed {
                        if let Some(ref app) = st.app {
                            emit_snap = Some((app.clone(), build_snapshot(&st)));
                        }
                    }
                }

                if let Some((preset_idx, rule_label, pname)) = switch_to {
                    if let Ok(_guard) = device_lock.try_lock() {
                        let res = knob.execute_action(
                            target.clone(),
                            KnobActionInput::SelectPreset {
                                preset_index: Some(preset_idx),
                                custom_mode: Some(true),
                            },
                        );
                        let (lock, _) = &*bg;
                        let mut st = lock.lock().unwrap_or_else(|e| e.into_inner());
                        match res {
                            Ok(_) => {
                                st.last_switched_preset = Some(preset_idx);
                                st.message = format!(
                                    "检测到 {pname}（{rule_label}），已自动切换旋钮至预设 #{}",
                                    preset_idx + 1
                                );
                            }
                            Err(e) => {
                                st.message = format!("自动切预设等待设备在线：{e}");
                            }
                        }
                        if let Some(ref app) = st.app {
                            emit_snap = Some((app.clone(), build_snapshot(&st)));
                        }
                    }
                }

                if let Some((app, snap)) = emit_snap {
                    let _ = app.emit("lx://app-watch", snap);
                }
            }
        });

        svc
    }

    pub fn bind_app_handle(&self, app: AppHandle) {
        let (lock, _) = &*self.inner;
        if let Ok(mut st) = lock.lock() {
            st.app = Some(app);
        }
    }

    pub fn snapshot(&self) -> AppWatchSnapshot {
        let (lock, _) = &*self.inner;
        let st = lock.lock().unwrap_or_else(|e| e.into_inner());
        build_snapshot(&st)
    }

    pub fn update_config(
        &self,
        config: AppWatchConfig,
        target: Option<ConnectionTarget>,
    ) -> AppWatchSnapshot {
        save_config(&config);
        let (lock, cvar) = &*self.inner;
        let mut st = lock.lock().unwrap_or_else(|e| e.into_inner());
        let was_enabled = st.config.enabled;
        st.config = config;
        if target.is_some() {
            st.target = target;
        }
        if !st.config.enabled {
            st.last_switched_preset = None;
            st.message = "前台应用自动切换已暂停（0% 后台占用）".to_string();
        } else if !was_enabled {
            st.last_switched_preset = None;
            st.message = "前台应用感知已开启，切换窗口时自动匹配旋钮预设".to_string();
        }
        let snap = build_snapshot(&st);
        let app = st.app.clone();
        cvar.notify_all();
        drop(st);
        if let Some(app) = app {
            let _ = app.emit("lx://app-watch", snap.clone());
        }
        snap
    }
}

fn build_snapshot(st: &WatchState) -> AppWatchSnapshot {
    AppWatchSnapshot {
        enabled: st.config.enabled,
        rules: st.config.rules.clone(),
        current_process: st.current_process.clone(),
        matched_rule_label: st.matched_rule_label.clone(),
        last_switched_preset: st.last_switched_preset,
        message: st.message.clone(),
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn matches_process_names_case_insensitively() {
        let cfg = AppWatchConfig::default();
        let r1 = match_process_rule("JianyingPro.exe", &cfg.rules).expect("match jianying");
        assert_eq!(r1.preset_index, 1);
        let r2 = match_process_rule("photoshop.exe", &cfg.rules).expect("match photoshop");
        assert_eq!(r2.preset_index, 2);
        let r3 = match_process_rule("CODE.EXE", &cfg.rules).expect("match vscode");
        assert_eq!(r3.preset_index, 3);
        assert!(match_process_rule("notepad.exe", &cfg.rules).is_none());
    }
}
