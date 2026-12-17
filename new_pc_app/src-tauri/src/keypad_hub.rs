//! Smart Magnetic Companion Keypad (`ESP32-P4` + `ESP32-C6`) Desktop Hub Service.
//!
//! Replaces the standalone Python `zhinengtiPC` tool inside the unified Tauri desktop app:
//! - `UDP :3232` `"HUBKB"` auto-discovery + pure-Rust RFC 6455 WebSocket client (`ws://<ip>:80/ws`)
//! - Live hot-swap top-module (`"screen"` <-> `"matrix"`) & magnetic side (`"left"` <-> `"right"`) events
//! - Pure-Rust Win32 `SendInput` wireless HID key / macro / media injection
//! - Pure-Rust 1 Hz PC telemetry (`CPU / RAM / Net KB/s`) + Windows SMTC Now-Playing song push
//! - Complete REST client for `/api/config`, `/api/macro`, `/api/keymap`, `/api/usb/devices`,
//!   `/api/fs/*` wireless USB HUB file explorer + speed test, `/api/bg/*` RGB565 wallpaper, and AI voice.

use std::collections::VecDeque;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::net::{SocketAddr, TcpStream, ToSocketAddrs, UdpSocket};
use std::path::Path;
use std::sync::mpsc::{self, Receiver, Sender};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use reqwest::blocking::Client;
use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use tauri::{AppHandle, Emitter};

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct DiscoveredKeypad {
    pub name: String,
    pub ip: String,
    pub port: u16,
    pub fw: String,
    pub module: String, /* "screen" | "matrix" */
    pub side: String,   /* "right" | "left" */
    pub last_seen_ms: u64,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadDeviceStatus {
    pub wifi: bool,
    pub ip: String,
    pub ap: String,
    pub rssi: i32,
    pub usb_count: u32,
    pub msc: bool,
    pub msc_name: String,
    pub msc_gb: f64,
    pub voice: String,
    pub uptime: u64,
    pub heap_kb: u32,
    pub module: String,     /* "screen" | "matrix" */
    pub module_mode: u8,    /* 0=auto, 1=screen, 2=matrix */
    pub side: String,       /* "right" | "left" */
    pub gt911: bool,
    pub usb_role: String,   /* "wireless" | "wired" */
    pub pressed_mask: u32,
}

#[derive(Debug, Clone, Default, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct PcTelemetrySnapshot {
    pub cpu: f32,
    pub mem: f32,
    pub mem_used_mb: u64,
    pub mem_total_mb: u64,
    pub net_up_kbps: f32,
    pub net_down_kbps: f32,
    pub title: String,
    pub artist: String,
    pub playing: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct VoiceChatEntry {
    pub timestamp_ms: u64,
    pub role: String, /* "user" | "reply" | "state" */
    pub text: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadMacroStep {
    #[serde(rename = "mod")]
    pub modifier: u8,
    pub key: u8,
    pub delay: u32,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadMacroItem {
    pub name: String,
    pub steps: Vec<KeypadMacroStep>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadKeyBinding {
    pub index: usize,
    pub label: String,
    #[serde(rename = "mod")]
    pub modifier: u8,
    pub key: u8,
    pub macro_name: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadUsbDeviceEntry {
    pub addr: u32,
    pub vid: u16,
    pub pid: u16,
    pub dev_class: u8,
    pub speed: u8,
    pub product: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadUsbOverview {
    pub devices: Vec<KeypadUsbDeviceEntry>,
    pub msc: bool,
    pub msc_name: String,
    pub msc_bytes: u64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadFsEntry {
    pub name: String,
    pub dir: bool,
    pub size: u64,
    pub mtime: i64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadFsListResponse {
    pub path: String,
    pub total_bytes: u64,
    pub free_bytes: u64,
    pub entries: Vec<KeypadFsEntry>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadTransferStats {
    pub files_count: usize,
    pub total_bytes: u64,
    pub elapsed_ms: u64,
    pub speed_kbps: f64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadSpeedTestResult {
    pub target_root: String,
    pub test_bytes: u64,
    pub write_kbps: f64,
    pub read_kbps: f64,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadHubSnapshot {
    pub connected: bool,
    pub connecting: bool,
    pub simulated: bool,
    pub host: String,
    pub port: u16,
    pub auto_connect: bool,
    pub push_stats: bool,
    pub inject_keys: bool,
    pub last_error: Option<String>,
    pub discovered: Vec<DiscoveredKeypad>,
    pub status: Option<KeypadDeviceStatus>,
    pub pc_telemetry: PcTelemetrySnapshot,
    pub voice_logs: Vec<VoiceChatEntry>,
    pub pressed_mask: u32,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KeypadRealtimeEvent {
    pub kind: String, /* "connected" | "disconnected" | "module" | "status" | "matrix_key" | "voice" | "usb" */
    pub host: String,
    pub module: String,
    pub side: String,
    pub key_index: Option<usize>,
    pub key_pressed: Option<bool>,
    pub message: Option<String>,
}

struct HubInner {
    connected: bool,
    connecting: bool,
    simulated: bool,
    sim_usb_plugged: bool,
    sim_config: Value,
    sim_keymap: Vec<KeypadKeyBinding>,
    sim_started_at: Instant,
    host: String,
    port: u16,
    auto_connect: bool,
    push_stats: bool,
    inject_keys: bool,
    last_error: Option<String>,
    discovered: Vec<DiscoveredKeypad>,
    status: Option<KeypadDeviceStatus>,
    pc_telemetry: PcTelemetrySnapshot,
    voice_logs: VecDeque<VoiceChatEntry>,
    cached_macros: Vec<KeypadMacroItem>,
    pressed_mask: u32,
    ws_tx: Option<Sender<WsCommand>>,
    connect_epoch: u64,
}

enum WsCommand {
    SendText(String),
    Close,
}

pub struct KeypadHubService {
    inner: Arc<Mutex<HubInner>>,
    app_slot: Arc<Mutex<Option<AppHandle>>>,
}

impl Default for KeypadHubService {
    fn default() -> Self {
        Self::new()
    }
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn http_client(timeout_secs: u64) -> Result<Client, String> {
    Client::builder()
        .timeout(Duration::from_secs(timeout_secs))
        .connect_timeout(Duration::from_secs(4))
        .build()
        .map_err(|e| format!("创建小键盘 HTTP 客户端失败：{e}"))
}

fn default_sim_macros() -> Vec<KeypadMacroItem> {
    vec![
        KeypadMacroItem {
            name: "复制".to_string(),
            steps: vec![KeypadMacroStep { modifier: 1, key: 0x06, delay: 30 }],
        },
        KeypadMacroItem {
            name: "粘贴".to_string(),
            steps: vec![KeypadMacroStep { modifier: 1, key: 0x19, delay: 30 }],
        },
        KeypadMacroItem {
            name: "剪切".to_string(),
            steps: vec![KeypadMacroStep { modifier: 1, key: 0x1B, delay: 30 }],
        },
        KeypadMacroItem {
            name: "保存".to_string(),
            steps: vec![KeypadMacroStep { modifier: 1, key: 0x16, delay: 30 }],
        },
    ]
}

fn default_sim_config() -> Value {
    json!({
        "wifi_ssid": "LX-Studio-5G",
        "wifi_pass": "******",
        "hostname": "hubkeyboard-sim",
        "stt_base": "https://api.openai.com/v1",
        "stt_key": "******",
        "stt_model": "whisper-1",
        "llm_base": "https://api.deepseek.com/v1",
        "llm_key": "******",
        "llm_model": "deepseek-chat",
        "tts_base": "https://api.openai.com/v1",
        "tts_key": "******",
        "tts_model": "tts-1",
        "tts_voice": "alloy",
        "system_prompt": "你是一个运行在智能键盘上的中文语音助手。回答简洁、口语化。",
        "weather_city": "深圳",
        "latitude": 22.5431,
        "longitude": 114.0579,
        "utc_offset_min": 480,
        "volume": 72,
        "mic_gain_db": 30,
        "brightness": 85,
        "keyboard_link": 0,
        "led_on": 1,
        "led_mode": 4,
        "led_brightness": 65,
        "led_hue": 160,
        "led_speed": 55,
        "led_count": 100,
        "led_sensitivity": 50,
        "bg_path": "",
        "module_mode": 0,
        "dock_side": 0,
        "active_module": "screen",
        "gt911": true,
        "ap_ssid": "HubKeyboard-SIM"
    })
}

fn ensure_sim_sandbox_dirs() -> Result<(std::path::PathBuf, std::path::PathBuf), String> {
    let base = std::env::var_os("LOCALAPPDATA")
        .map(std::path::PathBuf::from)
        .unwrap_or_else(std::env::temp_dir)
        .join("LXKeyboardDesktop")
        .join("sim_keypad");
    let storage = base.join("storage");
    let usb = base.join("usb");
    fs::create_dir_all(&storage).map_err(|e| format!("创建仿真 /storage 目录失败：{e}"))?;
    fs::create_dir_all(&usb).map_err(|e| format!("创建仿真 /usb 目录失败：{e}"))?;
    let readme = usb.join("README_虚拟U盘测试.txt");
    if !readme.exists() {
        let _ = fs::write(
            &readme,
            "这是上位机内置的虚拟 CH637X 无线 U 盘仿真目录，您可以自由测试上传、下载、新建文件夹与读写测速！\n",
        );
    }
    Ok((storage, usb))
}

impl KeypadHubService {
    pub fn new() -> Self {
        let inner = Arc::new(Mutex::new(HubInner {
            connected: false,
            connecting: false,
            simulated: false,
            sim_usb_plugged: true,
            sim_config: default_sim_config(),
            sim_keymap: default_keymap_21(),
            sim_started_at: Instant::now(),
            host: String::new(),
            port: 80,
            auto_connect: true,
            push_stats: true,
            inject_keys: true,
            last_error: None,
            discovered: Vec::new(),
            status: None,
            pc_telemetry: PcTelemetrySnapshot::default(),
            voice_logs: VecDeque::with_capacity(40),
            cached_macros: default_sim_macros(),
            pressed_mask: 0,
            ws_tx: None,
            connect_epoch: 0,
        }));
        let app_slot = Arc::new(Mutex::new(None));

        let svc = Self {
            inner: Arc::clone(&inner),
            app_slot: Arc::clone(&app_slot),
        };
        svc.spawn_discovery_thread();
        svc.spawn_telemetry_thread();
        svc
    }

    pub fn bind_app_handle(&self, app: AppHandle) {
        if let Ok(mut g) = self.app_slot.lock() {
            *g = Some(app);
        }
    }

    pub fn snapshot(&self) -> KeypadHubSnapshot {
        let now = now_ms();
        let mut g = self.inner.lock().unwrap();
        g.discovered.retain(|d| now.saturating_sub(d.last_seen_ms) <= 15_000);
        if g.simulated {
            let up = g.sim_started_at.elapsed().as_secs();
            if let Some(st) = g.status.as_mut() {
                st.uptime = up;
            }
        }
        KeypadHubSnapshot {
            connected: g.connected,
            connecting: g.connecting,
            simulated: g.simulated,
            host: g.host.clone(),
            port: g.port,
            auto_connect: g.auto_connect,
            push_stats: g.push_stats,
            inject_keys: g.inject_keys,
            last_error: g.last_error.clone(),
            discovered: g.discovered.clone(),
            status: g.status.clone(),
            pc_telemetry: g.pc_telemetry.clone(),
            voice_logs: g.voice_logs.iter().cloned().collect(),
            pressed_mask: g.pressed_mask,
        }
    }

    pub fn set_options(
        &self,
        auto_connect: Option<bool>,
        push_stats: Option<bool>,
        inject_keys: Option<bool>,
    ) -> KeypadHubSnapshot {
        {
            let mut g = self.inner.lock().unwrap();
            if let Some(v) = auto_connect {
                g.auto_connect = v;
            }
            if let Some(v) = push_stats {
                g.push_stats = v;
            }
            if let Some(v) = inject_keys {
                g.inject_keys = v;
            }
        }
        self.snapshot()
    }

    pub fn connect(&self, host: String, port: u16) -> Result<KeypadHubSnapshot, String> {
        let trimmed = host.trim().to_string();
        if trimmed.is_empty() {
            return Err("请输入小键盘 IP 地址或主机名（如 192.168.4.1）。".to_string());
        }
        let target_port = if port == 0 { 80 } else { port };
        let epoch = {
            let mut g = self.inner.lock().unwrap();
            if let Some(old_tx) = g.ws_tx.take() {
                let _ = old_tx.send(WsCommand::Close);
            }
            g.connect_epoch = g.connect_epoch.wrapping_add(1);
            g.simulated = false;
            g.host = trimmed.clone();
            g.port = target_port;
            g.connecting = true;
            g.connected = false;
            g.last_error = None;
            g.connect_epoch
        };

        let inner = Arc::clone(&self.inner);
        let app_slot = Arc::clone(&self.app_slot);
        thread::spawn(move || {
            run_ws_session(inner, app_slot, trimmed, target_port, epoch);
        });

        // Give fast LAN connections up to 250ms so immediate snapshot already reflects connected state when possible
        for _ in 0..10 {
            thread::sleep(Duration::from_millis(25));
            let g = self.inner.lock().unwrap();
            if g.connect_epoch != epoch || g.connected || !g.connecting {
                break;
            }
        }
        Ok(self.snapshot())
    }

    pub fn disconnect(&self) -> KeypadHubSnapshot {
        let prev_host;
        let prev_mod;
        let prev_side;
        {
            let mut g = self.inner.lock().unwrap();
            g.auto_connect = false;
            g.connect_epoch = g.connect_epoch.wrapping_add(1);
            prev_host = g.host.clone();
            prev_mod = g
                .status
                .as_ref()
                .map(|s| s.module.clone())
                .unwrap_or_else(|| "screen".to_string());
            prev_side = g
                .status
                .as_ref()
                .map(|s| s.side.clone())
                .unwrap_or_else(|| "right".to_string());
            if let Some(tx) = g.ws_tx.take() {
                let _ = tx.send(WsCommand::Close);
            }
            let was_connected = g.connected;
            g.connected = false;
            g.connecting = false;
            g.simulated = false;
            g.pressed_mask = 0;
            drop(g);
            if was_connected {
                emit_keypad_event(
                    &self.app_slot,
                    KeypadRealtimeEvent {
                        kind: "disconnected".to_string(),
                        host: prev_host,
                        module: prev_mod,
                        side: prev_side,
                        key_index: None,
                        key_pressed: None,
                        message: Some("磁吸小键盘无线连接已断开".to_string()),
                    },
                );
            }
        }
        self.snapshot()
    }

    pub fn is_simulated(&self) -> bool {
        self.inner.lock().map(|g| g.simulated).unwrap_or(false)
    }

    pub fn sim_trigger(
        &self,
        action: String,
        key_index: Option<usize>,
    ) -> Result<KeypadHubSnapshot, String> {
        let _ = ensure_sim_sandbox_dirs()?;
        match action.as_str() {
            "snap_left" | "snap_right" => {
                let side = if action == "snap_left" { "left" } else { "right" };
                let (was_sim_connected, prev_side, cur_mod) = {
                    let mut g = self.inner.lock().unwrap();
                    if let Some(old_tx) = g.ws_tx.take() {
                        let _ = old_tx.send(WsCommand::Close);
                    }
                    g.connect_epoch = g.connect_epoch.wrapping_add(1);
                    let was = g.connected && g.simulated;
                    let ps = g
                        .status
                        .as_ref()
                        .map(|s| s.side.clone())
                        .unwrap_or_else(|| "right".to_string());
                    let cm = g
                        .status
                        .as_ref()
                        .map(|s| s.module.clone())
                        .filter(|m| m == "screen" || m == "matrix")
                        .unwrap_or_else(|| "screen".to_string());
                    g.connected = true;
                    g.connecting = false;
                    g.simulated = true;
                    g.host = "SIM-P4-HUBKB (软件仿真)".to_string();
                    g.port = 80;
                    g.last_error = None;
                    g.sim_started_at = Instant::now();
                    if let Some(obj) = g.sim_config.as_object_mut() {
                        obj.insert("dock_side".to_string(), json!(if side == "left" { 1 } else { 0 }));
                        obj.insert("active_module".to_string(), json!(cm));
                    }
                    g.status = Some(KeypadDeviceStatus {
                        wifi: true,
                        ip: "127.0.0.1".to_string(),
                        ap: "HubKeyboard-SIM".to_string(),
                        rssi: -41,
                        usb_count: if g.sim_usb_plugged { 2 } else { 1 },
                        msc: g.sim_usb_plugged,
                        msc_name: if g.sim_usb_plugged {
                            "Kingston_32G_SIM".to_string()
                        } else {
                            String::new()
                        },
                        msc_gb: if g.sim_usb_plugged { 29.8 } else { 0.0 },
                        voice: "仿真待命".to_string(),
                        uptime: 1,
                        heap_kb: 28640,
                        module: cm.clone(),
                        module_mode: 0,
                        side: side.to_string(),
                        gt911: cm == "screen",
                        usb_role: "wireless".to_string(),
                        pressed_mask: g.pressed_mask,
                    });
                    (was, ps, cm)
                };
                emit_keypad_event(
                    &self.app_slot,
                    KeypadRealtimeEvent {
                        kind: if !was_sim_connected || prev_side != side {
                            "connected".to_string()
                        } else {
                            "module".to_string()
                        },
                        host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                        module: cur_mod,
                        side: side.to_string(),
                        key_index: None,
                        key_pressed: None,
                        message: Some(format!(
                            "软件仿真：磁吸小键盘已从{}吸合",
                            if side == "left" { "左侧触点" } else { "右侧触点" }
                        )),
                    },
                );
            }
            "detach" => {
                return Ok(self.disconnect());
            }
            "swap_screen" | "swap_matrix" => {
                let next_mod = if action == "swap_matrix" { "matrix" } else { "screen" };
                let side = {
                    let mut g = self.inner.lock().unwrap();
                    if !g.simulated || !g.connected {
                        if let Some(old_tx) = g.ws_tx.take() {
                            let _ = old_tx.send(WsCommand::Close);
                        }
                        g.connect_epoch = g.connect_epoch.wrapping_add(1);
                        g.connected = true;
                        g.connecting = false;
                        g.simulated = true;
                        g.host = "SIM-P4-HUBKB (软件仿真)".to_string();
                        g.port = 80;
                    }
                    let cur_side = g
                        .status
                        .as_ref()
                        .map(|s| s.side.clone())
                        .unwrap_or_else(|| "right".to_string());
                    let mut st = g.status.clone().unwrap_or_else(|| KeypadDeviceStatus {
                        wifi: true,
                        ip: "127.0.0.1".to_string(),
                        ap: "HubKeyboard-SIM".to_string(),
                        rssi: -41,
                        usb_count: if g.sim_usb_plugged { 2 } else { 1 },
                        msc: g.sim_usb_plugged,
                        msc_name: "Kingston_32G_SIM".to_string(),
                        msc_gb: 29.8,
                        voice: "仿真待命".to_string(),
                        uptime: 5,
                        heap_kb: 28640,
                        module: next_mod.to_string(),
                        module_mode: if next_mod == "matrix" { 2 } else { 1 },
                        side: cur_side.clone(),
                        gt911: next_mod == "screen",
                        usb_role: "wireless".to_string(),
                        pressed_mask: 0,
                    });
                    st.module = next_mod.to_string();
                    st.gt911 = next_mod == "screen";
                    st.module_mode = if next_mod == "matrix" { 2 } else { 1 };
                    g.status = Some(st);
                    if let Some(obj) = g.sim_config.as_object_mut() {
                        obj.insert("active_module".to_string(), json!(next_mod));
                        obj.insert("gt911".to_string(), json!(next_mod == "screen"));
                        obj.insert(
                            "module_mode".to_string(),
                            json!(if next_mod == "matrix" { 2 } else { 1 }),
                        );
                    }
                    cur_side
                };
                emit_keypad_event(
                    &self.app_slot,
                    KeypadRealtimeEvent {
                        kind: "module".to_string(),
                        host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                        module: next_mod.to_string(),
                        side,
                        key_index: None,
                        key_pressed: None,
                        message: Some(format!("软件仿真：顶部盖板已热更换为 {next_mod}")),
                    },
                );
            }
            "toggle_usb_drive" => {
                let (plugged, m, s) = {
                    let mut g = self.inner.lock().unwrap();
                    g.sim_usb_plugged = !g.sim_usb_plugged;
                    let p = g.sim_usb_plugged;
                    if let Some(st) = g.status.as_mut() {
                        st.msc = p;
                        st.usb_count = if p { 2 } else { 1 };
                        st.msc_name = if p {
                            "Kingston_32G_SIM".to_string()
                        } else {
                            String::new()
                        };
                        st.msc_gb = if p { 29.8 } else { 0.0 };
                    }
                    let m = g
                        .status
                        .as_ref()
                        .map(|x| x.module.clone())
                        .unwrap_or_else(|| "screen".to_string());
                    let s = g
                        .status
                        .as_ref()
                        .map(|x| x.side.clone())
                        .unwrap_or_else(|| "right".to_string());
                    (p, m, s)
                };
                emit_keypad_event(
                    &self.app_slot,
                    KeypadRealtimeEvent {
                        kind: "usb".to_string(),
                        host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                        module: m,
                        side: s,
                        key_index: None,
                        key_pressed: None,
                        message: Some(if plugged {
                            "虚拟 32GB U 盘已插入无线 HUB".to_string()
                        } else {
                            "虚拟 32GB U 盘已从无线 HUB 拔出".to_string()
                        }),
                    },
                );
            }
            "press_key" => {
                let idx = key_index.unwrap_or(0).min(20);
                let (side, binding_opt, macro_steps_opt, allow_inject) = {
                    let mut g = self.inner.lock().unwrap();
                    g.pressed_mask |= 1u32 << idx;
                    let mask = g.pressed_mask;
                    if let Some(st) = g.status.as_mut() {
                        st.pressed_mask = mask;
                    }
                    let side = g
                        .status
                        .as_ref()
                        .map(|s| s.side.clone())
                        .unwrap_or_else(|| "right".to_string());
                    let binding = g.sim_keymap.iter().find(|k| k.index == idx).cloned();
                    let steps = binding.as_ref().and_then(|b| {
                        if b.macro_name.is_empty() {
                            None
                        } else {
                            g.cached_macros
                                .iter()
                                .find(|m| m.name == b.macro_name)
                                .map(|m| m.steps.clone())
                        }
                    });
                    (side, binding, steps, g.inject_keys)
                };
                emit_keypad_event(
                    &self.app_slot,
                    KeypadRealtimeEvent {
                        kind: "matrix_key".to_string(),
                        host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                        module: "matrix".to_string(),
                        side: side.clone(),
                        key_index: Some(idx),
                        key_pressed: Some(true),
                        message: None,
                    },
                );

                let inner_clone = Arc::clone(&self.inner);
                let app_clone = Arc::clone(&self.app_slot);
                thread::spawn(move || {
                    if allow_inject {
                        if let Some(steps) = macro_steps_opt {
                            for st in steps {
                                if st.key != 0 {
                                    win32_inject_hid_key(st.modifier, st.key);
                                }
                                thread::sleep(Duration::from_millis(st.delay.max(10) as u64));
                            }
                        } else if let Some(b) = binding_opt {
                            if b.key != 0 {
                                win32_inject_hid_key(b.modifier, b.key);
                            }
                        }
                    }
                    thread::sleep(Duration::from_millis(150));
                    {
                        let mut g = inner_clone.lock().unwrap();
                        g.pressed_mask &= !(1u32 << idx);
                        let mask = g.pressed_mask;
                        if let Some(st) = g.status.as_mut() {
                            st.pressed_mask = mask;
                        }
                    }
                    emit_keypad_event(
                        &app_clone,
                        KeypadRealtimeEvent {
                            kind: "matrix_key".to_string(),
                            host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                            module: "matrix".to_string(),
                            side,
                            key_index: Some(idx),
                            key_pressed: Some(false),
                            message: None,
                        },
                    );
                });
            }
            other => return Err(format!("未知仿真触发动作：{other}")),
        }
        Ok(self.snapshot())
    }

    pub fn base_url(&self) -> Result<String, String> {
        let g = self.inner.lock().unwrap();
        if g.host.trim().is_empty() {
            return Err("尚未发现或连接磁吸小键盘，请确认小键盘与电脑处于同一局域网（或连接小键盘热点 192.168.4.1）。".to_string());
        }
        Ok(format!("http://{}:{}", g.host.trim(), g.port))
    }

    pub fn refresh_cached_macros(&self, macros: Vec<KeypadMacroItem>) {
        if let Ok(mut g) = self.inner.lock() {
            g.cached_macros = macros;
        }
    }

    fn spawn_discovery_thread(&self) {
        let inner = Arc::clone(&self.inner);
        let app_slot = Arc::clone(&self.app_slot);
        thread::spawn(move || {
            let Ok(sock) = UdpSocket::bind("0.0.0.0:3232") else {
                return;
            };
            let _ = sock.set_read_timeout(Some(Duration::from_millis(1000)));
            let mut buf = [0u8; 1024];
            loop {
                let Ok((n, src)) = sock.recv_from(&mut buf) else {
                    continue;
                };
                let Ok(v) = serde_json::from_slice::<Value>(&buf[..n]) else {
                    continue;
                };
                if v.get("magic").and_then(Value::as_str) != Some("HUBKB") {
                    continue;
                }
                let ip_from_json = v.get("ip").and_then(Value::as_str).unwrap_or("");
                let ip = if ip_from_json.is_empty() || ip_from_json == "0.0.0.0" {
                    src.ip().to_string()
                } else {
                    ip_from_json.to_string()
                };
                let port = v.get("port").and_then(Value::as_u64).unwrap_or(80) as u16;
                let name = v
                    .get("name")
                    .and_then(Value::as_str)
                    .unwrap_or("hubkeyboard")
                    .to_string();
                let fw = v
                    .get("fw")
                    .and_then(Value::as_str)
                    .unwrap_or("1.0.4")
                    .to_string();
                let module = v
                    .get("module")
                    .and_then(Value::as_str)
                    .unwrap_or("screen")
                    .to_string();
                let side = v
                    .get("side")
                    .and_then(Value::as_str)
                    .unwrap_or("right")
                    .to_string();

                let entry = DiscoveredKeypad {
                    name,
                    ip: ip.clone(),
                    port,
                    fw,
                    module,
                    side,
                    last_seen_ms: now_ms(),
                };

                let should_connect = {
                    let mut g = inner.lock().unwrap();
                    if let Some(existing) = g
                        .discovered
                        .iter_mut()
                        .find(|d| d.ip == ip && d.port == port)
                    {
                        *existing = entry;
                    } else {
                        g.discovered.push(entry);
                    }
                    // Prefer LAN STA IP over SoftAP 192.168.4.1 when both are broadcast
                    if g.auto_connect && !g.connected && !g.connecting {
                        let best_ip = g
                            .discovered
                            .iter()
                            .find(|d| d.ip != "192.168.4.1")
                            .or_else(|| g.discovered.first())
                            .map(|d| (d.ip.clone(), d.port));
                        if let Some((target_ip, target_port)) = best_ip {
                            g.connect_epoch = g.connect_epoch.wrapping_add(1);
                            g.host = target_ip.clone();
                            g.port = target_port;
                            g.connecting = true;
                            g.last_error = None;
                            Some((target_ip, target_port, g.connect_epoch))
                        } else {
                            None
                        }
                    } else {
                        None
                    }
                };

                if let Some((target_ip, target_port, epoch)) = should_connect {
                    let inner_clone = Arc::clone(&inner);
                    let app_clone = Arc::clone(&app_slot);
                    thread::spawn(move || {
                        run_ws_session(inner_clone, app_clone, target_ip, target_port, epoch);
                    });
                }
            }
        });
    }

    fn spawn_telemetry_thread(&self) {
        let inner = Arc::clone(&self.inner);
        thread::spawn(move || {
            let mut collector = WinPcTelemetryCollector::new();
            loop {
                thread::sleep(Duration::from_millis(1200));
                let snap = collector.sample();
                let ws_sender = {
                    let mut g = inner.lock().unwrap();
                    g.pc_telemetry = snap.clone();
                    if g.connected && g.push_stats {
                        g.ws_tx.clone()
                    } else {
                        None
                    }
                };
                if let Some(tx) = ws_sender {
                    let msg = json!({
                        "type": "stats",
                        "cpu": snap.cpu,
                        "mem": snap.mem,
                        "gpu": 0.0,
                        "cpu_temp": 0.0,
                        "gpu_temp": 0.0,
                        "mem_used_mb": snap.mem_used_mb,
                        "mem_total_mb": snap.mem_total_mb,
                        "net_up": snap.net_up_kbps,
                        "net_down": snap.net_down_kbps,
                        "title": snap.title,
                        "artist": snap.artist,
                        "playing": snap.playing,
                    });
                    let _ = tx.send(WsCommand::SendText(msg.to_string()));
                }
            }
        });
    }
}

fn emit_keypad_event(app_slot: &Arc<Mutex<Option<AppHandle>>>, payload: KeypadRealtimeEvent) {
    if let Ok(g) = app_slot.lock() {
        if let Some(app) = g.as_ref() {
            let _ = app.emit("lx://keypad-event", payload);
        }
    }
}

/* ========================================================================== */
/*             Pure-Rust RFC 6455 WebSocket Client (`TcpStream`)              */
/* ========================================================================== */

fn connect_tcp_timeout(host: &str, port: u16, timeout: Duration) -> Result<TcpStream, String> {
    let addr_str = format!("{host}:{port}");
    let addrs: Vec<SocketAddr> = addr_str
        .to_socket_addrs()
        .map_err(|e| format!("无法解析地址 {addr_str}：{e}"))?
        .collect();
    let first = addrs
        .first()
        .ok_or_else(|| format!("未解析到有效地址：{addr_str}"))?;
    TcpStream::connect_timeout(first, timeout)
        .map_err(|e| format!("连接小键盘 {addr_str} 超时或被拒绝：{e}"))
}

fn ws_write_frame(stream: &mut TcpStream, opcode: u8, payload: &[u8], mask_seed: u32) -> std::io::Result<()> {
    let mut header = Vec::with_capacity(14);
    header.push(0x80 | (opcode & 0x0F)); // FIN=1
    let len = payload.len();
    // Client-to-server frames MUST have the MASK bit (0x80) set per RFC 6455 §5.3
    if len <= 125 {
        header.push(0x80 | (len as u8));
    } else if len <= 65535 {
        header.push(0x80 | 126);
        header.extend_from_slice(&(len as u16).to_be_bytes());
    } else {
        header.push(0x80 | 127);
        header.extend_from_slice(&(len as u64).to_be_bytes());
    }
    let mask = mask_seed.to_le_bytes();
    header.extend_from_slice(&mask);
    stream.write_all(&header)?;

    if !payload.is_empty() {
        let mut masked = Vec::with_capacity(payload.len());
        for (i, &b) in payload.iter().enumerate() {
            masked.push(b ^ mask[i & 3]);
        }
        stream.write_all(&masked)?;
    }
    stream.flush()
}

fn ws_read_frame(stream: &mut TcpStream) -> std::io::Result<(u8, Vec<u8>)> {
    let mut hdr = [0u8; 2];
    stream.read_exact(&mut hdr)?;
    let opcode = hdr[0] & 0x0F;
    let is_masked = (hdr[1] & 0x80) != 0;
    let mut len = (hdr[1] & 0x7F) as usize;
    if len == 126 {
        let mut ext = [0u8; 2];
        stream.read_exact(&mut ext)?;
        len = u16::from_be_bytes(ext) as usize;
    } else if len == 127 {
        let mut ext = [0u8; 8];
        stream.read_exact(&mut ext)?;
        len = (u64::from_be_bytes(ext) as usize).min(2 * 1024 * 1024);
    }
    let mut mask = [0u8; 4];
    if is_masked {
        stream.read_exact(&mut mask)?;
    }
    let mut payload = vec![0u8; len];
    if len > 0 {
        stream.read_exact(&mut payload)?;
        if is_masked {
            for (i, b) in payload.iter_mut().enumerate() {
                *b ^= mask[i & 3];
            }
        }
    }
    Ok((opcode, payload))
}

fn run_ws_session(
    inner: Arc<Mutex<HubInner>>,
    app_slot: Arc<Mutex<Option<AppHandle>>>,
    host: String,
    port: u16,
    epoch: u64,
) {
    // Pre-fetch HTTP `/api/status` & `/api/macro` so module/side/macros are ready immediately upon connection
    let base_url = format!("http://{host}:{port}");
    if let Ok(client) = http_client(3) {
        if let Ok(resp) = client.get(format!("{base_url}/api/status")).send() {
            if let Ok(v) = resp.json::<Value>() {
                let parsed = parse_status_json(&v, None);
                let mut g = inner.lock().unwrap();
                if g.connect_epoch == epoch {
                    g.status = Some(parsed);
                }
            }
        }
        if let Ok(resp) = client.get(format!("{base_url}/api/macro")).send() {
            if let Ok(macros) = resp.json::<Vec<KeypadMacroItem>>() {
                let mut g = inner.lock().unwrap();
                if g.connect_epoch == epoch {
                    g.cached_macros = macros;
                }
            }
        }
    }

    let mut stream = match connect_tcp_timeout(&host, port, Duration::from_secs(3)) {
        Ok(s) => s,
        Err(err) => {
            let mut g = inner.lock().unwrap();
            if g.connect_epoch == epoch {
                g.connecting = false;
                g.connected = false;
                g.last_error = Some(err);
            }
            return;
        }
    };

    let _ = stream.set_nodelay(true);
    let _ = stream.set_read_timeout(Some(Duration::from_secs(3)));
    let _ = stream.set_write_timeout(Some(Duration::from_secs(3)));

    let handshake = format!(
        "GET /ws HTTP/1.1\r\n\
         Host: {host}:{port}\r\n\
         Upgrade: websocket\r\n\
         Connection: Upgrade\r\n\
         Sec-WebSocket-Key: TFhLZXlib2FyZERlc2t0b3A=\r\n\
         Sec-WebSocket-Version: 13\r\n\r\n"
    );
    if let Err(e) = stream.write_all(handshake.as_bytes()) {
        let mut g = inner.lock().unwrap();
        if g.connect_epoch == epoch {
            g.connecting = false;
            g.connected = false;
            g.last_error = Some(format!("发送 WebSocket 握手失败：{e}"));
        }
        return;
    }

    // Read HTTP 101 response header up to `\r\n\r\n`
    let mut resp_hdr = Vec::with_capacity(512);
    let mut byte = [0u8; 1];
    while resp_hdr.len() < 4096 {
        match stream.read(&mut byte) {
            Ok(1) => {
                resp_hdr.push(byte[0]);
                if resp_hdr.ends_with(b"\r\n\r\n") {
                    break;
                }
            }
            _ => break,
        }
    }
    let hdr_str = String::from_utf8_lossy(&resp_hdr);
    if !hdr_str.starts_with("HTTP/1.1 101") {
        let mut g = inner.lock().unwrap();
        if g.connect_epoch == epoch {
            g.connecting = false;
            g.connected = false;
            g.last_error = Some(format!(
                "小键盘未接受 WebSocket 升级：{}",
                hdr_str.lines().next().unwrap_or("空响应")
            ));
        }
        return;
    }

    let (tx, rx): (Sender<WsCommand>, Receiver<WsCommand>) = mpsc::channel();
    let (init_module, init_side) = {
        let mut g = inner.lock().unwrap();
        if g.connect_epoch != epoch {
            return;
        }
        g.connected = true;
        g.connecting = false;
        g.last_error = None;
        g.ws_tx = Some(tx);
        let m = g
            .status
            .as_ref()
            .map(|s| s.module.clone())
            .unwrap_or_else(|| "screen".to_string());
        let s = g
            .status
            .as_ref()
            .map(|s| s.side.clone())
            .unwrap_or_else(|| "right".to_string());
        (m, s)
    };

    emit_keypad_event(
        &app_slot,
        KeypadRealtimeEvent {
            kind: "connected".to_string(),
            host: host.clone(),
            module: init_module,
            side: init_side,
            key_index: None,
            key_pressed: None,
            message: Some("磁吸小键盘已吸附并接入上位机".to_string()),
        },
    );

    let _ = stream.set_read_timeout(Some(Duration::from_millis(120)));
    let mut mask_counter: u32 = 0x5A3C_9E17;
    let mut last_rx = Instant::now();
    let mut last_ping = Instant::now();

    loop {
        {
            let g = inner.lock().unwrap();
            if g.connect_epoch != epoch {
                let _ = ws_write_frame(&mut stream, 0x8, &[], mask_counter);
                return;
            }
        }

        // 1. Drain outgoing commands
        let mut should_close = false;
        while let Ok(cmd) = rx.try_recv() {
            match cmd {
                WsCommand::SendText(text) => {
                    mask_counter = mask_counter.wrapping_mul(1664525).wrapping_add(1013904223);
                    if ws_write_frame(&mut stream, 0x1, text.as_bytes(), mask_counter).is_err() {
                        should_close = true;
                        break;
                    }
                }
                WsCommand::Close => {
                    mask_counter = mask_counter.wrapping_add(1);
                    let _ = ws_write_frame(&mut stream, 0x8, &[], mask_counter);
                    return;
                }
            }
        }
        if should_close {
            break;
        }

        // 2. Heartbeat ping every 6s; declare dead after 16s of silence
        if last_ping.elapsed() >= Duration::from_secs(6) {
            last_ping = Instant::now();
            mask_counter = mask_counter.wrapping_add(7);
            if ws_write_frame(&mut stream, 0x1, br#"{"type":"ping"}"#, mask_counter).is_err() {
                break;
            }
        }
        if last_rx.elapsed() >= Duration::from_secs(16) {
            break;
        }

        // 3. Read incoming WebSocket frames
        match ws_read_frame(&mut stream) {
            Ok((opcode, payload)) => {
                last_rx = Instant::now();
                match opcode {
                    0x1 => {
                        if let Ok(text) = String::from_utf8(payload) {
                            handle_ws_message(&inner, &app_slot, &host, epoch, &text);
                        }
                    }
                    0x8 => break, // Close
                    0x9 => {
                        // Ping -> Pong
                        mask_counter = mask_counter.wrapping_add(13);
                        let _ = ws_write_frame(&mut stream, 0xA, &payload, mask_counter);
                    }
                    _ => {}
                }
            }
            Err(err)
                if matches!(
                    err.kind(),
                    std::io::ErrorKind::WouldBlock | std::io::ErrorKind::TimedOut
                ) => {}
            Err(_) => break,
        }
    }

    // Connection lost
    let (lost_mod, lost_side, notify) = {
        let mut g = inner.lock().unwrap();
        g.discovered.retain(|d| !(d.ip == host && d.port == port));
        if g.connect_epoch == epoch {
            let was = g.connected;
            g.connected = false;
            g.connecting = false;
            g.ws_tx = None;
            g.pressed_mask = 0;
            g.last_error = Some("与磁吸小键盘的无线连接已中断（正在监听自动重连）".to_string());
            let m = g
                .status
                .as_ref()
                .map(|s| s.module.clone())
                .unwrap_or_else(|| "screen".to_string());
            let s = g
                .status
                .as_ref()
                .map(|s| s.side.clone())
                .unwrap_or_else(|| "right".to_string());
            (m, s, was)
        } else {
            (String::new(), String::new(), false)
        }
    };
    if notify {
        emit_keypad_event(
            &app_slot,
            KeypadRealtimeEvent {
                kind: "disconnected".to_string(),
                host,
                module: lost_mod,
                side: lost_side,
                key_index: None,
                key_pressed: None,
                message: Some("磁吸小键盘已分离或离线".to_string()),
            },
        );
    }
}

fn parse_status_json(v: &Value, prev: Option<&KeypadDeviceStatus>) -> KeypadDeviceStatus {
    let base = prev.cloned().unwrap_or_else(|| KeypadDeviceStatus {
        module: "screen".to_string(),
        side: "right".to_string(),
        usb_role: "wireless".to_string(),
        ..Default::default()
    });
    KeypadDeviceStatus {
        wifi: v.get("wifi").and_then(Value::as_bool).unwrap_or(base.wifi),
        ip: v
            .get("ip")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.ip),
        ap: v
            .get("ap")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.ap),
        rssi: v
            .get("rssi")
            .and_then(Value::as_i64)
            .map(|x| x as i32)
            .unwrap_or(base.rssi),
        usb_count: v
            .get("usb_count")
            .and_then(Value::as_u64)
            .map(|x| x as u32)
            .unwrap_or(base.usb_count),
        msc: v.get("msc").and_then(Value::as_bool).unwrap_or(base.msc),
        msc_name: v
            .get("msc_name")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.msc_name),
        msc_gb: v
            .get("msc_gb")
            .and_then(Value::as_f64)
            .unwrap_or(base.msc_gb),
        voice: v
            .get("voice")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.voice),
        uptime: v
            .get("uptime")
            .and_then(Value::as_u64)
            .unwrap_or(base.uptime),
        heap_kb: v
            .get("heap_kb")
            .and_then(Value::as_u64)
            .map(|x| x as u32)
            .unwrap_or(base.heap_kb),
        module: v
            .get("module")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.module),
        module_mode: v
            .get("module_mode")
            .and_then(Value::as_u64)
            .map(|x| x as u8)
            .unwrap_or(base.module_mode),
        side: v
            .get("side")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.side),
        gt911: v
            .get("gt911")
            .and_then(Value::as_bool)
            .unwrap_or(base.gt911),
        usb_role: v
            .get("usb_role")
            .and_then(Value::as_str)
            .map(str::to_string)
            .unwrap_or(base.usb_role),
        pressed_mask: v
            .get("pressed_mask")
            .and_then(Value::as_u64)
            .map(|x| x as u32)
            .unwrap_or(base.pressed_mask),
    }
}

fn handle_ws_message(
    inner: &Arc<Mutex<HubInner>>,
    app_slot: &Arc<Mutex<Option<AppHandle>>>,
    host: &str,
    epoch: u64,
    raw: &str,
) {
    let Ok(v) = serde_json::from_str::<Value>(raw) else {
        return;
    };
    let Some(msg_type) = v.get("type").and_then(Value::as_str) else {
        return;
    };

    match msg_type {
        "status" => {
            let mut module_swapped = None;
            let (cur_mod, cur_side) = {
                let mut g = inner.lock().unwrap();
                if g.connect_epoch != epoch {
                    return;
                }
                let prev_mod = g.status.as_ref().map(|s| s.module.clone());
                let prev_side = g.status.as_ref().map(|s| s.side.clone());
                let next = parse_status_json(&v, g.status.as_ref());
                let m = next.module.clone();
                let s = next.side.clone();
                if let (Some(pm), Some(ps)) = (prev_mod, prev_side) {
                    if pm != m || ps != s {
                        module_swapped = Some((m.clone(), s.clone()));
                    }
                }
                g.status = Some(next);
                (m, s)
            };
            if let Some((m, s)) = module_swapped {
                emit_keypad_event(
                    app_slot,
                    KeypadRealtimeEvent {
                        kind: "module".to_string(),
                        host: host.to_string(),
                        module: m,
                        side: s,
                        key_index: None,
                        key_pressed: None,
                        message: Some("检测到磁吸模块形态或吸附侧向热切换".to_string()),
                    },
                );
            } else {
                emit_keypad_event(
                    app_slot,
                    KeypadRealtimeEvent {
                        kind: "status".to_string(),
                        host: host.to_string(),
                        module: cur_mod,
                        side: cur_side,
                        key_index: None,
                        key_pressed: None,
                        message: None,
                    },
                );
            }
        }
        "module" => {
            let m = v
                .get("module")
                .and_then(Value::as_str)
                .unwrap_or("screen")
                .to_string();
            let s = v
                .get("side")
                .and_then(Value::as_str)
                .unwrap_or("right")
                .to_string();
            {
                let mut g = inner.lock().unwrap();
                if g.connect_epoch != epoch {
                    return;
                }
                let mut st = g.status.clone().unwrap_or_default();
                st.module = m.clone();
                st.side = s.clone();
                if let Some(mm) = v.get("module_mode").and_then(Value::as_u64) {
                    st.module_mode = mm as u8;
                }
                if let Some(gt) = v.get("gt911").and_then(Value::as_bool) {
                    st.gt911 = gt;
                }
                g.status = Some(st);
            }
            emit_keypad_event(
                app_slot,
                KeypadRealtimeEvent {
                    kind: "module".to_string(),
                    host: host.to_string(),
                    module: m,
                    side: s,
                    key_index: None,
                    key_pressed: None,
                    message: Some("磁吸顶部模块已热更换".to_string()),
                },
            );
        }
        "matrix_key" => {
            let idx = v.get("index").and_then(Value::as_u64).unwrap_or(0) as usize;
            let pressed = v.get("pressed").and_then(Value::as_bool).unwrap_or(false);
            let (m, s) = {
                let mut g = inner.lock().unwrap();
                if idx < 31 {
                    if pressed {
                        g.pressed_mask |= 1u32 << idx;
                    } else {
                        g.pressed_mask &= !(1u32 << idx);
                    }
                    let mask = g.pressed_mask;
                    if let Some(st) = g.status.as_mut() {
                        st.pressed_mask = mask;
                    }
                }
                (
                    g.status
                        .as_ref()
                        .map(|x| x.module.clone())
                        .unwrap_or_else(|| "matrix".to_string()),
                    g.status
                        .as_ref()
                        .map(|x| x.side.clone())
                        .unwrap_or_else(|| "right".to_string()),
                )
            };
            emit_keypad_event(
                app_slot,
                KeypadRealtimeEvent {
                    kind: "matrix_key".to_string(),
                    host: host.to_string(),
                    module: m,
                    side: s,
                    key_index: Some(idx),
                    key_pressed: Some(pressed),
                    message: None,
                },
            );
        }
        "key" => {
            let allow = inner.lock().map(|g| g.inject_keys).unwrap_or(false);
            if allow {
                let modifier = v.get("mod").and_then(Value::as_u64).unwrap_or(0) as u8;
                let key = v.get("key").and_then(Value::as_u64).unwrap_or(0) as u8;
                win32_inject_hid_key(modifier, key);
            }
        }
        "media" => {
            let allow = inner.lock().map(|g| g.inject_keys).unwrap_or(false);
            if allow {
                if let Some(action) = v.get("action").and_then(Value::as_str) {
                    win32_inject_media_action(action);
                }
            }
        }
        "macro_play" => {
            let name = v
                .get("name")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_string();
            if name.is_empty() {
                return;
            }
            let steps_opt = {
                let g = inner.lock().unwrap();
                if !g.inject_keys {
                    None
                } else {
                    g.cached_macros
                        .iter()
                        .find(|m| m.name == name)
                        .map(|m| m.steps.clone())
                }
            };
            if let Some(steps) = steps_opt {
                thread::spawn(move || {
                    for step in steps {
                        if step.key != 0 {
                            win32_inject_hid_key(step.modifier, step.key);
                        }
                        thread::sleep(Duration::from_millis(step.delay.max(10) as u64));
                    }
                });
            }
        }
        "voice" => {
            let ev = v
                .get("event")
                .and_then(Value::as_str)
                .unwrap_or("state")
                .to_string();
            let text = v
                .get("text")
                .and_then(Value::as_str)
                .unwrap_or("")
                .to_string();
            let (m, s) = {
                let mut g = inner.lock().unwrap();
                if ev == "user" || ev == "reply" || !text.is_empty() {
                    if g.voice_logs.len() >= 40 {
                        g.voice_logs.pop_front();
                    }
                    g.voice_logs.push_back(VoiceChatEntry {
                        timestamp_ms: now_ms(),
                        role: ev.clone(),
                        text: text.clone(),
                    });
                }
                (
                    g.status
                        .as_ref()
                        .map(|x| x.module.clone())
                        .unwrap_or_else(|| "screen".to_string()),
                    g.status
                        .as_ref()
                        .map(|x| x.side.clone())
                        .unwrap_or_else(|| "right".to_string()),
                )
            };
            emit_keypad_event(
                app_slot,
                KeypadRealtimeEvent {
                    kind: "voice".to_string(),
                    host: host.to_string(),
                    module: m,
                    side: s,
                    key_index: None,
                    key_pressed: None,
                    message: Some(format!("{ev}:{text}")),
                },
            );
        }
        "usb" => {
            let (m, s) = {
                let mut g = inner.lock().unwrap();
                if let Some(cnt) = v.get("count").and_then(Value::as_u64) {
                    if let Some(st) = g.status.as_mut() {
                        st.usb_count = cnt as u32;
                    }
                }
                (
                    g.status
                        .as_ref()
                        .map(|x| x.module.clone())
                        .unwrap_or_else(|| "screen".to_string()),
                    g.status
                        .as_ref()
                        .map(|x| x.side.clone())
                        .unwrap_or_else(|| "right".to_string()),
                )
            };
            emit_keypad_event(
                app_slot,
                KeypadRealtimeEvent {
                    kind: "usb".to_string(),
                    host: host.to_string(),
                    module: m,
                    side: s,
                    key_index: None,
                    key_pressed: None,
                    message: None,
                },
            );
        }
        _ => {}
    }
}

/* ========================================================================== */
/*             Pure-Rust Win32 `SendInput` Wireless Key Injection             */
/* ========================================================================== */

pub fn hid_usage_to_win32_vk(hid: u8) -> Option<u16> {
    match hid {
        0x04..=0x1D => Some(0x41 + (hid - 0x04) as u16), // A..Z
        0x1E..=0x26 => Some(0x31 + (hid - 0x1E) as u16), // 1..9
        0x27 => Some(0x30),                              // 0
        0x28 => Some(0x0D),                              // Enter
        0x29 => Some(0x1B),                              // Escape
        0x2A => Some(0x08),                              // Backspace
        0x2B => Some(0x09),                              // Tab
        0x2C => Some(0x20),                              // Space
        0x2D => Some(0xBD),                              // -
        0x2E => Some(0xBB),                              // =
        0x2F => Some(0xDB),                              // [
        0x30 => Some(0xDD),                              // ]
        0x31 => Some(0xDC),                              // \
        0x33 => Some(0xBA),                              // ;
        0x34 => Some(0xDE),                              // '
        0x35 => Some(0xC0),                              // `
        0x36 => Some(0xBC),                              // ,
        0x37 => Some(0xBE),                              // .
        0x38 => Some(0xBF),                              // /
        0x39 => Some(0x14),                              // CapsLock
        0x3A..=0x45 => Some(0x70 + (hid - 0x3A) as u16), // F1..F12
        0x46 => Some(0x2C),                              // PrintScreen
        0x47 => Some(0x91),                              // ScrollLock
        0x48 => Some(0x13),                              // Pause
        0x49 => Some(0x2D),                              // Insert
        0x4A => Some(0x24),                              // Home
        0x4B => Some(0x21),                              // PageUp
        0x4C => Some(0x2E),                              // Delete
        0x4D => Some(0x23),                              // End
        0x4E => Some(0x22),                              // PageDown
        0x4F => Some(0x27),                              // Right
        0x50 => Some(0x25),                              // Left
        0x51 => Some(0x28),                              // Down
        0x52 => Some(0x26),                              // Up
        // Numpad cluster (critical for 74HC165D Mechanical Switch Matrix!)
        0x53 => Some(0x90), // NumLock
        0x54 => Some(0x6F), // Numpad /
        0x55 => Some(0x6A), // Numpad *
        0x56 => Some(0x6D), // Numpad -
        0x57 => Some(0x6B), // Numpad +
        0x58 => Some(0x0D), // Numpad Enter
        0x59..=0x61 => Some(0x61 + (hid - 0x59) as u16), // Numpad 1..9
        0x62 => Some(0x60),                              // Numpad 0
        0x63 => Some(0x6E),                              // Numpad .
        0x68..=0x73 => Some(0x7C + (hid - 0x68) as u16), // F13..F24
        _ => None,
    }
}

#[cfg(windows)]
pub(crate) fn send_vk_events(events: &[(u16, bool)]) {
    use windows::Win32::UI::Input::KeyboardAndMouse::{
        SendInput, INPUT, INPUT_0, INPUT_KEYBOARD, KEYBDINPUT, KEYBD_EVENT_FLAGS, KEYEVENTF_KEYUP,
        VIRTUAL_KEY,
    };
    if events.is_empty() {
        return;
    }
    let inputs: Vec<INPUT> = events
        .iter()
        .map(|&(vk, up)| INPUT {
            r#type: INPUT_KEYBOARD,
            Anonymous: INPUT_0 {
                ki: KEYBDINPUT {
                    wVk: VIRTUAL_KEY(vk),
                    wScan: 0,
                    dwFlags: if up {
                        KEYEVENTF_KEYUP
                    } else {
                        KEYBD_EVENT_FLAGS(0)
                    },
                    time: 0,
                    dwExtraInfo: 0,
                },
            },
        })
        .collect();
    unsafe {
        let _ = SendInput(&inputs, std::mem::size_of::<INPUT>() as i32);
    }
}

#[cfg(not(windows))]
pub(crate) fn send_vk_events(_events: &[(u16, bool)]) {}

pub(crate) fn win32_inject_hid_key(modifier: u8, hid_key: u8) {
    const MOD_VKS: [(u8, u16); 8] = [
        (0x01, 0xA2), // LCtrl
        (0x02, 0xA0), // LShift
        (0x04, 0xA4), // LAlt
        (0x08, 0x5B), // LWin
        (0x10, 0xA3), // RCtrl
        (0x20, 0xA1), // RShift
        (0x40, 0xA5), // RAlt
        (0x80, 0x5C), // RWin
    ];
    let mut seq: Vec<(u16, bool)> = Vec::with_capacity(10);
    let mut pressed_mods: Vec<u16> = Vec::new();
    for (bit, vk) in MOD_VKS {
        if (modifier & bit) != 0 {
            seq.push((vk, false));
            pressed_mods.push(vk);
        }
    }
    if let Some(vk) = hid_usage_to_win32_vk(hid_key) {
        seq.push((vk, false));
        seq.push((vk, true));
    }
    for &vk in pressed_mods.iter().rev() {
        seq.push((vk, true));
    }
    send_vk_events(&seq);
}

fn win32_inject_media_action(action: &str) {
    let vk = match action {
        "prev" => 0xB1,    // VK_MEDIA_PREV_TRACK
        "next" => 0xB0,    // VK_MEDIA_NEXT_TRACK
        "play" => 0xB3,    // VK_MEDIA_PLAY_PAUSE
        "stop" => 0xB2,    // VK_MEDIA_STOP
        "volup" => 0xAF,   // VK_VOLUME_UP
        "voldown" => 0xAE, // VK_VOLUME_DOWN
        "mute" => 0xAD,    // VK_VOLUME_MUTE
        _ => return,
    };
    send_vk_events(&[(vk, false), (vk, true)]);
}

/* ========================================================================== */
/*       Pure-Rust Win32 CPU/RAM/Net + WinRT SMTC Now-Playing Collector       */
/* ========================================================================== */

struct WinPcTelemetryCollector {
    prev_idle: u64,
    prev_kernel: u64,
    prev_user: u64,
    prev_rx_bytes: u64,
    prev_tx_bytes: u64,
    prev_net_at: Option<Instant>,
    tick: u32,
    cached_title: String,
    cached_artist: String,
    cached_playing: bool,
}

impl WinPcTelemetryCollector {
    fn new() -> Self {
        Self {
            prev_idle: 0,
            prev_kernel: 0,
            prev_user: 0,
            prev_rx_bytes: 0,
            prev_tx_bytes: 0,
            prev_net_at: None,
            tick: 0,
            cached_title: String::new(),
            cached_artist: String::new(),
            cached_playing: false,
        }
    }

    fn sample(&mut self) -> PcTelemetrySnapshot {
        let cpu = self.sample_cpu_percent();
        let (mem, mem_used_mb, mem_total_mb) = self.sample_memory();
        let (net_down_kbps, net_up_kbps) = self.sample_network_kbps();

        // Refresh WinRT SMTC media metadata every ~2.4s to keep COM/WinRT overhead negligible
        if self.tick.is_multiple_of(2) {
            if let Some((title, artist, playing)) = sample_smtc_now_playing() {
                self.cached_title = title;
                self.cached_artist = artist;
                self.cached_playing = playing;
            }
        }
        self.tick = self.tick.wrapping_add(1);

        PcTelemetrySnapshot {
            cpu,
            mem,
            mem_used_mb,
            mem_total_mb,
            net_up_kbps,
            net_down_kbps,
            title: self.cached_title.clone(),
            artist: self.cached_artist.clone(),
            playing: self.cached_playing,
        }
    }

    #[cfg(windows)]
    fn sample_cpu_percent(&mut self) -> f32 {
        use windows::Win32::Foundation::FILETIME;
        use windows::Win32::System::Threading::GetSystemTimes;

        let mut idle = FILETIME::default();
        let mut kernel = FILETIME::default();
        let mut user = FILETIME::default();
        let ok = unsafe { GetSystemTimes(Some(&mut idle), Some(&mut kernel), Some(&mut user)) };
        if ok.is_err() {
            return 0.0;
        }
        let ft_u64 = |f: FILETIME| ((f.dwHighDateTime as u64) << 32) | (f.dwLowDateTime as u64);
        let i = ft_u64(idle);
        let k = ft_u64(kernel);
        let u = ft_u64(user);
        if self.prev_kernel == 0 && self.prev_user == 0 {
            self.prev_idle = i;
            self.prev_kernel = k;
            self.prev_user = u;
            return 0.0;
        }
        let di = i.saturating_sub(self.prev_idle);
        let dk = k.saturating_sub(self.prev_kernel);
        let du = u.saturating_sub(self.prev_user);
        self.prev_idle = i;
        self.prev_kernel = k;
        self.prev_user = u;
        let total = dk.saturating_add(du);
        if total == 0 {
            return 0.0;
        }
        let busy = total.saturating_sub(di);
        (((busy as f64) * 100.0 / (total as f64)) as f32).clamp(0.0, 100.0)
    }

    #[cfg(windows)]
    fn sample_memory(&self) -> (f32, u64, u64) {
        use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
        let mut st = MEMORYSTATUSEX {
            dwLength: std::mem::size_of::<MEMORYSTATUSEX>() as u32,
            ..Default::default()
        };
        if unsafe { GlobalMemoryStatusEx(&mut st) }.is_err() || st.ullTotalPhys == 0 {
            return (0.0, 0, 0);
        }
        let total_mb = st.ullTotalPhys / (1024 * 1024);
        let avail_mb = st.ullAvailPhys / (1024 * 1024);
        let used_mb = total_mb.saturating_sub(avail_mb);
        let pct = ((st.ullTotalPhys.saturating_sub(st.ullAvailPhys) as f64) * 100.0
            / (st.ullTotalPhys as f64)) as f32;
        (pct.clamp(0.0, 100.0), used_mb, total_mb)
    }

    #[cfg(windows)]
    fn sample_network_kbps(&mut self) -> (f32, f32) {
        use windows::Win32::NetworkManagement::IpHelper::{
            GetIfTable, MIB_IFROW, MIB_IFTABLE, MIB_IF_TYPE_LOOPBACK,
        };
        let mut size: u32 = 0;
        unsafe {
            let _ = GetIfTable(None, &mut size, false);
        }
        if size == 0 || size > 4 * 1024 * 1024 {
            return (0.0, 0.0);
        }
        let mut buf = vec![0u8; size as usize];
        let table_ptr = buf.as_mut_ptr() as *mut MIB_IFTABLE;
        let rc = unsafe { GetIfTable(Some(table_ptr), &mut size, false) };
        if rc != 0 {
            return (0.0, 0.0);
        }
        let num = unsafe { (*table_ptr).dwNumEntries } as usize;
        let first_row_ptr = unsafe { (*table_ptr).table.as_ptr() };
        let max_rows = (buf.len().saturating_sub(std::mem::size_of::<u32>()))
            / std::mem::size_of::<MIB_IFROW>();
        let rows = unsafe { std::slice::from_raw_parts(first_row_ptr, num.min(max_rows)) };

        let mut rx_total: u64 = 0;
        let mut tx_total: u64 = 0;
        for row in rows {
            if row.dwType == MIB_IF_TYPE_LOOPBACK {
                continue;
            }
            rx_total = rx_total.wrapping_add(row.dwInOctets as u64);
            tx_total = tx_total.wrapping_add(row.dwOutOctets as u64);
        }

        let now = Instant::now();
        if let Some(prev_at) = self.prev_net_at {
            let dt = now.duration_since(prev_at).as_secs_f64();
            self.prev_net_at = Some(now);
            let drx = rx_total.saturating_sub(self.prev_rx_bytes);
            let dtx = tx_total.saturating_sub(self.prev_tx_bytes);
            self.prev_rx_bytes = rx_total;
            self.prev_tx_bytes = tx_total;
            if dt > 0.1 {
                let down = ((drx as f64) / 1024.0 / dt) as f32;
                let up = ((dtx as f64) / 1024.0 / dt) as f32;
                return (down.max(0.0), up.max(0.0));
            }
        } else {
            self.prev_net_at = Some(now);
            self.prev_rx_bytes = rx_total;
            self.prev_tx_bytes = tx_total;
        }
        (0.0, 0.0)
    }
}

#[cfg(windows)]
fn sample_smtc_now_playing() -> Option<(String, String, bool)> {
    use windows::Media::Control::{
        GlobalSystemMediaTransportControlsSessionManager,
        GlobalSystemMediaTransportControlsSessionPlaybackStatus,
    };

    let mgr = GlobalSystemMediaTransportControlsSessionManager::RequestAsync()
        .ok()?
        .join()
        .ok()?;
    let Ok(session) = mgr.GetCurrentSession() else {
        return Some((String::new(), String::new(), false));
    };
    let playing = session
        .GetPlaybackInfo()
        .ok()
        .and_then(|info| info.PlaybackStatus().ok())
        .map(|st| st == GlobalSystemMediaTransportControlsSessionPlaybackStatus::Playing)
        .unwrap_or(false);
    let props = session.TryGetMediaPropertiesAsync().ok()?.join().ok()?;
    let title = props.Title().map(|h| h.to_string()).unwrap_or_default();
    let artist = props.Artist().map(|h| h.to_string()).unwrap_or_default();
    Some((title, artist, playing))
}

#[cfg(not(windows))]
fn sample_smtc_now_playing() -> Option<(String, String, bool)> {
    None
}

/* ========================================================================== */
/*                    HTTP REST Helpers for Tauri Commands                    */
/* ========================================================================== */

pub fn read_config(svc: &KeypadHubService) -> Result<Value, String> {
    if svc.is_simulated() {
        return Ok(svc.inner.lock().unwrap().sim_config.clone());
    }
    let base = svc.base_url()?;
    let client = http_client(6)?;
    client
        .get(format!("{base}/api/config"))
        .send()
        .map_err(|e| format!("读取小键盘配置失败：{e}"))?
        .json::<Value>()
        .map_err(|e| format!("解析小键盘配置 JSON 失败：{e}"))
}

pub fn save_config(svc: &KeypadHubService, config: Value) -> Result<(), String> {
    if svc.is_simulated() {
        let mut notify_evt = None;
        {
            let mut g = svc.inner.lock().unwrap();
            if let (Some(dst), Some(src)) = (g.sim_config.as_object_mut(), config.as_object()) {
                for (k, v) in src {
                    if v.as_str() == Some("******") {
                        continue;
                    }
                    dst.insert(k.clone(), v.clone());
                }
            }
            let side_num = g
                .sim_config
                .get("dock_side")
                .and_then(Value::as_u64)
                .unwrap_or(0);
            let mod_mode = g
                .sim_config
                .get("module_mode")
                .and_then(Value::as_u64)
                .unwrap_or(0) as u8;
            let new_side = if side_num == 1 { "left" } else { "right" };
            if let Some(st) = g.status.as_mut() {
                let new_mod = match mod_mode {
                    1 => "screen".to_string(),
                    2 => "matrix".to_string(),
                    _ => st.module.clone(),
                };
                let changed = st.side != new_side || st.module != new_mod;
                st.side = new_side.to_string();
                st.module = new_mod.clone();
                st.module_mode = mod_mode;
                st.gt911 = new_mod == "screen";
                if changed {
                    notify_evt = Some((new_mod, new_side.to_string()));
                }
            }
        }
        if let Some((m, s)) = notify_evt {
            emit_keypad_event(
                &svc.app_slot,
                KeypadRealtimeEvent {
                    kind: "module".to_string(),
                    host: "SIM-P4-HUBKB (软件仿真)".to_string(),
                    module: m,
                    side: s,
                    key_index: None,
                    key_pressed: None,
                    message: None,
                },
            );
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(8)?;
    let resp = client
        .post(format!("{base}/api/config"))
        .json(&config)
        .send()
        .map_err(|e| format!("保存小键盘配置失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("小键盘返回 HTTP {}", resp.status()));
    }
    Ok(())
}

pub fn set_wifi(svc: &KeypadHubService, ssid: String, pass: String) -> Result<(), String> {
    if svc.is_simulated() {
        let mut g = svc.inner.lock().unwrap();
        if let Some(obj) = g.sim_config.as_object_mut() {
            obj.insert("wifi_ssid".to_string(), json!(ssid));
            if pass != "******" && !pass.is_empty() {
                obj.insert("wifi_pass".to_string(), json!("******"));
            }
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(8)?;
    let resp = client
        .post(format!("{base}/api/wifi"))
        .json(&json!({ "ssid": ssid, "pass": pass }))
        .send()
        .map_err(|e| format!("提交小键盘 Wi-Fi 凭据失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("小键盘返回 HTTP {}", resp.status()));
    }
    Ok(())
}

pub fn set_led(svc: &KeypadHubService, led: Value) -> Result<(), String> {
    if svc.is_simulated() {
        let mut g = svc.inner.lock().unwrap();
        if let (Some(dst), Some(src)) = (g.sim_config.as_object_mut(), led.as_object()) {
            for (k, v) in src {
                dst.insert(k.clone(), v.clone());
            }
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(5)?;
    let resp = client
        .post(format!("{base}/api/led"))
        .json(&led)
        .send()
        .map_err(|e| format!("更新小键盘灯光失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("小键盘返回 HTTP {}", resp.status()));
    }
    Ok(())
}

pub fn read_macros(svc: &KeypadHubService) -> Result<Vec<KeypadMacroItem>, String> {
    if svc.is_simulated() {
        return Ok(svc.inner.lock().unwrap().cached_macros.clone());
    }
    let base = svc.base_url()?;
    let client = http_client(6)?;
    let list = client
        .get(format!("{base}/api/macro"))
        .send()
        .map_err(|e| format!("读取小键盘宏列表失败：{e}"))?
        .json::<Vec<KeypadMacroItem>>()
        .map_err(|e| format!("解析小键盘宏 JSON 失败：{e}"))?;
    svc.refresh_cached_macros(list.clone());
    Ok(list)
}

pub fn save_macros(
    svc: &KeypadHubService,
    macros: Vec<KeypadMacroItem>,
) -> Result<Vec<KeypadMacroItem>, String> {
    if svc.is_simulated() {
        let (storage_dir, _) = ensure_sim_sandbox_dirs()?;
        if let Ok(json_str) = serde_json::to_string_pretty(&macros) {
            let _ = fs::write(storage_dir.join("macros.json"), json_str);
        }
        svc.refresh_cached_macros(macros.clone());
        return Ok(macros);
    }
    let base = svc.base_url()?;
    let client = http_client(8)?;
    let resp = client
        .post(format!("{base}/api/macro"))
        .json(&macros)
        .send()
        .map_err(|e| format!("保存小键盘宏列表失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("小键盘保存宏返回 HTTP {}", resp.status()));
    }
    svc.refresh_cached_macros(macros.clone());
    Ok(macros)
}

pub fn play_macro(svc: &KeypadHubService, name: String) -> Result<(), String> {
    if svc.is_simulated() {
        let steps_opt = {
            let g = svc.inner.lock().unwrap();
            if !g.inject_keys {
                None
            } else {
                g.cached_macros
                    .iter()
                    .find(|m| m.name == name)
                    .map(|m| m.steps.clone())
            }
        };
        if let Some(steps) = steps_opt {
            thread::spawn(move || {
                for st in steps {
                    if st.key != 0 {
                        win32_inject_hid_key(st.modifier, st.key);
                    }
                    thread::sleep(Duration::from_millis(st.delay.max(10) as u64));
                }
            });
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(5)?;
    client
        .post(format!("{base}/api/macro/play"))
        .json(&json!({ "name": name }))
        .send()
        .map_err(|e| format!("触发小键盘宏失败：{e}"))?;
    Ok(())
}

#[derive(Debug, Deserialize)]
struct RawKeyBinding {
    #[serde(default)]
    index: usize,
    #[serde(default)]
    label: String,
    #[serde(rename = "mod", default)]
    modifier: u8,
    #[serde(default)]
    key: u8,
    #[serde(rename = "macro", default)]
    macro_name: String,
}

pub fn read_keymap(svc: &KeypadHubService) -> Result<Vec<KeypadKeyBinding>, String> {
    if svc.is_simulated() {
        return Ok(svc.inner.lock().unwrap().sim_keymap.clone());
    }
    let base = svc.base_url()?;
    let client = http_client(6)?;
    let resp = client
        .get(format!("{base}/api/keymap"))
        .send()
        .map_err(|e| format!("读取机械轴座键位映射失败：{e}"))?;
    if resp.status().as_u16() == 404 {
        return Ok(default_keymap_21());
    }
    let raw: Vec<RawKeyBinding> = resp
        .json()
        .map_err(|e| format!("解析轴座键位 JSON 失败：{e}"))?;
    Ok(raw
        .into_iter()
        .enumerate()
        .map(|(idx, r)| KeypadKeyBinding {
            index: if r.index == 0 && idx > 0 { idx } else { r.index },
            label: r.label,
            modifier: r.modifier,
            key: r.key,
            macro_name: r.macro_name,
        })
        .collect())
}

pub fn save_keymap(
    svc: &KeypadHubService,
    bindings: Vec<KeypadKeyBinding>,
) -> Result<Vec<KeypadKeyBinding>, String> {
    if svc.is_simulated() {
        let (storage_dir, _) = ensure_sim_sandbox_dirs()?;
        if let Ok(json_str) = serde_json::to_string_pretty(&bindings) {
            let _ = fs::write(storage_dir.join("keymap.json"), json_str);
        }
        svc.inner.lock().unwrap().sim_keymap = bindings.clone();
        return Ok(bindings);
    }
    let base = svc.base_url()?;
    let client = http_client(8)?;
    let payload: Vec<Value> = bindings
        .iter()
        .map(|b| {
            json!({
                "index": b.index,
                "label": b.label,
                "mod": b.modifier,
                "key": b.key,
                "macro": b.macro_name,
            })
        })
        .collect();
    let resp = client
        .post(format!("{base}/api/keymap"))
        .json(&payload)
        .send()
        .map_err(|e| format!("保存机械轴座键位映射失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("小键盘返回 HTTP {}", resp.status()));
    }
    Ok(bindings)
}

pub fn default_keymap_21() -> Vec<KeypadKeyBinding> {
    let presets: [(&str, u8, u8, &str); 21] = [
        ("Esc", 0, 0x29, ""),
        ("Tab", 0, 0x2B, ""),
        ("Bksp", 0, 0x2A, ""),
        ("复制", 1, 0x06, "复制"),
        ("Num", 0, 0x53, ""),
        ("/", 0, 0x54, ""),
        ("*", 0, 0x55, ""),
        ("-", 0, 0x56, ""),
        ("7", 0, 0x5F, ""),
        ("8", 0, 0x60, ""),
        ("9", 0, 0x61, ""),
        ("+", 0, 0x57, ""),
        ("4", 0, 0x5C, ""),
        ("5", 0, 0x5D, ""),
        ("6", 0, 0x5E, ""),
        ("1", 0, 0x59, ""),
        ("2", 0, 0x5A, ""),
        ("3", 0, 0x5B, ""),
        ("Enter", 0, 0x58, ""),
        ("0", 0, 0x62, ""),
        (".", 0, 0x63, ""),
    ];
    presets
        .into_iter()
        .enumerate()
        .map(|(index, (label, modifier, key, macro_name))| KeypadKeyBinding {
            index,
            label: label.to_string(),
            modifier,
            key,
            macro_name: macro_name.to_string(),
        })
        .collect()
}

pub fn list_usb_hub_devices(svc: &KeypadHubService) -> Result<KeypadUsbOverview, String> {
    if svc.is_simulated() {
        let plugged = svc.inner.lock().unwrap().sim_usb_plugged;
        let mut devices = vec![KeypadUsbDeviceEntry {
            addr: 1,
            vid: 0x046D,
            pid: 0xC548,
            dev_class: 0x03,
            speed: 1,
            product: "Logitech Bolt Receiver (虚拟仿真)".to_string(),
        }];
        if plugged {
            devices.push(KeypadUsbDeviceEntry {
                addr: 2,
                vid: 0x0951,
                pid: 0x1666,
                dev_class: 0x08,
                speed: 2,
                product: "Kingston DataTraveler 32G (虚拟仿真)".to_string(),
            });
        }
        return Ok(KeypadUsbOverview {
            devices,
            msc: plugged,
            msc_name: if plugged {
                "Kingston_32G_SIM".to_string()
            } else {
                String::new()
            },
            msc_bytes: if plugged { 32_000_000_000 } else { 0 },
        });
    }
    let base = svc.base_url()?;
    let client = http_client(6)?;
    let v = client
        .get(format!("{base}/api/usb/devices"))
        .send()
        .map_err(|e| format!("读取小键盘无线 USB HUB 设备失败：{e}"))?
        .json::<Value>()
        .map_err(|e| format!("解析 USB HUB 设备 JSON 失败：{e}"))?;

    let mut devices = Vec::new();
    if let Some(arr) = v.get("devices").and_then(Value::as_array) {
        for item in arr {
            devices.push(KeypadUsbDeviceEntry {
                addr: item.get("addr").and_then(Value::as_u64).unwrap_or(0) as u32,
                vid: item.get("vid").and_then(Value::as_u64).unwrap_or(0) as u16,
                pid: item.get("pid").and_then(Value::as_u64).unwrap_or(0) as u16,
                dev_class: item.get("class").and_then(Value::as_u64).unwrap_or(0) as u8,
                speed: item.get("speed").and_then(Value::as_u64).unwrap_or(0) as u8,
                product: item
                    .get("product")
                    .and_then(Value::as_str)
                    .unwrap_or("USB Device")
                    .to_string(),
            });
        }
    }
    Ok(KeypadUsbOverview {
        devices,
        msc: v.get("msc").and_then(Value::as_bool).unwrap_or(false),
        msc_name: v
            .get("msc_name")
            .and_then(Value::as_str)
            .unwrap_or("")
            .to_string(),
        msc_bytes: v.get("msc_bytes").and_then(Value::as_f64).unwrap_or(0.0) as u64,
    })
}

fn percent_encode_query_val(s: &str) -> String {
    let mut out = String::with_capacity(s.len() * 2);
    for &b in s.as_bytes() {
        if b.is_ascii_alphanumeric() || matches!(b, b'/' | b'-' | b'_' | b'.') {
            out.push(b as char);
        } else {
            out.push_str(&format!("%{b:02X}"));
        }
    }
    out
}

fn resolve_sim_fs_path(svc: &KeypadHubService, remote_path: &str) -> Result<(std::path::PathBuf, u64), String> {
    if remote_path.contains("..") {
        return Err("路径不允许包含 ..".to_string());
    }
    let (storage_dir, usb_dir) = ensure_sim_sandbox_dirs()?;
    if let Some(sub) = remote_path.strip_prefix("/storage") {
        let rel = sub.trim_start_matches('/');
        let target = if rel.is_empty() { storage_dir } else { storage_dir.join(rel) };
        Ok((target, 11 * 1024 * 1024))
    } else if let Some(sub) = remote_path.strip_prefix("/usb") {
        if !svc.inner.lock().unwrap().sim_usb_plugged {
            return Err("虚拟 U 盘当前未插入（可点击仿真面板「插拔虚拟 32G U盘」重新挂载）".to_string());
        }
        let rel = sub.trim_start_matches('/');
        let target = if rel.is_empty() { usb_dir } else { usb_dir.join(rel) };
        Ok((target, 32_000_000_000))
    } else {
        Err(format!("不允许的仿真路径：{remote_path}"))
    }
}

pub fn fs_list(svc: &KeypadHubService, path: String) -> Result<KeypadFsListResponse, String> {
    if svc.is_simulated() {
        let (local_dir, cap_bytes) = resolve_sim_fs_path(svc, &path)?;
        fs::create_dir_all(&local_dir).map_err(|e| format!("打开仿真目录失败：{e}"))?;
        let mut entries = Vec::new();
        let mut used: u64 = 0;
        for item in fs::read_dir(&local_dir).map_err(|e| format!("读取仿真目录失败：{e}"))? {
            let Ok(entry) = item else { continue };
            let Ok(meta) = entry.metadata() else { continue };
            let size = if meta.is_dir() { 0 } else { meta.len() };
            used = used.saturating_add(size);
            let mtime = meta
                .modified()
                .ok()
                .and_then(|t| t.duration_since(UNIX_EPOCH).ok())
                .map(|d| d.as_secs() as i64)
                .unwrap_or(0);
            entries.push(KeypadFsEntry {
                name: entry.file_name().to_string_lossy().to_string(),
                dir: meta.is_dir(),
                size,
                mtime,
            });
        }
        entries.sort_by(|a, b| b.dir.cmp(&a.dir).then_with(|| a.name.cmp(&b.name)));
        return Ok(KeypadFsListResponse {
            path,
            total_bytes: cap_bytes,
            free_bytes: cap_bytes.saturating_sub(used),
            entries,
        });
    }
    let base = svc.base_url()?;
    let client = http_client(10)?;
    let encoded = percent_encode_query_val(&path);
    let v = client
        .get(format!("{base}/api/fs/list?path={encoded}"))
        .send()
        .map_err(|e| format!("读取小键盘目录 {path} 失败：{e}"))?
        .json::<Value>()
        .map_err(|e| format!("解析目录列表失败：{e}"))?;
    if v.get("ok").and_then(Value::as_bool) == Some(false) {
        let err = v
            .get("error")
            .and_then(Value::as_str)
            .unwrap_or("访问被拒绝或 U 盘未挂载");
        return Err(format!("读取 {path} 失败：{err}"));
    }
    let mut entries = Vec::new();
    if let Some(arr) = v.get("entries").and_then(Value::as_array) {
        for item in arr {
            entries.push(KeypadFsEntry {
                name: item
                    .get("name")
                    .and_then(Value::as_str)
                    .unwrap_or("")
                    .to_string(),
                dir: item.get("dir").and_then(Value::as_bool).unwrap_or(false),
                size: item.get("size").and_then(Value::as_f64).unwrap_or(0.0) as u64,
                mtime: item.get("mtime").and_then(Value::as_i64).unwrap_or(0),
            });
        }
    }
    entries.sort_by(|a, b| b.dir.cmp(&a.dir).then_with(|| a.name.cmp(&b.name)));
    Ok(KeypadFsListResponse {
        path: v
            .get("path")
            .and_then(Value::as_str)
            .unwrap_or(&path)
            .to_string(),
        total_bytes: v.get("total").and_then(Value::as_f64).unwrap_or(0.0) as u64,
        free_bytes: v.get("free").and_then(Value::as_f64).unwrap_or(0.0) as u64,
        entries,
    })
}

pub fn fs_action(svc: &KeypadHubService, endpoint: &str, body: Value) -> Result<(), String> {
    if svc.is_simulated() {
        match endpoint {
            "mkdir" => {
                let p = body.get("path").and_then(Value::as_str).unwrap_or("");
                let (target, _) = resolve_sim_fs_path(svc, p)?;
                fs::create_dir_all(target).map_err(|e| format!("创建仿真文件夹失败：{e}"))?;
            }
            "delete" => {
                let p = body.get("path").and_then(Value::as_str).unwrap_or("");
                let (target, _) = resolve_sim_fs_path(svc, p)?;
                if target.is_dir() {
                    fs::remove_dir_all(target).map_err(|e| format!("删除仿真文件夹失败：{e}"))?;
                } else if target.exists() {
                    fs::remove_file(target).map_err(|e| format!("删除仿真文件失败：{e}"))?;
                }
            }
            "rename" => {
                let src = body.get("src").and_then(Value::as_str).unwrap_or("");
                let dst = body.get("dst").and_then(Value::as_str).unwrap_or("");
                let (s_path, _) = resolve_sim_fs_path(svc, src)?;
                let (d_path, _) = resolve_sim_fs_path(svc, dst)?;
                fs::rename(s_path, d_path).map_err(|e| format!("重命名失败：{e}"))?;
            }
            "copy" => {
                let src = body.get("src").and_then(Value::as_str).unwrap_or("");
                let dst = body.get("dst").and_then(Value::as_str).unwrap_or("");
                let (s_path, _) = resolve_sim_fs_path(svc, src)?;
                let (d_path, _) = resolve_sim_fs_path(svc, dst)?;
                fs::copy(s_path, d_path).map_err(|e| format!("复制文件失败：{e}"))?;
            }
            other => return Err(format!("不支持的仿真文件操作：{other}")),
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(20)?;
    let v = client
        .post(format!("{base}/api/fs/{endpoint}"))
        .json(&body)
        .send()
        .map_err(|e| format!("执行文件操作 ({endpoint}) 失败：{e}"))?
        .json::<Value>()
        .map_err(|e| format!("解析文件操作响应失败：{e}"))?;
    if v.get("ok").and_then(Value::as_bool) == Some(false) {
        let err = v.get("error").and_then(Value::as_str).unwrap_or("操作失败");
        return Err(err.to_string());
    }
    Ok(())
}

pub fn fs_pick_and_upload(
    svc: &KeypadHubService,
    remote_dir: String,
    explicit_paths: Option<Vec<String>>,
) -> Result<Option<KeypadTransferStats>, String> {
    let local_paths: Vec<std::path::PathBuf> = match explicit_paths {
        Some(list) if !list.is_empty() => list.into_iter().map(Into::into).collect(),
        _ => {
            let Some(picked) = rfd::FileDialog::new()
                .set_title("选择上传到小键盘 / 无线 U 盘的文件")
                .pick_files()
            else {
                return Ok(None);
            };
            picked
        }
    };
    if local_paths.is_empty() {
        return Ok(None);
    }

    if svc.is_simulated() {
        let (dst_dir, _) = resolve_sim_fs_path(svc, &remote_dir)?;
        fs::create_dir_all(&dst_dir).map_err(|e| format!("创建目标仿真目录失败：{e}"))?;
        let started = Instant::now();
        let mut total_bytes: u64 = 0;
        for lp in &local_paths {
            let Some(fname) = lp.file_name().and_then(|s| s.to_str()) else {
                continue;
            };
            let data = fs::read(lp).map_err(|e| format!("读取 {fname} 失败：{e}"))?;
            total_bytes += data.len() as u64;
            fs::write(dst_dir.join(fname), data)
                .map_err(|e| format!("写入仿真目录失败：{e}"))?;
        }
        let elapsed_ms = started.elapsed().as_millis().max(1) as u64;
        let speed_kbps = (total_bytes as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0);
        return Ok(Some(KeypadTransferStats {
            files_count: local_paths.len(),
            total_bytes,
            elapsed_ms,
            speed_kbps,
        }));
    }

    let base = svc.base_url()?;
    let client = http_client(180)?;
    let started = Instant::now();
    let mut total_bytes: u64 = 0;
    let clean_dir = remote_dir.trim_end_matches('/');

    for lp in &local_paths {
        let Some(fname) = lp.file_name().and_then(|s| s.to_str()) else {
            continue;
        };
        let data = fs::read(lp).map_err(|e| format!("读取本地文件 {fname} 失败：{e}"))?;
        total_bytes += data.len() as u64;
        let remote_path = format!("{clean_dir}/{fname}");
        let encoded = percent_encode_query_val(&remote_path);
        let resp = client
            .post(format!("{base}/api/fs/upload?path={encoded}"))
            .header("Content-Type", "application/octet-stream")
            .body(data)
            .send()
            .map_err(|e| format!("上传 {fname} 失败：{e}"))?;
        if !resp.status().is_success() {
            return Err(format!("上传 {fname} 返回 HTTP {}", resp.status()));
        }
    }

    let elapsed_ms = started.elapsed().as_millis().max(1) as u64;
    let speed_kbps = (total_bytes as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0);
    Ok(Some(KeypadTransferStats {
        files_count: local_paths.len(),
        total_bytes,
        elapsed_ms,
        speed_kbps,
    }))
}

pub fn fs_download_to_local(
    svc: &KeypadHubService,
    remote_path: String,
) -> Result<Option<KeypadTransferStats>, String> {
    let default_name = Path::new(&remote_path)
        .file_name()
        .and_then(|s| s.to_str())
        .unwrap_or("download.bin");
    let Some(save_path) = rfd::FileDialog::new()
        .set_title("保存来自小键盘的文件")
        .set_file_name(default_name)
        .save_file()
    else {
        return Ok(None);
    };

    if svc.is_simulated() {
        let (src_path, _) = resolve_sim_fs_path(svc, &remote_path)?;
        let started = Instant::now();
        let total_bytes =
            fs::copy(&src_path, &save_path).map_err(|e| format!("复制仿真文件失败：{e}"))?;
        let elapsed_ms = started.elapsed().as_millis().max(1) as u64;
        let speed_kbps = (total_bytes as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0);
        return Ok(Some(KeypadTransferStats {
            files_count: 1,
            total_bytes,
            elapsed_ms,
            speed_kbps,
        }));
    }

    let base = svc.base_url()?;
    let client = http_client(180)?;
    let started = Instant::now();
    let encoded = percent_encode_query_val(&remote_path);
    let mut resp = client
        .get(format!("{base}/api/fs/download?path={encoded}"))
        .send()
        .map_err(|e| format!("下载 {remote_path} 失败：{e}"))?;
    if !resp.status().is_success() {
        return Err(format!("下载失败：HTTP {}", resp.status()));
    }
    let mut out = File::create(&save_path).map_err(|e| format!("创建本地文件失败：{e}"))?;
    let total_bytes = std::io::copy(&mut resp, &mut out)
        .map_err(|e| format!("写入下载文件失败：{e}"))?;

    let elapsed_ms = started.elapsed().as_millis().max(1) as u64;
    let speed_kbps = (total_bytes as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0);
    Ok(Some(KeypadTransferStats {
        files_count: 1,
        total_bytes,
        elapsed_ms,
        speed_kbps,
    }))
}

pub fn fs_speed_test(
    svc: &KeypadHubService,
    target_root: String,
) -> Result<KeypadSpeedTestResult, String> {
    let root = if target_root.starts_with("/usb") {
        "/usb"
    } else {
        "/storage"
    };
    if svc.is_simulated() {
        let (dir, _) = resolve_sim_fs_path(svc, root)?;
        let tmp = dir.join(".__lx_speedtest.tmp");
        let payload: Vec<u8> = (0..(256 * 1024)).map(|i| (i * 31 + 7) as u8).collect();
        let test_bytes = payload.len() as u64;
        let tw = Instant::now();
        fs::write(&tmp, &payload).map_err(|e| format!("仿真测速写入失败：{e}"))?;
        // Simulate realistic ESP-Hosted SDIO Wi-Fi throughput (~850 KB/s write, ~1280 KB/s read)
        thread::sleep(Duration::from_millis(280));
        let w_secs = tw.elapsed().as_secs_f64().max(0.001);
        let tr = Instant::now();
        let rb = fs::read(&tmp).map_err(|e| format!("仿真测速读取失败：{e}"))?;
        thread::sleep(Duration::from_millis(190));
        let r_secs = tr.elapsed().as_secs_f64().max(0.001);
        let _ = fs::remove_file(&tmp);
        if rb.len() as u64 != test_bytes {
            return Err("仿真测速校验不一致".to_string());
        }
        return Ok(KeypadSpeedTestResult {
            target_root: root.to_string(),
            test_bytes,
            write_kbps: (test_bytes as f64 / 1024.0) / w_secs,
            read_kbps: (test_bytes as f64 / 1024.0) / r_secs,
        });
    }
    let test_path = format!("{root}/.__lx_speedtest.tmp");
    let encoded = percent_encode_query_val(&test_path);
    let base = svc.base_url()?;
    let client = http_client(60)?;

    // 256 KB deterministic test block
    let payload: Vec<u8> = (0..(256 * 1024)).map(|i| (i * 31 + 7) as u8).collect();
    let test_bytes = payload.len() as u64;

    let t_write = Instant::now();
    let w_resp = client
        .post(format!("{base}/api/fs/upload?path={encoded}"))
        .header("Content-Type", "application/octet-stream")
        .body(payload)
        .send()
        .map_err(|e| format!("测速写入失败：{e}"))?;
    if !w_resp.status().is_success() {
        return Err(format!("测速写入失败：HTTP {}", w_resp.status()));
    }
    let w_secs = t_write.elapsed().as_secs_f64().max(0.001);

    let t_read = Instant::now();
    let r_bytes = client
        .get(format!("{base}/api/fs/download?path={encoded}"))
        .send()
        .map_err(|e| format!("测速读取失败：{e}"))?
        .bytes()
        .map_err(|e| format!("接收测速数据失败：{e}"))?;
    let r_secs = t_read.elapsed().as_secs_f64().max(0.001);

    // Always clean up temporary file
    let _ = fs_action(svc, "delete", json!({ "path": test_path }));

    if r_bytes.len() as u64 != test_bytes {
        return Err(format!(
            "测速读回字节数不一致（期望 {test_bytes}，实际 {}）",
            r_bytes.len()
        ));
    }

    Ok(KeypadSpeedTestResult {
        target_root: root.to_string(),
        test_bytes,
        write_kbps: (test_bytes as f64 / 1024.0) / w_secs,
        read_kbps: (test_bytes as f64 / 1024.0) / r_secs,
    })
}

pub fn upload_wallpaper_rgb565(svc: &KeypadHubService, rgb565_bytes: Vec<u8>) -> Result<(), String> {
    const EXPECTED_RAW_BYTES: usize = 480 * 854 * 2;
    if rgb565_bytes.len() != EXPECTED_RAW_BYTES {
        return Err(format!(
            "壁纸 RGB565 数据大小不匹配（需要 480×854×2 = {EXPECTED_RAW_BYTES} 字节，当前 {} 字节）",
            rgb565_bytes.len()
        ));
    }
    if svc.is_simulated() {
        let (storage_dir, _) = ensure_sim_sandbox_dirs()?;
        fs::write(storage_dir.join("bg.raw"), &rgb565_bytes)
            .map_err(|e| format!("写入仿真 /storage/bg.raw 失败：{e}"))?;
        if let Some(obj) = svc.inner.lock().unwrap().sim_config.as_object_mut() {
            obj.insert("bg_path".to_string(), json!("/storage/bg.raw"));
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(45)?;
    let v = client
        .post(format!("{base}/api/bg/upload"))
        .header("Content-Type", "application/octet-stream")
        .body(rgb565_bytes)
        .send()
        .map_err(|e| format!("上传副屏壁纸失败：{e}"))?
        .json::<Value>()
        .map_err(|e| format!("解析壁纸上传响应失败：{e}"))?;
    if v.get("ok").and_then(Value::as_bool) == Some(false) {
        let err = v.get("error").and_then(Value::as_str).unwrap_or("上传失败");
        return Err(format!("副屏拒绝壁纸数据：{err}"));
    }
    Ok(())
}

pub fn clear_wallpaper(svc: &KeypadHubService) -> Result<(), String> {
    if svc.is_simulated() {
        let (storage_dir, _) = ensure_sim_sandbox_dirs()?;
        let _ = fs::remove_file(storage_dir.join("bg.raw"));
        if let Some(obj) = svc.inner.lock().unwrap().sim_config.as_object_mut() {
            obj.insert("bg_path".to_string(), json!(""));
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(10)?;
    client
        .post(format!("{base}/api/bg/clear"))
        .send()
        .map_err(|e| format!("恢复默认壁纸失败：{e}"))?;
    Ok(())
}

pub fn voice_action(
    svc: &KeypadHubService,
    action: String,
    text: Option<String>,
) -> Result<(), String> {
    if svc.is_simulated() {
        let mut g = svc.inner.lock().unwrap();
        match action.as_str() {
            "start" => {
                if let Some(st) = g.status.as_mut() {
                    st.voice = "仿真拾音中…".to_string();
                }
                g.voice_logs.push_back(VoiceChatEntry {
                    timestamp_ms: now_ms(),
                    role: "state".to_string(),
                    text: "ES7210 四麦阵列已开始拾音（软件仿真）…".to_string(),
                });
            }
            "stop" => {
                if let Some(st) = g.status.as_mut() {
                    st.voice = "仿真待命".to_string();
                }
                g.voice_logs.push_back(VoiceChatEntry {
                    timestamp_ms: now_ms(),
                    role: "user".to_string(),
                    text: "（仿真语音识别）现在电脑 CPU 负载多少？".to_string(),
                });
                let cpu = g.pc_telemetry.cpu;
                let mem = g.pc_telemetry.mem;
                g.voice_logs.push_back(VoiceChatEntry {
                    timestamp_ms: now_ms(),
                    role: "reply".to_string(),
                    text: format!(
                        "（仿真 AI 回复）当前电脑 CPU 负载 {:.1}%，内存占用 {:.1}%，运行非常流畅！",
                        cpu, mem
                    ),
                });
            }
            "text" => {
                let prompt = text.unwrap_or_default();
                if prompt.trim().is_empty() {
                    return Err("请输入要发送给语音助手的文本。".to_string());
                }
                g.voice_logs.push_back(VoiceChatEntry {
                    timestamp_ms: now_ms(),
                    role: "user".to_string(),
                    text: prompt.trim().to_string(),
                });
                g.voice_logs.push_back(VoiceChatEntry {
                    timestamp_ms: now_ms(),
                    role: "reply".to_string(),
                    text: format!(
                        "（仿真 DeepSeek 回复）已收到您的指令「{}」，ES8311 语音播报仿真完成。",
                        prompt.trim()
                    ),
                });
            }
            other => return Err(format!("未知的语音操作：{other}")),
        }
        while g.voice_logs.len() > 40 {
            g.voice_logs.pop_front();
        }
        return Ok(());
    }
    let base = svc.base_url()?;
    let client = http_client(12)?;
    match action.as_str() {
        "start" => {
            client
                .post(format!("{base}/api/voice/start"))
                .send()
                .map_err(|e| format!("启动小键盘录音失败：{e}"))?;
        }
        "stop" => {
            client
                .post(format!("{base}/api/voice/stop"))
                .send()
                .map_err(|e| format!("停止小键盘录音失败：{e}"))?;
        }
        "text" => {
            let prompt = text.unwrap_or_default();
            if prompt.trim().is_empty() {
                return Err("请输入要发送给语音助手的文本。".to_string());
            }
            client
                .post(format!("{base}/api/voice"))
                .json(&json!({ "text": prompt.trim() }))
                .send()
                .map_err(|e| format!("发送语音助手文本失败：{e}"))?;
        }
        other => return Err(format!("未知的语音操作：{other}")),
    }
    Ok(())
}

pub fn system_action(svc: &KeypadHubService, action: String) -> Result<(), String> {
    if svc.is_simulated() {
        match action.as_str() {
            "usb_toggle" => {
                let mut g = svc.inner.lock().unwrap();
                if let Some(st) = g.status.as_mut() {
                    st.usb_role = if st.usb_role == "wired" {
                        "wireless".to_string()
                    } else {
                        "wired".to_string()
                    };
                }
            }
            "reboot" => {
                svc.inner.lock().unwrap().sim_started_at = Instant::now();
            }
            "poweroff" => {
                let _ = svc.disconnect();
            }
            "factory" => {
                let mut g = svc.inner.lock().unwrap();
                g.sim_config = default_sim_config();
                g.sim_keymap = default_keymap_21();
                g.cached_macros = default_sim_macros();
            }
            other => return Err(format!("未知系统操作：{other}")),
        }
        return Ok(());
    }
    let endpoint = match action.as_str() {
        "usb_toggle" => "/api/usb_mode/toggle",
        "reboot" => "/api/reboot",
        "poweroff" => "/api/poweroff",
        "factory" => "/api/factory",
        other => return Err(format!("未知系统操作：{other}")),
    };
    let base = svc.base_url()?;
    let client = http_client(6)?;
    client
        .post(format!("{base}{endpoint}"))
        .send()
        .map_err(|e| format!("执行小键盘系统指令 ({action}) 失败：{e}"))?;
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn maps_hid_keycodes_including_numpad_to_win32_vk() {
        assert_eq!(hid_usage_to_win32_vk(0x04), Some(0x41)); // 'A'
        assert_eq!(hid_usage_to_win32_vk(0x06), Some(0x43)); // 'C' (Ctrl+C)
        assert_eq!(hid_usage_to_win32_vk(0x28), Some(0x0D)); // Enter
        assert_eq!(hid_usage_to_win32_vk(0x53), Some(0x90)); // NumLock
        assert_eq!(hid_usage_to_win32_vk(0x59), Some(0x61)); // Numpad 1
        assert_eq!(hid_usage_to_win32_vk(0x62), Some(0x60)); // Numpad 0
        assert_eq!(hid_usage_to_win32_vk(0x63), Some(0x6E)); // Numpad .
    }

    #[test]
    fn builds_complete_21_key_default_switch_matrix_layout() {
        let km = default_keymap_21();
        assert_eq!(km.len(), 21);
        assert_eq!(km[0].label, "Esc");
        assert_eq!(km[3].macro_name, "复制");
        assert_eq!(km[4].label, "Num");
        assert_eq!(km[19].label, "0");
    }

    #[test]
    fn virtual_hardware_simulator_lifecycle_works_without_physical_device() {
        let svc = KeypadHubService::new();
        let snap1 = svc.sim_trigger("snap_left".to_string(), None).unwrap();
        assert!(snap1.connected && snap1.simulated);
        assert_eq!(snap1.status.as_ref().unwrap().side, "left");
        assert_eq!(snap1.status.as_ref().unwrap().module, "screen");

        let snap2 = svc.sim_trigger("swap_matrix".to_string(), None).unwrap();
        assert_eq!(snap2.status.as_ref().unwrap().module, "matrix");
        assert!(!snap2.status.as_ref().unwrap().gt911);

        let usb_list = fs_list(&svc, "/usb".to_string()).unwrap();
        assert!(usb_list
            .entries
            .iter()
            .any(|e| e.name.contains("README")));

        let snap3 = svc.sim_trigger("detach".to_string(), None).unwrap();
        assert!(!snap3.connected && !snap3.simulated);
    }
}
