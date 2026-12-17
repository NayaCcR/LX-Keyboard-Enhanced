//! Localhost HTTP Control & Automation API (`http://127.0.0.1:3233`), strictly gated by
//! Developer Mode (`设置 → 开发者选项`).
//!
//! Security boundary:
//! - Binds strictly to `127.0.0.1:3233` (loopback-only; never exposed on LAN interfaces).
//! - Disabled by default (`developer_mode = false`). Any HTTP request while disabled
//!   immediately receives `403 Forbidden` (`code = "DEVELOPER_MODE_REQUIRED"`) with zero side effects.

use std::collections::HashMap;
use std::fs;
use std::io::{Read, Write};
use std::net::{TcpListener, TcpStream};
use std::path::PathBuf;
use std::sync::atomic::{AtomicBool, Ordering};
use std::sync::{Arc, Mutex};
use std::thread;
use std::time::Duration;

use serde::{Deserialize, Serialize};
use serde_json::{json, Value};
use tauri::AppHandle;

use crate::keypad_hub::{self, KeypadHubService, KeypadKeyBinding, KeypadMacroItem};
use crate::knob::{KnobActionInput, KnobConfig, KnobService};
use crate::lighting::{self, SaveLightingInput};
use crate::music::{MusicReactiveEngine, MusicReactiveParams};
use crate::settings::{self, BatteryPaletteState, CustomKeysState, PowerSettingsState};
use crate::v3::{self, BleActionInput, ConnectionTarget};

pub const DEV_HTTP_API_ADDR: &str = "127.0.0.1:3233";
pub const DEV_HTTP_API_PORT: u16 = 3233;
const MAX_HTTP_REQ_BYTES: usize = 65_536;

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DeveloperApiStatus {
    pub enabled: bool,
    pub listening: bool,
    pub bind_addr: String,
    pub base_url: String,
}

#[derive(Debug, Serialize, Deserialize)]
struct PersistedDevGate {
    developer_mode: bool,
}

fn dev_gate_storage_path() -> PathBuf {
    let dir = std::env::var("LOCALAPPDATA")
        .map(PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir())
        .join("LXKeyboardDesktop");
    let _ = fs::create_dir_all(&dir);
    dir.join("dev_mode.json")
}

fn load_persisted_dev_mode() -> bool {
    let path = dev_gate_storage_path();
    fs::read_to_string(path)
        .ok()
        .and_then(|raw| serde_json::from_str::<PersistedDevGate>(&raw).ok())
        .map(|p| p.developer_mode)
        .unwrap_or(false)
}

fn save_persisted_dev_mode(enabled: bool) {
    let path = dev_gate_storage_path();
    if let Ok(raw) = serde_json::to_string_pretty(&PersistedDevGate {
        developer_mode: enabled,
    }) {
        let _ = fs::write(path, raw);
    }
}

pub struct DeveloperApiService {
    enabled: AtomicBool,
    listening: AtomicBool,
    device_lock: Arc<Mutex<()>>,
    music: Arc<MusicReactiveEngine>,
    keypad: Arc<KeypadHubService>,
    knob: Arc<KnobService>,
    app_slot: Mutex<Option<AppHandle>>,
}

impl DeveloperApiService {
    pub fn new(
        device_lock: Arc<Mutex<()>>,
        music: Arc<MusicReactiveEngine>,
        keypad: Arc<KeypadHubService>,
        knob: Arc<KnobService>,
    ) -> Arc<Self> {
        let initial_enabled = load_persisted_dev_mode();
        let svc = Arc::new(Self {
            enabled: AtomicBool::new(initial_enabled),
            listening: AtomicBool::new(false),
            device_lock,
            music,
            keypad,
            knob,
            app_slot: Mutex::new(None),
        });
        Self::spawn_http_thread(Arc::clone(&svc));
        svc
    }

    #[cfg(test)]
    pub(crate) fn new_for_test(initial_enabled: bool) -> Arc<Self> {
        Arc::new(Self {
            enabled: AtomicBool::new(initial_enabled),
            listening: AtomicBool::new(true),
            device_lock: Arc::new(Mutex::new(())),
            music: Arc::new(MusicReactiveEngine::default()),
            keypad: Arc::new(KeypadHubService::new()),
            knob: Arc::new(KnobService::new()),
            app_slot: Mutex::new(None),
        })
    }

    pub fn bind_app_handle(&self, app: AppHandle) {
        if let Ok(mut g) = self.app_slot.lock() {
            *g = Some(app);
        }
    }

    pub fn is_enabled(&self) -> bool {
        self.enabled.load(Ordering::Acquire)
    }

    pub fn set_enabled(&self, enabled: bool) -> DeveloperApiStatus {
        self.enabled.store(enabled, Ordering::Release);
        save_persisted_dev_mode(enabled);
        self.status()
    }

    pub fn status(&self) -> DeveloperApiStatus {
        DeveloperApiStatus {
            enabled: self.is_enabled(),
            listening: self.listening.load(Ordering::Acquire),
            bind_addr: DEV_HTTP_API_ADDR.to_string(),
            base_url: format!("http://{DEV_HTTP_API_ADDR}"),
        }
    }

    fn spawn_http_thread(svc: Arc<Self>) {
        thread::spawn(move || {
            let Ok(listener) = TcpListener::bind(DEV_HTTP_API_ADDR) else {
                svc.listening.store(false, Ordering::Release);
                return;
            };
            svc.listening.store(true, Ordering::Release);
            for stream in listener.incoming().flatten() {
                let svc_clone = Arc::clone(&svc);
                thread::spawn(move || {
                    let _ = handle_http_stream(&svc_clone, stream);
                });
            }
        });
    }

    fn with_hw_lock<T, F>(&self, f: F) -> Result<T, String>
    where
        F: FnOnce() -> Result<T, String>,
    {
        let _pause = self.music.pause_for_config();
        let _guard = self
            .device_lock
            .lock()
            .map_err(|_| "硬件通信互斥锁异常".to_string())?;
        f()
    }

    pub(crate) fn dispatch_request(
        &self,
        method: &str,
        raw_uri: &str,
        body_bytes: &[u8],
    ) -> (u16, Value) {
        if !self.is_enabled() {
            return (
                403,
                json!({
                    "ok": false,
                    "code": "DEVELOPER_MODE_REQUIRED",
                    "port": DEV_HTTP_API_PORT,
                    "error": "本地 HTTP API 未启用：请先在上位机右上角「设置 → 开发者选项」中打开开关。"
                }),
            );
        }

        let (raw_path, raw_query) = match raw_uri.split_once('?') {
            Some((p, q)) => (p, q),
            None => (raw_uri, ""),
        };
        let path = {
            let trimmed = raw_path.trim_end_matches('/');
            if trimmed.is_empty() {
                "/"
            } else {
                trimmed
            }
        };
        let query = parse_query_map(raw_query);
        let body: Value = if body_bytes.is_empty() {
            Value::Null
        } else {
            serde_json::from_slice(body_bytes).unwrap_or(Value::Null)
        };

        let target = parse_optional_target(&query, &body);
        let port_opt = query
            .get("port")
            .cloned()
            .or_else(|| body.get("port").and_then(Value::as_str).map(str::to_string))
            .or_else(|| {
                target
                    .as_ref()
                    .filter(|t| t.transport == "usb")
                    .map(|t| t.id.clone())
            });

        let outcome: Result<Value, (u16, String)> = (|| match (method, path) {
            /* ==================== 0. Index & Health ==================== */
            ("GET", "/") | ("GET", "/api") | ("GET", "/api/v1") | ("GET", "/api/v1/endpoints") => {
                Ok(api_catalog_json())
            }
            ("GET", "/api/v1/health") | ("GET", "/api/v1/status") => {
                let targets = v3::discover_targets().ok();
                Ok(json!({
                    "ok": true,
                    "service": "LX-Keyboard-Desktop Local Control API",
                    "version": env!("CARGO_PKG_VERSION"),
                    "developerMode": true,
                    "bindAddr": DEV_HTTP_API_ADDR,
                    "discoveredTargets": targets,
                    "knob": self.knob.snapshot(),
                    "music": self.music.snapshot(),
                    "keypad": self.keypad.snapshot(),
                }))
            }

            /* ==================== 1. Keyboard Device & BLE ==================== */
            ("GET", "/api/v1/device/targets") => v3::discover_targets()
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("GET", "/api/v1/device/overview") => self
                .with_hw_lock(|| v3::probe_overview(target.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("GET", "/api/v1/device/battery") => self
                .with_hw_lock(|| v3::refresh_status_and_battery(target.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/device/mode") => {
                let input_mode = parse_input_transport(&query, &body).map_err(|e| (400, e))?;
                let usb_policy = parse_usb_policy(&query, &body).map_err(|e| (400, e))?;
                self.with_hw_lock(|| v3::set_mode_and_usb_policy(target.clone(), input_mode, usb_policy))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/device/ble") => self
                .with_hw_lock(|| v3::read_ble_status(target.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/device/ble/action") => {
                let action: BleActionInput =
                    serde_json::from_value(body.clone()).map_err(|e| {
                        (
                            400,
                            format!("解析 BLE 操作 JSON 失败（需包含 kind 字段）：{e}"),
                        )
                    })?;
                self.with_hw_lock(|| v3::execute_ble_action(target.clone(), action))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            /* ==================== 2. Lighting & Music Reactive ==================== */
            ("GET", "/api/v1/lighting") => self
                .with_hw_lock(|| lighting::read_keyboard_lighting(port_opt.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/lighting") => {
                let current = self
                    .with_hw_lock(|| lighting::read_keyboard_lighting(port_opt.clone()))
                    .ok();
                let save_in = build_save_lighting_input(&query, &body, current.as_ref())
                    .map_err(|e| (400, e))?;
                self.with_hw_lock(|| lighting::save_keyboard_lighting(port_opt.clone(), save_in))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/music") => serde_json::to_value(self.music.snapshot())
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (500, e.to_string())),

            ("POST", "/api/v1/music/start") => {
                let params: MusicReactiveParams = if body.is_null() {
                    self.music.snapshot().params
                } else {
                    serde_json::from_value(body.clone()).unwrap_or_default()
                };
                let app_opt = self.app_slot.lock().ok().and_then(|g| g.clone());
                match app_opt {
                    Some(app) => Ok(json!({
                        "ok": true,
                        "data": self.music.start(app, params),
                    })),
                    None => Err((500, "桌面窗口句柄尚未初始化".to_string())),
                }
            }

            ("POST", "/api/v1/music/stop") => {
                let app_opt = self.app_slot.lock().ok().and_then(|g| g.clone());
                Ok(json!({
                    "ok": true,
                    "data": self.music.stop(app_opt.as_ref()),
                }))
            }

            /* ==================== 3. Custom Keys, Power & Battery Palette ==================== */
            ("GET", "/api/v1/keys") => self
                .with_hw_lock(|| settings::read_custom_keys(port_opt.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/keys") => {
                let desired: CustomKeysState = serde_json::from_value(body.clone())
                    .map_err(|e| (400, format!("解析自定义双键 JSON 失败：{e}")))?;
                self.with_hw_lock(|| settings::save_custom_keys(port_opt.clone(), desired))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/power") => self
                .with_hw_lock(|| settings::read_power_settings(port_opt.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/power") => {
                let desired: PowerSettingsState = serde_json::from_value(body.clone())
                    .map_err(|e| (400, format!("解析电源策略 JSON 失败：{e}")))?;
                self.with_hw_lock(|| settings::save_power_settings(port_opt.clone(), desired))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/battery-palette") => self
                .with_hw_lock(|| settings::read_battery_palette(port_opt.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/battery-palette") => {
                let desired: BatteryPaletteState = serde_json::from_value(body.clone())
                    .map_err(|e| (400, format!("解析电量条调色板 JSON 失败：{e}")))?;
                self.with_hw_lock(|| settings::save_battery_palette(port_opt.clone(), desired))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            /* ==================== 4. Smart Motorized FOC Knob ==================== */
            ("GET", "/api/v1/knob/state") => serde_json::to_value(self.knob.snapshot())
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (500, e.to_string())),

            ("GET", "/api/v1/knob/config") => self
                .with_hw_lock(|| self.knob.read_config(target.clone()))
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/knob/config") => {
                let cfg: KnobConfig = serde_json::from_value(
                    body.get("config").cloned().unwrap_or_else(|| body.clone()),
                )
                .map_err(|e| (400, format!("解析旋钮预设配置 JSON 失败：{e}")))?;
                self.with_hw_lock(|| self.knob.save_config(target.clone(), cfg))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/knob/rotate") | ("POST", "/api/v1/knob/rotate") => {
                let trigger_action = parse_bool_param(&query, &body, "triggerAction", true);
                let hold_down = parse_bool_param(&query, &body, "holdDown", false);
                let target_angle_opt = query
                    .get("targetAngle")
                    .or_else(|| query.get("angleDeg"))
                    .and_then(|s| s.parse::<f64>().ok())
                    .or_else(|| body.get("targetAngle").and_then(Value::as_f64))
                    .or_else(|| body.get("angleDeg").and_then(Value::as_f64));
                let degrees_opt = parse_i64_param(&query, &body, "degrees");
                let steps_opt = parse_i64_param(&query, &body, "steps");

                let action = if let Some(angle_deg) = target_angle_opt {
                    KnobActionInput::ServoAngle {
                        angle_deg,
                        trigger_action,
                        release: parse_bool_param(&query, &body, "release", true),
                        hold_down,
                    }
                } else if let Some(deg) = degrees_opt {
                    KnobActionInput::RotateDegrees {
                        degrees: deg.clamp(-720, 720) as i16,
                        trigger_action,
                    }
                } else {
                    let s = steps_opt.unwrap_or(1).clamp(-32, 32) as i8;
                    KnobActionInput::RotateSteps {
                        steps: s,
                        trigger_action,
                        hold_down,
                    }
                };
                self.with_hw_lock(|| self.knob.execute_action(target.clone(), action))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/knob/press") | ("POST", "/api/v1/knob/press") => {
                let long_press = parse_bool_param(&query, &body, "longPress", false)
                    || parse_bool_param(&query, &body, "long", false);
                self.with_hw_lock(|| {
                    self.knob
                        .execute_action(target.clone(), KnobActionInput::VirtualPress { long_press })
                })
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/knob/pulse") | ("POST", "/api/v1/knob/pulse") => {
                let strength = parse_i64_param(&query, &body, "strength")
                    .unwrap_or(1)
                    .clamp(1, 3) as u8;
                self.with_hw_lock(|| {
                    self.knob
                        .execute_action(target.clone(), KnobActionInput::HapticPulse { strength })
                })
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/knob/preset") | ("GET", "/api/v1/knob/preset") => {
                let preset_index = parse_i64_param(&query, &body, "presetIndex")
                    .or_else(|| parse_i64_param(&query, &body, "preset"))
                    .map(|v| v.clamp(0, 3) as u8);
                let custom_mode = if query.contains_key("customMode") || body.get("customMode").is_some() {
                    Some(parse_bool_param(&query, &body, "customMode", true))
                } else {
                    None
                };
                self.with_hw_lock(|| {
                    self.knob.execute_action(
                        target.clone(),
                        KnobActionInput::SelectPreset {
                            preset_index,
                            custom_mode,
                        },
                    )
                })
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/knob/haptic") | ("GET", "/api/v1/knob/haptic") => {
                let profile_id = parse_i64_param(&query, &body, "profileId")
                    .or_else(|| parse_i64_param(&query, &body, "profile"))
                    .unwrap_or(7)
                    .clamp(0, 10) as u8;
                self.with_hw_lock(|| {
                    self.knob.execute_action(
                        target.clone(),
                        KnobActionInput::SetHapticProfile { profile_id },
                    )
                })
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/knob/strain") | ("GET", "/api/v1/knob/strain") => {
                let press_pct = parse_i64_param(&query, &body, "pressPct")
                    .or_else(|| parse_i64_param(&query, &body, "press_pct"))
                    .map(|v| v.clamp(15, 160) as u8);
                let debounce_ms = parse_i64_param(&query, &body, "debounceMs")
                    .or_else(|| parse_i64_param(&query, &body, "debounce_ms"))
                    .map(|v| v.clamp(40, 240) as u8);
                let save_nvs = parse_bool_param(&query, &body, "saveNvs", true);
                let tare_zero = parse_bool_param(&query, &body, "tareZero", false);
                self.with_hw_lock(|| {
                    self.knob.execute_action(
                        target.clone(),
                        KnobActionInput::SetStrainTuning {
                            press_pct,
                            debounce_ms,
                            save_nvs,
                            tare_zero,
                        },
                    )
                })
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e))
            }

            /* ==================== 5. Magnetic Companion Keypad ==================== */
            ("GET", "/api/v1/keypad/status")
            | ("GET", "/api/debug/status")
            | ("GET", "/status")
            | ("POST", "/status") => serde_json::to_value(self.keypad.snapshot())
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (500, e.to_string())),

            ("GET", "/api/v1/keypad/connect")
            | ("POST", "/api/v1/keypad/connect")
            | ("GET", "/api/debug/connect")
            | ("POST", "/api/debug/connect")
            | ("GET", "/connect")
            | ("POST", "/connect") => {
                let host = query
                    .get("host")
                    .cloned()
                    .or_else(|| body.get("host").and_then(Value::as_str).map(str::to_string))
                    .unwrap_or_else(|| "127.0.0.1".to_string());
                let kp_port = parse_i64_param(&query, &body, "port")
                    .unwrap_or(18080)
                    .clamp(1, 65535) as u16;
                let _ = self.keypad.set_options(Some(true), None, None);
                self.keypad
                    .connect(host, kp_port)
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/keypad/disconnect") | ("GET", "/api/v1/keypad/disconnect") => {
                serde_json::to_value(self.keypad.disconnect())
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (500, e.to_string()))
            }

            ("GET", "/api/v1/keypad/keymap") => keypad_hub::read_keymap(&self.keypad)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/keypad/keymap") => {
                let bindings: Vec<KeypadKeyBinding> = serde_json::from_value(
                    body.get("keys").cloned().unwrap_or_else(|| body.clone()),
                )
                .map_err(|e| (400, format!("解析 21 键轴座映射 JSON 失败：{e}")))?;
                keypad_hub::save_keymap(&self.keypad, bindings)
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("GET", "/api/v1/keypad/macros") => keypad_hub::read_macros(&self.keypad)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/keypad/macros") => {
                let macros: Vec<KeypadMacroItem> = serde_json::from_value(
                    body.get("macros").cloned().unwrap_or_else(|| body.clone()),
                )
                .map_err(|e| (400, format!("解析宏列表 JSON 失败：{e}")))?;
                keypad_hub::save_macros(&self.keypad, macros)
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/keypad/macro/play") | ("GET", "/api/v1/keypad/macro/play") => {
                let name = query
                    .get("name")
                    .cloned()
                    .or_else(|| body.get("name").and_then(Value::as_str).map(str::to_string))
                    .unwrap_or_default();
                keypad_hub::play_macro(&self.keypad, name)
                    .map(|()| json!({ "ok": true }))
                    .map_err(|e| (400, e))
            }

            ("POST", "/api/v1/keypad/led") => keypad_hub::set_led(&self.keypad, body.clone())
                .map(|()| json!({ "ok": true }))
                .map_err(|e| (400, e)),

            ("POST", "/api/v1/keypad/sim") | ("GET", "/api/v1/keypad/sim") => {
                let action = query
                    .get("action")
                    .cloned()
                    .or_else(|| body.get("action").and_then(Value::as_str).map(str::to_string))
                    .unwrap_or_else(|| "snap_right".to_string());
                let key_idx = parse_i64_param(&query, &body, "key")
                    .or_else(|| parse_i64_param(&query, &body, "keyIndex"))
                    .map(|k| k.max(0) as usize);
                self.keypad
                    .sim_trigger(action, key_idx)
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            /* Backward-compatible short simulation aliases */
            (_, "/api/debug/snap_left") | (_, "/snap_left") => self
                .keypad
                .sim_trigger("snap_left".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/snap_right") | (_, "/snap_right") => self
                .keypad
                .sim_trigger("snap_right".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/detach") | (_, "/detach") => self
                .keypad
                .sim_trigger("detach".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/swap_screen") | (_, "/swap_screen") => self
                .keypad
                .sim_trigger("swap_screen".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/swap_matrix") | (_, "/swap_matrix") => self
                .keypad
                .sim_trigger("swap_matrix".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/toggle_usb") | (_, "/toggle_usb") => self
                .keypad
                .sim_trigger("toggle_usb_drive".to_string(), None)
                .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                .map(|data| json!({ "ok": true, "data": data }))
                .map_err(|e| (400, e)),
            (_, "/api/debug/press_key") | (_, "/press_key") => {
                let idx = parse_i64_param(&query, &body, "key")
                    .or_else(|| parse_i64_param(&query, &body, "keyIndex"))
                    .unwrap_or(0)
                    .max(0) as usize;
                self.keypad
                    .sim_trigger("press_key".to_string(), Some(idx))
                    .and_then(|v| serde_json::to_value(v).map_err(|e| e.to_string()))
                    .map(|data| json!({ "ok": true, "data": data }))
                    .map_err(|e| (400, e))
            }

            _ => Err((404, format!("未找到 HTTP API 路由：{method} {path}"))),
        })();

        match outcome {
            Ok(val) => (200, val),
            Err((code, msg)) => (
                code,
                json!({
                    "ok": false,
                    "error": msg,
                }),
            ),
        }
    }
}

fn handle_http_stream(svc: &DeveloperApiService, mut stream: TcpStream) -> std::io::Result<()> {
    let _ = stream.set_read_timeout(Some(Duration::from_millis(1800)));
    let _ = stream.set_write_timeout(Some(Duration::from_millis(1800)));

    let mut raw: Vec<u8> = Vec::with_capacity(4096);
    let mut chunk = [0u8; 4096];
    let header_end = loop {
        let n = stream.read(&mut chunk)?;
        if n == 0 {
            return Ok(());
        }
        raw.extend_from_slice(&chunk[..n]);
        if let Some(pos) = find_double_crlf(&raw) {
            break pos;
        }
        if raw.len() >= MAX_HTTP_REQ_BYTES {
            return write_json_response(
                &mut stream,
                413,
                &json!({ "ok": false, "error": "请求头或载荷超出 64 KiB 限制" }),
            );
        }
    };

    let header_str = String::from_utf8_lossy(&raw[..header_end]);
    let mut lines = header_str.lines();
    let req_line = lines.next().unwrap_or("");
    let mut req_parts = req_line.split_whitespace();
    let method = req_parts.next().unwrap_or("GET").to_ascii_uppercase();
    let uri = req_parts.next().unwrap_or("/").to_string();

    if method == "OPTIONS" {
        let preflight = "HTTP/1.1 204 No Content\r\nAccess-Control-Allow-Origin: *\r\nAccess-Control-Allow-Methods: GET, POST, OPTIONS\r\nAccess-Control-Allow-Headers: Content-Type\r\nConnection: close\r\n\r\n";
        stream.write_all(preflight.as_bytes())?;
        return stream.flush();
    }

    let mut content_len = 0usize;
    for line in lines {
        if let Some((k, v)) = line.split_once(':') {
            if k.trim().eq_ignore_ascii_case("content-length") {
                content_len = v.trim().parse::<usize>().unwrap_or(0);
            }
        }
    }
    if content_len > MAX_HTTP_REQ_BYTES {
        return write_json_response(
            &mut stream,
            413,
            &json!({ "ok": false, "error": "请求载荷超出 64 KiB 限制" }),
        );
    }

    let body_start = header_end + 4;
    while raw.len().saturating_sub(body_start) < content_len {
        let n = stream.read(&mut chunk)?;
        if n == 0 {
            break;
        }
        raw.extend_from_slice(&chunk[..n]);
    }
    let available = raw.len().saturating_sub(body_start);
    let body_slice = &raw[body_start..body_start + available.min(content_len.max(available))];

    let (status_code, resp_json) = svc.dispatch_request(&method, &uri, body_slice);
    write_json_response(&mut stream, status_code, &resp_json)
}

fn find_double_crlf(buf: &[u8]) -> Option<usize> {
    buf.windows(4).position(|w| w == b"\r\n\r\n")
}

fn write_json_response(
    stream: &mut TcpStream,
    status_code: u16,
    payload: &Value,
) -> std::io::Result<()> {
    let reason = match status_code {
        200 => "OK",
        400 => "Bad Request",
        403 => "Forbidden",
        404 => "Not Found",
        413 => "Payload Too Large",
        _ => "Internal Server Error",
    };
    let body = serde_json::to_string(payload).unwrap_or_else(|_| "{}".to_string());
    let head = format!(
        "HTTP/1.1 {status_code} {reason}\r\nContent-Type: application/json; charset=utf-8\r\nAccess-Control-Allow-Origin: *\r\nContent-Length: {}\r\nConnection: close\r\n\r\n",
        body.len()
    );
    stream.write_all(head.as_bytes())?;
    stream.write_all(body.as_bytes())?;
    stream.flush()
}

fn parse_query_map(query: &str) -> HashMap<String, String> {
    let mut map = HashMap::new();
    for pair in query.split('&') {
        if pair.is_empty() {
            continue;
        }
        if let Some((k, v)) = pair.split_once('=') {
            map.insert(percent_decode(k), percent_decode(v));
        } else {
            map.insert(percent_decode(pair), "1".to_string());
        }
    }
    map
}

fn percent_decode(s: &str) -> String {
    let bytes = s.as_bytes();
    let mut out = Vec::with_capacity(bytes.len());
    let mut i = 0;
    while i < bytes.len() {
        if bytes[i] == b'+' {
            out.push(b' ');
            i += 1;
        } else if bytes[i] == b'%' && i + 2 < bytes.len() {
            if let Ok(hex_str) = std::str::from_utf8(&bytes[i + 1..i + 3]) {
                if let Ok(val) = u8::from_str_radix(hex_str, 16) {
                    out.push(val);
                    i += 3;
                    continue;
                }
            }
            out.push(bytes[i]);
            i += 1;
        } else {
            out.push(bytes[i]);
            i += 1;
        }
    }
    String::from_utf8_lossy(&out).to_string()
}

fn parse_optional_target(
    query: &HashMap<String, String>,
    body: &Value,
) -> Option<ConnectionTarget> {
    if let Some(obj) = body.get("target") {
        if let Ok(t) = serde_json::from_value::<ConnectionTarget>(obj.clone()) {
            return Some(t);
        }
    }
    let transport = query
        .get("transport")
        .cloned()
        .or_else(|| body.get("transport").and_then(Value::as_str).map(str::to_string));
    let id = query
        .get("targetId")
        .cloned()
        .or_else(|| body.get("targetId").and_then(Value::as_str).map(str::to_string));
    match (transport, id) {
        (Some(tr), Some(tid)) if !tr.is_empty() && !tid.is_empty() => {
            Some(ConnectionTarget { transport: tr, id: tid })
        }
        _ => None,
    }
}

fn parse_i64_param(query: &HashMap<String, String>, body: &Value, key: &str) -> Option<i64> {
    query
        .get(key)
        .and_then(|s| s.parse::<i64>().ok())
        .or_else(|| body.get(key).and_then(Value::as_i64))
}

fn parse_bool_param(
    query: &HashMap<String, String>,
    body: &Value,
    key: &str,
    default: bool,
) -> bool {
    if let Some(s) = query.get(key) {
        return matches!(s.to_ascii_lowercase().as_str(), "1" | "true" | "yes" | "on");
    }
    if let Some(v) = body.get(key) {
        if let Some(b) = v.as_bool() {
            return b;
        }
        if let Some(n) = v.as_i64() {
            return n != 0;
        }
    }
    default
}

fn parse_input_transport(
    query: &HashMap<String, String>,
    body: &Value,
) -> Result<u8, String> {
    if let Some(n) = parse_i64_param(query, body, "inputTransport")
        .or_else(|| parse_i64_param(query, body, "mode"))
    {
        return Ok(n as u8);
    }
    if let Some(s) = query
        .get("mode")
        .map(String::as_str)
        .or_else(|| body.get("mode").and_then(Value::as_str))
        .or_else(|| body.get("inputTransport").and_then(Value::as_str))
    {
        return match s.to_ascii_lowercase().as_str() {
            "usb" => Ok(0),
            "ble" | "bluetooth" => Ok(1),
            "wifi" | "wi-fi" => Ok(2),
            "espnow" | "esp-now" | "2.4g" => Ok(3),
            "sle" | "nearlink" => Ok(4),
            "keep" => Ok(0xFF),
            other => Err(format!("未知输入通道名称：{other}")),
        };
    }
    Ok(0xFF)
}

fn parse_usb_policy(query: &HashMap<String, String>, body: &Value) -> Result<u8, String> {
    if let Some(n) = parse_i64_param(query, body, "usbPolicy") {
        return Ok(n as u8);
    }
    if let Some(s) = query
        .get("usbPolicy")
        .map(String::as_str)
        .or_else(|| body.get("usbPolicy").and_then(Value::as_str))
    {
        return match s.to_ascii_lowercase().as_str() {
            "hid_cdc" | "hid+cdc" => Ok(0),
            "cdc_only" | "cdc" => Ok(1),
            "host" | "h1" => Ok(2),
            "auto" => Ok(3),
            "keep" => Ok(0xFF),
            other => Err(format!("未知 USB 策略名称：{other}")),
        };
    }
    Ok(0xFF)
}

pub fn rgb_hex_to_hsv255(hex: &str) -> Result<(u8, u8, u8), String> {
    let clean = hex.trim().trim_start_matches('#');
    if clean.len() != 6 {
        return Err("HEX 颜色需为 6 位十六进制（如 #38BDF8）".to_string());
    }
    let r = u8::from_str_radix(&clean[0..2], 16).map_err(|_| "HEX 红色分量无效")? as f32 / 255.0;
    let g = u8::from_str_radix(&clean[2..4], 16).map_err(|_| "HEX 绿色分量无效")? as f32 / 255.0;
    let b = u8::from_str_radix(&clean[4..6], 16).map_err(|_| "HEX 蓝色分量无效")? as f32 / 255.0;
    let max = r.max(g).max(b);
    let min = r.min(g).min(b);
    let delta = max - min;

    let deg = if delta <= 1e-6 {
        0.0
    } else if (max - r).abs() <= 1e-6 {
        60.0 * (((g - b) / delta).rem_euclid(6.0))
    } else if (max - g).abs() <= 1e-6 {
        60.0 * (((b - r) / delta) + 2.0)
    } else {
        60.0 * (((r - g) / delta) + 4.0)
    };
    let s = if max <= 1e-6 { 0.0 } else { delta / max };
    let h_u8 = ((deg / 360.0) * 255.0).round().clamp(0.0, 255.0) as u8;
    let s_u8 = (s * 255.0).round().clamp(0.0, 255.0) as u8;
    let v_u8 = (max * 255.0).round().clamp(0.0, 255.0) as u8;
    Ok((h_u8, s_u8, v_u8))
}

fn build_save_lighting_input(
    query: &HashMap<String, String>,
    body: &Value,
    cur: Option<&lighting::KeyboardLightingState>,
) -> Result<SaveLightingInput, String> {
    let (mut h, mut s, mut v) = (
        cur.map(|c| c.hue).unwrap_or(140),
        cur.map(|c| c.saturation).unwrap_or(255),
        cur.map(|c| c.value).unwrap_or(180),
    );
    if let Some(hex) = query
        .get("hex")
        .map(String::as_str)
        .or_else(|| body.get("hex").and_then(Value::as_str))
    {
        (h, s, v) = rgb_hex_to_hsv255(hex)?;
    }
    if let Some(hv) = parse_i64_param(query, body, "hue") {
        h = hv.clamp(0, 255) as u8;
    }
    if let Some(sv) = parse_i64_param(query, body, "saturation") {
        s = sv.clamp(0, 255) as u8;
    }
    if let Some(vv) = parse_i64_param(query, body, "value") {
        v = vv.clamp(0, 255) as u8;
    }
    let mode = parse_i64_param(query, body, "mode")
        .map(|m| m.clamp(0, 14) as u8)
        .unwrap_or_else(|| cur.map(|c| c.mode).unwrap_or(0));
    let speed = parse_i64_param(query, body, "speed")
        .map(|sp| sp.clamp(1, 100) as u8)
        .unwrap_or_else(|| cur.map(|c| c.speed).unwrap_or(60));
    let low_voltage_protection = parse_bool_param(
        query,
        body,
        "lowVoltageProtection",
        cur.map(|c| c.low_voltage_protection).unwrap_or(true),
    );

    Ok(SaveLightingInput {
        mode,
        hue: h,
        saturation: s,
        value: v,
        speed,
        low_voltage_protection,
    })
}

fn api_catalog_json() -> Value {
    json!({
        "ok": true,
        "service": "LX-Keyboard-Desktop Local HTTP API",
        "version": env!("CARGO_PKG_VERSION"),
        "baseUrl": format!("http://{DEV_HTTP_API_ADDR}"),
        "docs": "docs/HTTP_API.md",
        "groups": {
            "system": [
                "GET  /api/v1/health",
                "GET  /api/v1/endpoints"
            ],
            "device": [
                "GET  /api/v1/device/targets",
                "GET  /api/v1/device/overview",
                "GET  /api/v1/device/battery",
                "POST /api/v1/device/mode",
                "GET  /api/v1/device/ble",
                "POST /api/v1/device/ble/action"
            ],
            "lightingAndMusic": [
                "GET  /api/v1/lighting",
                "POST /api/v1/lighting",
                "GET  /api/v1/music",
                "POST /api/v1/music/start",
                "POST /api/v1/music/stop"
            ],
            "keysAndPower": [
                "GET  /api/v1/keys",
                "POST /api/v1/keys",
                "GET  /api/v1/power",
                "POST /api/v1/power",
                "GET  /api/v1/battery-palette",
                "POST /api/v1/battery-palette"
            ],
            "smartKnob": [
                "GET  /api/v1/knob/state",
                "GET  /api/v1/knob/config",
                "POST /api/v1/knob/config",
                "POST /api/v1/knob/rotate",
                "POST /api/v1/knob/press",
                "POST /api/v1/knob/pulse",
                "POST /api/v1/knob/preset",
                "POST /api/v1/knob/haptic",
                "POST /api/v1/knob/strain"
            ],
            "magneticKeypad": [
                "GET  /api/v1/keypad/status",
                "POST /api/v1/keypad/connect",
                "POST /api/v1/keypad/disconnect",
                "GET  /api/v1/keypad/keymap",
                "POST /api/v1/keypad/keymap",
                "GET  /api/v1/keypad/macros",
                "POST /api/v1/keypad/macros",
                "POST /api/v1/keypad/macro/play",
                "POST /api/v1/keypad/led",
                "POST /api/v1/keypad/sim"
            ]
        }
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn blocks_all_http_api_requests_with_403_when_developer_mode_is_off() {
        let svc = DeveloperApiService::new_for_test(false);
        let (code1, body1) = svc.dispatch_request("GET", "/api/v1/health", b"");
        assert_eq!(code1, 403);
        assert_eq!(body1["ok"], false);
        assert_eq!(body1["code"], "DEVELOPER_MODE_REQUIRED");

        let (code2, _) = svc.dispatch_request("POST", "/snap_left", b"");
        assert_eq!(code2, 403);
        assert!(!svc.keypad.snapshot().connected);
    }

    #[test]
    fn serves_knob_and_keypad_endpoints_once_developer_mode_is_enabled() {
        let svc = DeveloperApiService::new_for_test(false);
        svc.enabled.store(true, Ordering::Release);
        let _ = svc.knob.execute_action(
            None,
            KnobActionInput::SetHostInject { enabled: false },
        );
        let _ = svc.knob.execute_action(None, KnobActionInput::ResetCounter);

        let (code_rot, body_rot) = svc.dispatch_request(
            "POST",
            "/api/v1/knob/rotate",
            br#"{"steps":3,"triggerAction":false}"#,
        );
        assert_eq!(code_rot, 200);
        assert_eq!(body_rot["ok"], true);
        assert_eq!(body_rot["data"]["stepCounter"], 3);

        let (code_strain, body_strain) = svc.dispatch_request(
            "POST",
            "/api/v1/knob/strain",
            br#"{"pressPct":50,"debounceMs":80,"saveNvs":true}"#,
        );
        assert_eq!(code_strain, 200);
        assert_eq!(body_strain["data"]["strainPressPct"], 50);
        assert_eq!(body_strain["data"]["strainDebounceMs"], 80);

        let (code_sim, body_sim) =
            svc.dispatch_request("POST", "/api/v1/keypad/sim?action=snap_right", b"");
        assert_eq!(code_sim, 200);
        assert_eq!(body_sim["data"]["connected"], true);

        let (h, s, v) = rgb_hex_to_hsv255("#FF0000").expect("red hex");
        assert_eq!((h, s, v), (0, 255, 255));
    }
}
