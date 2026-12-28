//! Smart Motorized FOC Knob (`ESP32-S3` + `SimpleFOC` + `AS5047`) Desktop Service.
//!
//! Coordinates:
//! 1. Hardware `LX v3` `0x4C..0x51` commands over USB CDC & BLE v3 GATT:
//!    - Remote physical FOC motor step rotation (`op=1`), degree rotation (`op=2`),
//!      haptic click/thump pulse (`op=3`), virtual press/back (`op=4`),
//!      preset & Custom Mode toggle (`op=5`), and live haptic profile preview (`op=6`).
//!    - 4-preset NVS persisted custom key/consumer/mouse/lighting configuration (`140` bytes).
//! 2. Host-side live simulation & optional Win32 `SendInput` shortcut/media/wheel injection
//!    when testing without physical hardware or before firmware upgrade, emitting
//!    `"lx://knob-event"` realtime updates to the desktop UI.

use std::fs;
use std::path::PathBuf;
use std::sync::{Arc, Mutex};
use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Emitter};

use crate::keypad_hub::{send_vk_events, win32_inject_hid_key};
use crate::protocol::{
    v3_status_message, V3_KNOB_ACTION, V3_KNOB_ACTION_REPLY, V3_KNOB_GET, V3_KNOB_REPLY,
    V3_KNOB_SET, V3_KNOB_TELEM_GET, V3_KNOB_TELEM_REPLY, V3_OK,
};
use crate::v3::{ConnectionTarget, ResolvedSession};

pub const KNOB_CFG_VERSION: u8 = 1;
pub const KNOB_PRESET_COUNT: usize = 4;
pub const KNOB_NAME_BYTES: usize = 12;
pub const KNOB_WIRE_BYTES: usize = 140;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum KnobActionKind {
    None,
    Key,
    Consumer,
    Mouse,
    Builtin,
}

impl KnobActionKind {
    fn from_u8(v: u8) -> Result<Self, String> {
        match v {
            0 => Ok(Self::None),
            1 => Ok(Self::Key),
            2 => Ok(Self::Consumer),
            3 => Ok(Self::Mouse),
            4 => Ok(Self::Builtin),
            other => Err(format!("未知旋钮动作类型编号：{other}")),
        }
    }
}

/// A single trigger binding (used for `cw`, `ccw`, `click`, `holdCw`, `holdCcw`).
#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobBinding {
    pub kind: KnobActionKind,
    /// `Key`: HID modifier mask (`0x01` Ctrl, `0x02` Shift, `0x04` Alt, `0x08` Win)
    /// `Consumer`: 16-bit HID Consumer Usage (`0x00E9` Vol+, `0x00EA` Vol-, `0x00CD` Play/Pause, etc.)
    /// `Mouse`: `0` = vertical wheel, `1` = horizontal pan, `2` = mouse button mask
    /// `Builtin`: `1` = val+, `2` = val-, `3` = hue+, `4` = hue-, `5` = next light mode, `6` = mute, `7` = next preset, `8` = power preview
    #[serde(default)]
    pub modifier: u8,
    #[serde(default)]
    pub keycode: u8,
    #[serde(default = "default_pulses")]
    pub pulses: u8,
    #[serde(default)]
    pub consumer_usage: u16,
    #[serde(default)]
    pub mouse_subkind: u8,
    #[serde(default)]
    pub mouse_amount: i8,
    #[serde(default)]
    pub builtin_op: u8,
    #[serde(default)]
    pub builtin_param: u8,
}

fn default_pulses() -> u8 {
    1
}

fn default_trigger_mode() -> String {
    "standard".to_string()
}

fn trigger_mode_to_u8(mode: &str) -> u8 {
    match mode {
        "wheel_click" => 1,
        "wheel_ccw_fire" => 2,
        _ => 0,
    }
}

fn trigger_mode_from_u8(v: u8) -> String {
    match v {
        1 => "wheel_click".to_string(),
        2 => "wheel_ccw_fire".to_string(),
        _ => "standard".to_string(),
    }
}

impl KnobBinding {
    pub fn none() -> Self {
        Self {
            kind: KnobActionKind::None,
            modifier: 0,
            keycode: 0,
            pulses: 1,
            consumer_usage: 0,
            mouse_subkind: 0,
            mouse_amount: 0,
            builtin_op: 0,
            builtin_param: 0,
        }
    }

    pub fn key(modifier: u8, keycode: u8) -> Self {
        Self {
            kind: KnobActionKind::Key,
            modifier,
            keycode,
            pulses: 1,
            ..Self::none()
        }
    }

    pub fn consumer(usage: u16) -> Self {
        Self {
            kind: KnobActionKind::Consumer,
            consumer_usage: usage,
            ..Self::none()
        }
    }

    pub fn mouse_wheel(pan: bool, amount: i8) -> Self {
        Self {
            kind: KnobActionKind::Mouse,
            mouse_subkind: if pan { 1 } else { 0 },
            mouse_amount: amount,
            ..Self::none()
        }
    }

    pub fn builtin(op: u8) -> Self {
        Self {
            kind: KnobActionKind::Builtin,
            builtin_op: op,
            ..Self::none()
        }
    }

    fn to_wire(&self) -> [u8; 4] {
        match self.kind {
            KnobActionKind::None => [0, 0, 0, 0],
            KnobActionKind::Key => [1, self.modifier, self.keycode, self.pulses.clamp(1, 4)],
            KnobActionKind::Consumer => {
                let le = self.consumer_usage.to_le_bytes();
                [2, le[0], le[1], 0]
            }
            KnobActionKind::Mouse => [
                3,
                self.mouse_subkind.min(2),
                self.mouse_amount as u8,
                0,
            ],
            KnobActionKind::Builtin => [4, self.builtin_op, self.builtin_param, 0],
        }
    }

    fn from_wire(w: &[u8]) -> Result<Self, String> {
        if w.len() < 4 {
            return Err("旋钮触发器字段不足 4 字节".to_string());
        }
        let kind = KnobActionKind::from_u8(w[0])?;
        Ok(match kind {
            KnobActionKind::None => Self::none(),
            KnobActionKind::Key => Self {
                kind,
                modifier: w[1],
                keycode: w[2],
                pulses: w[3].clamp(1, 4),
                ..Self::none()
            },
            KnobActionKind::Consumer => Self {
                kind,
                consumer_usage: u16::from_le_bytes([w[1], w[2]]),
                ..Self::none()
            },
            KnobActionKind::Mouse => Self {
                kind,
                mouse_subkind: w[1],
                mouse_amount: w[2] as i8,
                ..Self::none()
            },
            KnobActionKind::Builtin => Self {
                kind,
                builtin_op: w[1],
                builtin_param: w[2],
                ..Self::none()
            },
        })
    }
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobPreset {
    pub name: String,
    pub haptic_profile: u8,
    pub step_multiplier: u8,
    pub cw: KnobBinding,
    pub ccw: KnobBinding,
    pub click: KnobBinding,
    pub hold_cw: KnobBinding,
    pub hold_ccw: KnobBinding,
}

#[derive(Debug, Clone, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobConfig {
    pub custom_mode_enabled: bool,
    pub active_preset: u8,
    #[serde(default = "default_trigger_mode")]
    pub trigger_mode: String,
    pub presets: Vec<KnobPreset>,
}

impl Default for KnobConfig {
    fn default() -> Self {
        Self {
            custom_mode_enabled: false,
            active_preset: 0,
            trigger_mode: default_trigger_mode(),
            presets: vec![
                KnobPreset {
                    name: "MEDIA".to_string(),
                    haptic_profile: 0,
                    step_multiplier: 1,
                    cw: KnobBinding::consumer(0x00E9),       // Vol+
                    ccw: KnobBinding::consumer(0x00EA),      // Vol-
                    click: KnobBinding::consumer(0x00CD),    // Play/Pause
                    hold_cw: KnobBinding::consumer(0x00B5),  // Next Track
                    hold_ccw: KnobBinding::consumer(0x00B6), // Prev Track
                },
                KnobPreset {
                    name: "TIMELINE".to_string(),
                    haptic_profile: 4,
                    step_multiplier: 1,
                    cw: KnobBinding::key(0x00, 0x4F),       // Right Arrow
                    ccw: KnobBinding::key(0x00, 0x50),      // Left Arrow
                    click: KnobBinding::key(0x00, 0x2C),    // Space
                    hold_cw: KnobBinding::key(0x01, 0x2E),  // Ctrl + '='
                    hold_ccw: KnobBinding::key(0x01, 0x2D), // Ctrl + '-'
                },
                KnobPreset {
                    name: "BRUSH".to_string(),
                    haptic_profile: 8,
                    step_multiplier: 1,
                    cw: KnobBinding::key(0x00, 0x30),       // ']'
                    ccw: KnobBinding::key(0x00, 0x2F),      // '['
                    click: KnobBinding::key(0x01, 0x27),    // Ctrl + '0'
                    hold_cw: KnobBinding::key(0x01, 0x1C),  // Ctrl + 'Y'
                    hold_ccw: KnobBinding::key(0x01, 0x1D), // Ctrl + 'Z'
                },
                KnobPreset {
                    name: "SCROLL".to_string(),
                    haptic_profile: 0,
                    step_multiplier: 1,
                    cw: KnobBinding::mouse_wheel(false, -2), // Wheel Down
                    ccw: KnobBinding::mouse_wheel(false, 2), // Wheel Up
                    click: KnobBinding::builtin(7),          // Cycle Next Preset
                    hold_cw: KnobBinding::key(0x01, 0x2B),   // Ctrl + Tab
                    hold_ccw: KnobBinding::key(0x03, 0x2B),  // Ctrl + Shift + Tab
                },
            ],
        }
    }
}

pub fn encode_knob_wire(cfg: &KnobConfig) -> Result<[u8; KNOB_WIRE_BYTES], String> {
    if cfg.presets.len() != KNOB_PRESET_COUNT {
        return Err(format!(
            "旋钮预设数量必须为 {KNOB_PRESET_COUNT} 组（当前 {} 组）",
            cfg.presets.len()
        ));
    }
    if cfg.active_preset as usize >= KNOB_PRESET_COUNT {
        return Err("活动旋钮预设编号超出 0..3 范围".to_string());
    }
    let mut out = [0u8; KNOB_WIRE_BYTES];
    out[0] = KNOB_CFG_VERSION;
    out[1] = if cfg.custom_mode_enabled { 1 } else { 0 };
    out[2] = cfg.active_preset;
    out[3] = trigger_mode_to_u8(&cfg.trigger_mode);

    let mut off = 4;
    for pr in &cfg.presets {
        if pr.haptic_profile > 10 {
            return Err(format!("FOC 触觉阻尼编号超出 0..10：{}", pr.haptic_profile));
        }
        let mult = pr.step_multiplier.clamp(1, 8);
        out[off] = pr.haptic_profile;
        out[off + 1] = mult;
        off += 2;

        let mut name_buf = [0u8; KNOB_NAME_BYTES];
        let mut j = 0;
        for b in pr.name.trim().bytes() {
            if (0x20..=0x7E).contains(&b) && j < KNOB_NAME_BYTES {
                name_buf[j] = b;
                j += 1;
            }
        }
        if j == 0 {
            let fallback = b"CUSTOM";
            name_buf[..fallback.len()].copy_from_slice(fallback);
        }
        out[off..off + KNOB_NAME_BYTES].copy_from_slice(&name_buf);
        off += KNOB_NAME_BYTES;

        for trig in [&pr.cw, &pr.ccw, &pr.click, &pr.hold_cw, &pr.hold_ccw] {
            let w = trig.to_wire();
            out[off..off + 4].copy_from_slice(&w);
            off += 4;
        }
    }
    debug_assert_eq!(off, KNOB_WIRE_BYTES);
    Ok(out)
}

pub fn decode_knob_wire(bytes: &[u8]) -> Result<KnobConfig, String> {
    if bytes.len() != KNOB_WIRE_BYTES {
        return Err(format!(
            "KNOB_CFG 长度不匹配（期望 {KNOB_WIRE_BYTES} 字节，实际 {} 字节）",
            bytes.len()
        ));
    }
    if bytes[0] != KNOB_CFG_VERSION {
        return Err(format!("不支持的 KNOB_CFG 版本：{}", bytes[0]));
    }
    let custom_mode_enabled = (bytes[1] & 0x01) != 0;
    let active_preset = bytes[2] & 0x03;
    let trigger_mode = trigger_mode_from_u8(bytes[3]);
    let mut off = 4;
    let mut presets = Vec::with_capacity(KNOB_PRESET_COUNT);
    for idx in 0..KNOB_PRESET_COUNT {
        let haptic_profile = bytes[off].min(10);
        let step_multiplier = bytes[off + 1].clamp(1, 8);
        off += 2;

        let raw_name = &bytes[off..off + KNOB_NAME_BYTES];
        let nul_end = raw_name
            .iter()
            .position(|&b| b == 0)
            .unwrap_or(KNOB_NAME_BYTES);
        let parsed_name = String::from_utf8_lossy(&raw_name[..nul_end])
            .trim()
            .to_string();
        let name = if parsed_name.is_empty() {
            format!("PRESET{}", idx + 1)
        } else {
            parsed_name
        };
        off += KNOB_NAME_BYTES;

        let cw = KnobBinding::from_wire(&bytes[off..off + 4])?;
        let ccw = KnobBinding::from_wire(&bytes[off + 4..off + 8])?;
        let click = KnobBinding::from_wire(&bytes[off + 8..off + 12])?;
        let hold_cw = KnobBinding::from_wire(&bytes[off + 12..off + 16])?;
        let hold_ccw = KnobBinding::from_wire(&bytes[off + 16..off + 20])?;
        off += 20;

        presets.push(KnobPreset {
            name,
            haptic_profile,
            step_multiplier,
            cw,
            ccw,
            click,
            hold_cw,
            hold_ccw,
        });
    }

    Ok(KnobConfig {
        custom_mode_enabled,
        active_preset,
        trigger_mode,
        presets,
    })
}

pub fn haptic_profile_step_deg(profile_id: u8) -> f64 {
    match profile_id {
        0 => 10.0,
        1 | 5 | 6 => 2.0,
        2 | 3 => 3.6,
        4 => 3.0,
        7 | 8 => 8.2258,
        9 => 7.0,
        10 => 30.0,
        _ => 10.0,
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobNotifyCardState {
    pub icon_id: u8,
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub color: String,
    pub title: String,
    pub body: String,
    pub pulse_level: u8,
    pub duration_secs: u8,
    pub expires_at_ms: u64,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobStateSnapshot {
    pub config: KnobConfig,
    pub live_haptic_profile: u8,
    pub virtual_angle_deg: f64,
    pub step_counter: i64,
    pub knob_pressed: bool,
    pub knob_mode: u8,
    pub strain_press_pct: u8,
    pub strain_debounce_ms: u8,
    pub strain_live_load_pct: u8,
    pub strain_span_counts: u32,
    pub strain_supported: bool,
    pub mirror_screen_id: u8,
    pub mirror_focus_idx: u8,
    pub mirror_sub_value: u8,
    pub knob_batt_pct: Option<u8>,
    pub mirror_ui_flags: u8,
    pub pomo_rem_sec: u16,
    pub active_notify_card: Option<KnobNotifyCardState>,
    pub host_inject_on_rotate: bool,
    pub hardware_synced: bool,
    pub knob_uart_online: bool,
    pub wireless_rf: bool,
    pub battery_hold_mode: u8,
    pub last_action: String,
    pub updated_at_ms: u64,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KnobRealtimeEvent {
    pub kind: String,
    pub virtual_angle_deg: f64,
    pub step_counter: i64,
    pub delta_deg: f64,
    pub active_preset: u8,
    pub custom_mode_enabled: bool,
    pub live_haptic_profile: u8,
    pub summary: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase", rename_all_fields = "camelCase", tag = "kind")]
pub enum KnobActionInput {
    RotateSteps {
        steps: i8,
        #[serde(default = "default_true", alias = "trigger_action")]
        trigger_action: bool,
        #[serde(default, alias = "hold_down")]
        hold_down: bool,
    },
    RotateDegrees {
        degrees: i16,
        #[serde(default, alias = "trigger_action")]
        trigger_action: bool,
    },
    ServoAngle {
        #[serde(alias = "angle_deg")]
        angle_deg: f64,
        #[serde(default = "default_true", alias = "trigger_action")]
        trigger_action: bool,
        #[serde(default)]
        release: bool,
        #[serde(default, alias = "hold_down")]
        hold_down: bool,
    },
    HapticPulse {
        #[serde(default = "default_pulses")]
        strength: u8,
    },
    VirtualPress {
        #[serde(default, alias = "long_press")]
        long_press: bool,
    },
    SelectPreset {
        #[serde(default, alias = "preset_index")]
        preset_index: Option<u8>,
        #[serde(default, alias = "custom_mode")]
        custom_mode: Option<bool>,
    },
    SetHapticProfile {
        #[serde(alias = "profile_id")]
        profile_id: u8,
    },
    SetStrainTuning {
        #[serde(default, alias = "press_pct")]
        press_pct: Option<u8>,
        #[serde(default, alias = "debounce_ms")]
        debounce_ms: Option<u8>,
        #[serde(default, alias = "save_nvs")]
        save_nvs: bool,
        #[serde(default, alias = "tare_zero")]
        tare_zero: bool,
    },
    SetHostInject {
        enabled: bool,
    },
    SetBatteryHoldMode {
        #[serde(alias = "hold_mode")]
        hold_mode: u8,
    },
    MirrorNavigate {
        #[serde(alias = "screen_id")]
        screen_id: u8,
        #[serde(default, alias = "focus_idx")]
        focus_idx: Option<u8>,
        #[serde(default, alias = "sub_value")]
        sub_value: Option<u8>,
    },
    PomodoroControl {
        /// 0=stop/reset, 1=start, 2=pause, 3=set_minutes
        cmd: u8,
        #[serde(default)]
        minutes: Option<u8>,
    },
    DismissNotify,
    PushNotifyCard {
        #[serde(default, alias = "icon_id")]
        icon_id: u8,
        #[serde(default)]
        r: u8,
        #[serde(default)]
        g: u8,
        #[serde(default)]
        b: u8,
        #[serde(default = "default_pulses", alias = "pulse_level")]
        pulse_level: u8,
        #[serde(default = "default_notify_dur", alias = "duration_secs")]
        duration_secs: u8,
        title: String,
        #[serde(default)]
        body: String,
    },
    ResetCounter,
}

fn default_notify_dur() -> u8 {
    6
}

fn default_true() -> bool {
    true
}

struct KnobInner {
    config: KnobConfig,
    live_haptic_override: Option<u8>,
    virtual_angle_deg: f64,
    step_counter: i64,
    knob_pressed: bool,
    knob_mode: u8,
    strain_press_pct: u8,
    strain_debounce_ms: u8,
    strain_live_load_pct: u8,
    strain_span_counts: u32,
    strain_supported: bool,
    mirror_screen_id: u8,
    mirror_focus_idx: u8,
    mirror_sub_value: u8,
    knob_batt_pct: Option<u8>,
    mirror_ui_flags: u8,
    pomo_rem_sec: u16,
    active_notify_card: Option<KnobNotifyCardState>,
    servo_residue_deg: f64,
    last_remote_cmd_ms: u64,
    host_inject_on_rotate: bool,
    hardware_synced: bool,
    knob_uart_online: bool,
    wireless_rf: bool,
    battery_hold_mode: u8,
    last_action: String,
    updated_at_ms: u64,
}

pub struct KnobService {
    inner: Mutex<KnobInner>,
    app_slot: Mutex<Option<AppHandle>>,
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn local_knob_config_path() -> PathBuf {
    let base = std::env::var("LOCALAPPDATA")
        .map(PathBuf::from)
        .unwrap_or_else(|_| std::env::temp_dir())
        .join("LXKeyboardDesktop");
    let _ = fs::create_dir_all(&base);
    base.join("knob_config.json")
}

fn load_saved_local_config() -> KnobConfig {
    let path = local_knob_config_path();
    if let Ok(raw) = fs::read_to_string(&path) {
        if let Ok(parsed) = serde_json::from_str::<KnobConfig>(&raw) {
            if parsed.presets.len() == KNOB_PRESET_COUNT
                && (parsed.active_preset as usize) < KNOB_PRESET_COUNT
            {
                return parsed;
            }
        }
    }
    KnobConfig::default()
}

fn persist_local_config(cfg: &KnobConfig) {
    let path = local_knob_config_path();
    if let Ok(json_str) = serde_json::to_string_pretty(cfg) {
        let _ = fs::write(path, json_str);
    }
}

#[cfg(windows)]
fn win32_inject_mouse(subkind: u8, amount: i8) {
    use windows::Win32::UI::Input::KeyboardAndMouse::{
        SendInput, INPUT, INPUT_0, INPUT_MOUSE, MOUSEEVENTF_HWHEEL, MOUSEEVENTF_LEFTDOWN,
        MOUSEEVENTF_LEFTUP, MOUSEEVENTF_MIDDLEDOWN, MOUSEEVENTF_MIDDLEUP, MOUSEEVENTF_RIGHTDOWN,
        MOUSEEVENTF_RIGHTUP, MOUSEEVENTF_WHEEL, MOUSEINPUT, MOUSE_EVENT_FLAGS,
    };
    let mut events: Vec<INPUT> = Vec::with_capacity(2);
    let make_mouse = |flags: MOUSE_EVENT_FLAGS, data: u32| INPUT {
        r#type: INPUT_MOUSE,
        Anonymous: INPUT_0 {
            mi: MOUSEINPUT {
                dx: 0,
                dy: 0,
                mouseData: data,
                dwFlags: flags,
                time: 0,
                dwExtraInfo: 0,
            },
        },
    };
    if subkind == 0 && amount != 0 {
        events.push(make_mouse(MOUSEEVENTF_WHEEL, (amount as i32 * 120) as u32));
    } else if subkind == 1 && amount != 0 {
        events.push(make_mouse(MOUSEEVENTF_HWHEEL, (amount as i32 * 120) as u32));
    } else if subkind == 2 {
        let mask = amount as u8;
        if (mask & 0x02) != 0 {
            events.push(make_mouse(MOUSEEVENTF_RIGHTDOWN, 0));
            events.push(make_mouse(MOUSEEVENTF_RIGHTUP, 0));
        } else if (mask & 0x04) != 0 {
            events.push(make_mouse(MOUSEEVENTF_MIDDLEDOWN, 0));
            events.push(make_mouse(MOUSEEVENTF_MIDDLEUP, 0));
        } else {
            events.push(make_mouse(MOUSEEVENTF_LEFTDOWN, 0));
            events.push(make_mouse(MOUSEEVENTF_LEFTUP, 0));
        }
    }
    if !events.is_empty() {
        unsafe {
            let _ = SendInput(&events, std::mem::size_of::<INPUT>() as i32);
        }
    }
}

#[cfg(not(windows))]
fn win32_inject_mouse(_subkind: u8, _amount: i8) {}

/// Adjust Windows system master volume by exact `delta_pct` (e.g. `+1` = `+1%`, `-1` = `-1%`)
/// via CoreAudio `IAudioEndpointVolume`, eliminating coarse 2%~6% `VK_VOLUME_UP` jumps!
#[cfg(windows)]
fn win32_adjust_master_volume_exact_pct(delta_pct: i32) -> bool {
    use windows::Win32::Media::Audio::Endpoints::IAudioEndpointVolume;
    use windows::Win32::Media::Audio::{eConsole, eRender, IMMDeviceEnumerator, MMDeviceEnumerator};
    use windows::Win32::System::Com::{
        CoCreateInstance, CoInitializeEx, CoUninitialize, CLSCTX_ALL, COINIT_MULTITHREADED,
    };
    unsafe {
        let hr = CoInitializeEx(None, COINIT_MULTITHREADED);
        let should_uninit = hr.is_ok();
        let res: Result<(), windows::core::Error> = (|| {
            let enumerator: IMMDeviceEnumerator =
                CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)?;
            let device = enumerator.GetDefaultAudioEndpoint(eRender, eConsole)?;
            let ep_vol: IAudioEndpointVolume = device.Activate(CLSCTX_ALL, None)?;
            let cur = ep_vol.GetMasterVolumeLevelScalar()?;
            let next = (cur + (delta_pct as f32) * 0.01).clamp(0.0, 1.0);
            ep_vol.SetMasterVolumeLevelScalar(next, std::ptr::null())?;
            Ok(())
        })();
        if should_uninit {
            CoUninitialize();
        }
        res.is_ok()
    }
}

#[cfg(not(windows))]
fn win32_adjust_master_volume_exact_pct(_delta_pct: i32) -> bool {
    false
}

fn win32_inject_consumer_usage(usage: u16, steps: usize) {
    if usage == 0x00E9 {
        if win32_adjust_master_volume_exact_pct(steps as i32) {
            return;
        }
    } else if usage == 0x00EA {
        if win32_adjust_master_volume_exact_pct(-(steps as i32)) {
            return;
        }
    }
    let vk = match usage {
        0x00E9 => 0xAF, // Volume Up
        0x00EA => 0xAE, // Volume Down
        0x00E2 => 0xAD, // Mute
        0x00CD => 0xB3, // Play / Pause
        0x00B5 => 0xB0, // Next Track
        0x00B6 => 0xB1, // Prev Track
        0x00B7 => 0xB2, // Stop
        0x0192 => 0xB7, // Calculator (Launch App 2)
        0x0224 => 0xA6, // Browser Back
        0x0225 => 0xA7, // Browser Forward
        _ => return,
    };
    for _ in 0..steps.clamp(1, 12) {
        send_vk_events(&[(vk, false), (vk, true)]);
    }
}

fn execute_host_binding(b: &KnobBinding, count: usize) -> Option<u8> {
    let clamped_count = count.clamp(1, 12);
    if b.kind == KnobActionKind::Consumer {
        win32_inject_consumer_usage(b.consumer_usage, clamped_count);
        return None;
    }
    let mut cycle_preset = None;
    for _ in 0..clamped_count {
        match b.kind {
            KnobActionKind::None | KnobActionKind::Consumer => {}
            KnobActionKind::Key => {
                if b.modifier != 0 || b.keycode != 0 {
                    for _ in 0..b.pulses.clamp(1, 4) {
                        win32_inject_hid_key(b.modifier, b.keycode);
                    }
                }
            }
            KnobActionKind::Mouse => {
                win32_inject_mouse(b.mouse_subkind, b.mouse_amount);
            }
            KnobActionKind::Builtin => {
                if b.builtin_op == 7 {
                    cycle_preset = Some(1);
                } else if b.builtin_op == 6 {
                    win32_inject_consumer_usage(0x00E2, 1);
                }
            }
        }
    }
    cycle_preset
}

impl KnobService {
    pub fn new() -> Self {
        let cfg = load_saved_local_config();
        Self {
            inner: Mutex::new(KnobInner {
                config: cfg,
                live_haptic_override: None,
                virtual_angle_deg: 0.0,
                step_counter: 0,
                knob_pressed: false,
                knob_mode: 0,
                strain_press_pct: 65,
                strain_debounce_ms: 90,
                strain_live_load_pct: 0,
                strain_span_counts: 0,
                strain_supported: false,
                mirror_screen_id: 0,
                mirror_focus_idx: 0,
                mirror_sub_value: 0,
                knob_batt_pct: None,
                mirror_ui_flags: 0,
                pomo_rem_sec: 25 * 60,
                active_notify_card: None,
                servo_residue_deg: 0.0,
                last_remote_cmd_ms: 0,
                host_inject_on_rotate: true,
                hardware_synced: false,
                knob_uart_online: false,
                wireless_rf: false,
                battery_hold_mode: 3,
                last_action: "就绪".to_string(),
                updated_at_ms: now_ms(),
            }),
            app_slot: Mutex::new(None),
        }
    }

    pub fn bind_app_handle(&self, app: AppHandle) {
        if let Ok(mut g) = self.app_slot.lock() {
            *g = Some(app);
        }
    }

    fn emit_event(&self, evt: KnobRealtimeEvent) {
        if let Ok(g) = self.app_slot.lock() {
            if let Some(app) = g.as_ref() {
                let _ = app.emit("lx://knob-event", evt);
            }
        }
    }

    pub fn snapshot(&self) -> KnobStateSnapshot {
        let g = self.inner.lock().unwrap();
        let active_idx = (g.config.active_preset as usize).min(KNOB_PRESET_COUNT - 1);
        let live_hp = g
            .live_haptic_override
            .unwrap_or_else(|| g.config.presets[active_idx].haptic_profile);
        KnobStateSnapshot {
            config: g.config.clone(),
            live_haptic_profile: live_hp,
            virtual_angle_deg: g.virtual_angle_deg,
            step_counter: g.step_counter,
            knob_pressed: g.knob_pressed,
            knob_mode: g.knob_mode,
            strain_press_pct: g.strain_press_pct,
            strain_debounce_ms: g.strain_debounce_ms,
            strain_live_load_pct: g.strain_live_load_pct,
            strain_span_counts: g.strain_span_counts,
            strain_supported: g.strain_supported,
            mirror_screen_id: g.mirror_screen_id,
            mirror_focus_idx: g.mirror_focus_idx,
            mirror_sub_value: g.mirror_sub_value,
            knob_batt_pct: g.knob_batt_pct,
            mirror_ui_flags: g.mirror_ui_flags,
            pomo_rem_sec: g.pomo_rem_sec,
            active_notify_card: g
                .active_notify_card
                .as_ref()
                .filter(|c| c.expires_at_ms > now_ms())
                .cloned(),
            host_inject_on_rotate: g.host_inject_on_rotate,
            hardware_synced: g.hardware_synced,
            knob_uart_online: g.knob_uart_online,
            wireless_rf: g.wireless_rf,
            battery_hold_mode: g.battery_hold_mode,
            last_action: g.last_action.clone(),
            updated_at_ms: g.updated_at_ms,
        }
    }

    /// Reads 4-preset knob configuration from a connected `CAP_KNOB_CTRL` keyboard if available,
    /// falling back gracefully to local persisted config when offline or on legacy firmware.
    pub fn read_config(
        &self,
        target: Option<ConnectionTarget>,
    ) -> Result<KnobStateSnapshot, String> {
        let hw_cfg = ResolvedSession::open(target.as_ref())
            .ok()
            .and_then(|mut sess| {
                sess.exchange_v3(V3_KNOB_GET, &[], V3_KNOB_REPLY, Duration::from_millis(900))
                    .ok()
            })
            .and_then(|pkt| {
                if pkt.payload.len() == 1 + KNOB_WIRE_BYTES && pkt.payload[0] == V3_OK {
                    decode_knob_wire(&pkt.payload[1..]).ok()
                } else {
                    None
                }
            });

        {
            let mut g = self.inner.lock().unwrap();
            if let Some(cfg) = hw_cfg {
                persist_local_config(&cfg);
                g.config = cfg;
                g.hardware_synced = true;
                g.knob_uart_online = true;
                g.live_haptic_override = None;
                g.updated_at_ms = now_ms();
            } else {
                g.hardware_synced = false;
            }
        }
        Ok(self.snapshot())
    }

    pub fn save_config(
        &self,
        target: Option<ConnectionTarget>,
        mut config: KnobConfig,
    ) -> Result<KnobStateSnapshot, String> {
        if config.presets.len() != KNOB_PRESET_COUNT {
            return Err(format!("需要完整的 {KNOB_PRESET_COUNT} 组旋钮预设"));
        }
        config.active_preset = config.active_preset.min((KNOB_PRESET_COUNT - 1) as u8);
        let wire = encode_knob_wire(&config)?;

        let mut hw_saved = false;
        if let Ok(mut sess) = ResolvedSession::open(target.as_ref()) {
            if let Ok(pkt) = sess.exchange_v3(
                V3_KNOB_SET,
                &wire,
                V3_KNOB_REPLY,
                Duration::from_millis(1200),
            ) {
                if !pkt.payload.is_empty() {
                    let code = pkt.payload[0];
                    if code == V3_OK && pkt.payload.len() == 1 + KNOB_WIRE_BYTES {
                        config = decode_knob_wire(&pkt.payload[1..])?;
                        hw_saved = true;
                    } else if code != 3 {
                        /* Report real NVS/arg error, ignore UNSUPPORTED on legacy firmware */
                        return Err(format!("键盘保存旋钮预设失败：{}", v3_status_message(code)));
                    }
                }
            }
        }

        persist_local_config(&config);
        let evt = {
            let mut g = self.inner.lock().unwrap();
            g.config = config;
            g.hardware_synced = hw_saved;
            g.live_haptic_override = None;
            g.last_action = if hw_saved {
                "旋钮预设已写入键盘 NVS 并同步至旋钮".to_string()
            } else {
                "旋钮预设已保存在上位机本地（连接新版固件后可一键写入 NVS）".to_string()
            };
            g.updated_at_ms = now_ms();
            let active_idx = g.config.active_preset as usize;
            KnobRealtimeEvent {
                kind: "config".to_string(),
                virtual_angle_deg: g.virtual_angle_deg,
                step_counter: g.step_counter,
                delta_deg: 0.0,
                active_preset: g.config.active_preset,
                custom_mode_enabled: g.config.custom_mode_enabled,
                live_haptic_profile: g.config.presets[active_idx].haptic_profile,
                summary: g.last_action.clone(),
            }
        };
        self.emit_event(evt);
        Ok(self.snapshot())
    }

    pub fn execute_action(
        &self,
        target: Option<ConnectionTarget>,
        input: KnobActionInput,
    ) -> Result<KnobStateSnapshot, String> {
        let mut hw_payload: Option<Vec<u8>> = None;
        let mut delta_deg_visual = 0.0f64;
        let mut host_binding_to_run: Option<(KnobBinding, usize)> = None;
        let mut event_kind = "action";
        let summary: String;

        {
            let mut g = self.inner.lock().unwrap();
            let active_idx = (g.config.active_preset as usize).min(KNOB_PRESET_COUNT - 1);
            let live_hp = g
                .live_haptic_override
                .unwrap_or_else(|| g.config.presets[active_idx].haptic_profile);
            let step_deg = haptic_profile_step_deg(live_hp);

            match input {
                KnobActionInput::RotateSteps {
                    steps,
                    trigger_action,
                    hold_down,
                } => {
                    if steps == 0 || !(-32..=32).contains(&steps) {
                        return Err("单次旋转步数需在 -32..32 之间且不为 0".to_string());
                    }
                    event_kind = "rotate";
                    delta_deg_visual = (steps as f64) * step_deg;
                    g.virtual_angle_deg += delta_deg_visual;
                    g.step_counter += steps as i64;
                    g.servo_residue_deg = 0.0;
                    g.last_remote_cmd_ms = now_ms();
                    hw_payload = Some(vec![
                        1,
                        steps as u8,
                        if trigger_action { 1 } else { 0 },
                        0,
                    ]);
                    if trigger_action && g.host_inject_on_rotate {
                        let pr = &g.config.presets[active_idx];
                        let primary = if steps > 0 {
                            if hold_down && pr.hold_cw.kind != KnobActionKind::None {
                                pr.hold_cw.clone()
                            } else {
                                pr.cw.clone()
                            }
                        } else if hold_down && pr.hold_ccw.kind != KnobActionKind::None {
                            pr.hold_ccw.clone()
                        } else {
                            pr.ccw.clone()
                        };
                        let mult = pr.step_multiplier.clamp(1, 8) as usize;
                        host_binding_to_run =
                            Some((primary, (steps.unsigned_abs() as usize) * mult));
                    }
                    summary = format!(
                        "{}旋转 {} 格（{:+.1}°）",
                        if steps > 0 { "顺时针 " } else { "逆时针 " },
                        steps.unsigned_abs(),
                        delta_deg_visual
                    );
                }
                KnobActionInput::RotateDegrees {
                    degrees,
                    trigger_action,
                } => {
                    if degrees == 0 || !(-720..=720).contains(&degrees) {
                        return Err("旋转角度需在 -720°..720° 之间且不为 0".to_string());
                    }
                    event_kind = "rotate";
                    delta_deg_visual = degrees as f64;
                    g.virtual_angle_deg += delta_deg_visual;
                    let approx_steps = ((degrees as f64) / step_deg).round() as i64;
                    g.step_counter += approx_steps;
                    g.servo_residue_deg = 0.0;
                    g.last_remote_cmd_ms = now_ms();
                    let le = degrees.to_le_bytes();
                    hw_payload = Some(vec![
                        2,
                        le[0],
                        le[1],
                        if trigger_action { 1 } else { 0 },
                    ]);
                    summary = format!(
                        "FOC 角度伺服{} {:+}°",
                        if degrees > 0 { "顺时针" } else { "逆时针" },
                        degrees
                    );
                }
                KnobActionInput::ServoAngle {
                    angle_deg,
                    trigger_action,
                    release,
                    hold_down,
                } => {
                    if !angle_deg.is_finite() {
                        return Err("目标角度数值无效".to_string());
                    }
                    event_kind = "rotate";
                    let norm = angle_deg.rem_euclid(360.0);
                    let cur_norm = g.virtual_angle_deg.rem_euclid(360.0);
                    let mut delta = norm - cur_norm;
                    if delta > 180.0 {
                        delta -= 360.0;
                    } else if delta < -180.0 {
                        delta += 360.0;
                    }
                    delta_deg_visual = delta;
                    g.virtual_angle_deg += delta;
                    g.last_remote_cmd_ms = now_ms();
                    g.servo_residue_deg += delta;

                    let whole_steps = (g.servo_residue_deg / step_deg).trunc() as i32;
                    if whole_steps != 0 {
                        g.servo_residue_deg -= (whole_steps as f64) * step_deg;
                        g.step_counter += whole_steps as i64;
                        if trigger_action && g.host_inject_on_rotate {
                            let pr = &g.config.presets[active_idx];
                            let primary = if whole_steps > 0 {
                                if hold_down && pr.hold_cw.kind != KnobActionKind::None {
                                    pr.hold_cw.clone()
                                } else {
                                    pr.cw.clone()
                                }
                            } else if hold_down && pr.hold_ccw.kind != KnobActionKind::None {
                                pr.hold_ccw.clone()
                            } else {
                                pr.ccw.clone()
                            };
                            let mult = pr.step_multiplier.clamp(1, 8) as usize;
                            host_binding_to_run =
                                Some((primary, (whole_steps.unsigned_abs() as usize) * mult));
                        }
                    }
                    if release {
                        g.servo_residue_deg = 0.0;
                    }

                    let decideg = ((norm * 10.0).round() as u16) % 3600;
                    let le = decideg.to_le_bytes();
                    let flags = (if trigger_action { 0x01 } else { 0 })
                        | (if release { 0x02 } else { 0 });
                    hw_payload = Some(vec![8, le[0], le[1], flags]);
                    summary = format!(
                        "FOC 1:1 实时跟随 → {:.1}°{}",
                        norm,
                        if release { "（已锁定落点）" } else { "" }
                    );
                }
                KnobActionInput::HapticPulse { strength } => {
                    let s = strength.clamp(1, 3);
                    event_kind = "pulse";
                    hw_payload = Some(vec![3, s, 0, 0]);
                    summary = format!(
                        "触发电机触觉脉冲（强度 {}）",
                        match s {
                            1 => "短促咔哒",
                            2 => "轻柔确认",
                            _ => "强力震动",
                        }
                    );
                }
                KnobActionInput::VirtualPress { long_press } => {
                    event_kind = "press";
                    hw_payload = Some(vec![4, if long_press { 2 } else { 1 }, 0, 0]);
                    if !long_press && g.host_inject_on_rotate {
                        host_binding_to_run =
                            Some((g.config.presets[active_idx].click.clone(), 1));
                    }
                    summary = if long_press {
                        "触发旋钮长按（返回主菜单）".to_string()
                    } else {
                        "触发旋钮短按确认".to_string()
                    };
                }
                KnobActionInput::SelectPreset {
                    preset_index,
                    custom_mode,
                } => {
                    event_kind = "preset";
                    if let Some(idx) = preset_index {
                        if (idx as usize) >= KNOB_PRESET_COUNT {
                            return Err("预设编号需在 0..3 之间".to_string());
                        }
                        g.config.active_preset = idx;
                    }
                    if let Some(cm) = custom_mode {
                        g.config.custom_mode_enabled = cm;
                    }
                    g.live_haptic_override = None;
                    persist_local_config(&g.config);
                    hw_payload = Some(vec![
                        5,
                        preset_index.unwrap_or(0xFF),
                        match custom_mode {
                            Some(true) => 1,
                            Some(false) => 0,
                            None => 0xFF,
                        },
                        0,
                    ]);
                    let cur = g.config.active_preset as usize;
                    summary = format!(
                        "已切换至预设 #{}「{}」（{}）",
                        cur + 1,
                        g.config.presets[cur].name,
                        if g.config.custom_mode_enabled {
                            "自定义快捷键模式"
                        } else {
                            "旋钮原厂菜单模式"
                        }
                    );
                }
                KnobActionInput::SetHapticProfile { profile_id } => {
                    if profile_id > 10 {
                        return Err("FOC 触觉阻尼编号需在 0..10 之间".to_string());
                    }
                    event_kind = "haptic";
                    g.live_haptic_override = Some(profile_id);
                    hw_payload = Some(vec![6, profile_id, 0, 0]);
                    summary = format!("已实时切换 FOC 电机阻尼手感 Profile #{profile_id}");
                }
                KnobActionInput::SetStrainTuning {
                    press_pct,
                    debounce_ms,
                    save_nvs,
                    tare_zero,
                } => {
                    if let Some(p) = press_pct {
                        if !(15..=160).contains(&p) {
                            return Err("应变片按压触发阈值需在 15%..160% 之间".to_string());
                        }
                    }
                    if let Some(d) = debounce_ms {
                        if !(40..=240).contains(&d) {
                            return Err("应变片按压防抖时长需在 40..240 ms 之间".to_string());
                        }
                    }
                    if press_pct.is_none() && debounce_ms.is_none() && !save_nvs && !tare_zero {
                        return Err("请至少提供应变片按压阈值、防抖时长或去皮归零指令".to_string());
                    }
                    event_kind = "strain";
                    if let Some(p) = press_pct {
                        g.strain_press_pct = p;
                    }
                    if let Some(d) = debounce_ms {
                        g.strain_debounce_ms = d;
                    }
                    if tare_zero {
                        g.strain_live_load_pct = 0;
                    }
                    let flags = (if save_nvs { 0x01 } else { 0 }) | (if tare_zero { 0x02 } else { 0 });
                    hw_payload = Some(vec![
                        7,
                        press_pct.unwrap_or(0),
                        debounce_ms.unwrap_or(0),
                        flags,
                    ]);
                    summary = if tare_zero && press_pct.is_none() && debounce_ms.is_none() {
                        format!(
                            "已执行应变片空载去皮归零{}",
                            if save_nvs { "（已写入旋钮 NVS）" } else { "" }
                        )
                    } else {
                        format!(
                            "应变片按压阈值 {}% · 防抖 {}ms{}",
                            g.strain_press_pct,
                            g.strain_debounce_ms,
                            if save_nvs {
                                "（已写入旋钮 NVS）"
                            } else {
                                "（实时预览）"
                            }
                        )
                    };
                }
                KnobActionInput::SetHostInject { enabled } => {
                    g.host_inject_on_rotate = enabled;
                    summary = if enabled {
                        "已开启上位机旋转同步执行电脑快捷键".to_string()
                    } else {
                        "已关闭上位机旋转同步执行电脑快捷键（仅驱动电机/预览）".to_string()
                    };
                }
                KnobActionInput::SetBatteryHoldMode { hold_mode } => {
                    if hold_mode > 3 {
                        return Err("离座电池保持模式编号需在 0..3 之间".to_string());
                    }
                    event_kind = "power";
                    g.battery_hold_mode = hold_mode;
                    hw_payload = Some(vec![9, hold_mode, 0, 0]);
                    let label = match hold_mode {
                        0 => "仅蓝牙拨盘保持",
                        1 => "常开 10 分钟",
                        2 => "随键盘立即关机",
                        _ => "拨盘 + 离座无线自定义键",
                    };
                    summary = format!("已设置旋钮离座电池保持策略：{label}");
                }
                KnobActionInput::MirrorNavigate {
                    screen_id,
                    focus_idx,
                    sub_value,
                } => {
                    if screen_id > 14 {
                        return Err("旋钮圆屏页面编号需在 0..14 之间".to_string());
                    }
                    event_kind = "mirror";
                    g.mirror_screen_id = screen_id;
                    if let Some(fi) = focus_idx {
                        g.mirror_focus_idx = fi;
                    }
                    if let Some(sv) = sub_value {
                        g.mirror_sub_value = sv;
                    }
                    g.config.custom_mode_enabled = screen_id == 13;
                    hw_payload = Some(vec![
                        10,
                        screen_id,
                        focus_idx.unwrap_or(0xFF),
                        sub_value.unwrap_or(0xFF),
                    ]);
                    summary = format!("虚拟圆屏导航 → 屏幕 #{screen_id}");
                }
                KnobActionInput::PomodoroControl { cmd, minutes } => {
                    if cmd > 3 {
                        return Err("番茄钟指令编号需在 0..3 之间".to_string());
                    }
                    let mins = minutes.unwrap_or(25).clamp(1, 60);
                    event_kind = "pomodoro";
                    g.mirror_screen_id = 11;
                    g.mirror_focus_idx = mins;
                    match cmd {
                        0 => {
                            g.mirror_sub_value = 0;
                            g.pomo_rem_sec = (mins as u16) * 60;
                            g.mirror_ui_flags &= !(1 << 2);
                        }
                        1 => {
                            let was_paused = g.mirror_sub_value == 2;
                            g.mirror_sub_value = 1;
                            if minutes.is_some() || !was_paused || g.pomo_rem_sec == 0 {
                                g.pomo_rem_sec = (mins as u16) * 60;
                            }
                            g.mirror_ui_flags |= 1 << 2;
                        }
                        2 => {
                            g.mirror_sub_value = 2;
                            g.mirror_ui_flags &= !(1 << 2);
                        }
                        _ => {
                            g.mirror_sub_value = 0;
                            g.pomo_rem_sec = (mins as u16) * 60;
                            g.mirror_ui_flags &= !(1 << 2);
                        }
                    }
                    hw_payload = Some(vec![11, cmd, minutes.unwrap_or(0), 0]);
                    summary = format!("旋钮番茄钟指令 cmd={cmd} ({mins} 分钟)");
                }
                KnobActionInput::DismissNotify => {
                    event_kind = "notify";
                    g.active_notify_card = None;
                    g.mirror_ui_flags &= !(1 << 1);
                    hw_payload = Some(vec![12, 0, 0, 0]);
                    summary = "已消除旋钮圆屏通知卡片".to_string();
                }
                KnobActionInput::PushNotifyCard {
                    icon_id,
                    r,
                    g: gc,
                    b,
                    pulse_level,
                    duration_secs,
                    title,
                    body,
                } => {
                    event_kind = "notify";
                    let dur = duration_secs.clamp(2, 30);
                    let pulse = pulse_level.min(3);
                    let title_bytes: Vec<u8> = title.trim().bytes().take(24).collect();
                    let body_bytes: Vec<u8> = body.trim().bytes().take(32).collect();
                    let mut p = Vec::with_capacity(8 + title_bytes.len() + body_bytes.len());
                    p.push(13);
                    p.push(icon_id & 0x07);
                    p.push(r);
                    p.push(gc);
                    p.push(b);
                    p.push(pulse);
                    p.push(dur);
                    p.push(title_bytes.len() as u8);
                    p.extend_from_slice(&title_bytes);
                    p.extend_from_slice(&body_bytes);
                    hw_payload = Some(p);
                    g.mirror_ui_flags |= 1 << 1;
                    g.active_notify_card = Some(KnobNotifyCardState {
                        icon_id: icon_id & 0x07,
                        r,
                        g: gc,
                        b,
                        color: format!("#{:02X}{:02X}{:02X}", r, gc, b),
                        title: if title.trim().is_empty() {
                            "LX Notice".to_string()
                        } else {
                            title.trim().to_string()
                        },
                        body: body.trim().to_string(),
                        pulse_level: pulse,
                        duration_secs: dur,
                        expires_at_ms: now_ms() + (dur as u64) * 1000,
                    });
                    summary = format!("已推送旋钮通知卡「{}」", title.trim());
                }
                KnobActionInput::ResetCounter => {
                    event_kind = "reset";
                    g.virtual_angle_deg = 0.0;
                    g.step_counter = 0;
                    summary = "旋钮角度与步进计数已归零".to_string();
                }
            }
            g.last_action = summary.clone();
            g.updated_at_ms = now_ms();
        }

        // Send physical motor / preset command to connected LX v3 keyboard if present
        let mut handled_by_hw = false;
        if let Some(payload) = hw_payload {
            if let Ok(mut sess) = ResolvedSession::open(target.as_ref()) {
                if let Ok(pkt) = sess.exchange_v3(
                    V3_KNOB_ACTION,
                    &payload,
                    V3_KNOB_ACTION_REPLY,
                    Duration::from_millis(800),
                ) {
                    if pkt.payload.len() >= 6 && pkt.payload[0] == V3_OK {
                        handled_by_hw = true;
                        let mut g = self.inner.lock().unwrap();
                        g.hardware_synced = true;
                        g.config.active_preset = pkt.payload[2] & 0x03;
                        g.config.custom_mode_enabled = pkt.payload[3] != 0;
                        g.knob_uart_online = pkt.payload[5] != 0;
                    }
                }
            }
        }

        // When no new-firmware keyboard executed the HID action (or when in host simulation),
        // inject the shortcut/media/wheel directly on Windows so users can test immediately!
        if !handled_by_hw {
            if let Some((binding, count)) = host_binding_to_run {
                if execute_host_binding(&binding, count).is_some() {
                    let mut g = self.inner.lock().unwrap();
                    g.config.active_preset =
                        (g.config.active_preset + 1) % (KNOB_PRESET_COUNT as u8);
                    persist_local_config(&g.config);
                }
            }
        }

        let snap = self.snapshot();
        self.emit_event(KnobRealtimeEvent {
            kind: event_kind.to_string(),
            virtual_angle_deg: snap.virtual_angle_deg,
            step_counter: snap.step_counter,
            delta_deg: delta_deg_visual,
            active_preset: snap.config.active_preset,
            custom_mode_enabled: snap.config.custom_mode_enabled,
            live_haptic_profile: snap.live_haptic_profile,
            summary,
        });
        Ok(snap)
    }

    /// Polls live 0.1° AS5047 magnetic encoder shaft angle & position from a connected
    /// `CAP_KNOB_CTRL` keyboard (`LX v3` `0x52 -> 0x53`), emitting `"lx://knob-event"` when moved.
    pub fn poll_telemetry(
        &self,
        target: Option<ConnectionTarget>,
    ) -> Result<KnobStateSnapshot, String> {
        let mut sess = ResolvedSession::open(target.as_ref())?;
        let pkt = sess.exchange_v3(
            V3_KNOB_TELEM_GET,
            &[],
            V3_KNOB_TELEM_REPLY,
            Duration::from_millis(320),
        )?;
        if pkt.payload.len() < 10 || pkt.payload[0] != V3_OK {
            return Err("旋钮实时遥测帧不完整或当前固件不支持 0x52".to_string());
        }
        let online = pkt.payload[1] != 0;
        let wireless_rf = (pkt.payload[1] & 0x02) != 0;
        let mode = pkt.payload[2];
        let pressed = pkt.payload[3] != 0;
        let preset = pkt.payload[4] & 0x03;
        let custom_en = pkt.payload[5] != 0;
        let angle_decideg = i16::from_le_bytes([pkt.payload[6], pkt.payload[7]]);
        let pos = i16::from_le_bytes([pkt.payload[8], pkt.payload[9]]) as i64;
        let angle_deg = (angle_decideg as f64) / 10.0;
        let strain_ext = if pkt.payload.len() >= 15 && pkt.payload[10] > 0 {
            let s_pct = pkt.payload[10];
            let s_db = pkt.payload[11];
            let s_load = pkt.payload[12];
            let s_span = u16::from_le_bytes([pkt.payload[13], pkt.payload[14]]) as u32 * 16;
            Some((s_pct, s_db, s_load, s_span))
        } else {
            None
        };

        let mirror_ext = if pkt.payload.len() >= 22 {
            let sid = pkt.payload[15];
            let fidx = pkt.payload[16];
            let sval = pkt.payload[17];
            let kbatt = if pkt.payload[18] <= 100 {
                Some(pkt.payload[18])
            } else {
                None
            };
            let uflags = pkt.payload[19];
            let prem = u16::from_le_bytes([pkt.payload[20], pkt.payload[21]]);
            Some((sid, fidx, sval, kbatt, uflags, prem))
        } else {
            None
        };

        let mut changed_evt: Option<KnobRealtimeEvent> = None;
        {
            let mut g = self.inner.lock().unwrap();
            g.hardware_synced = true;
            g.knob_uart_online = online;
            g.wireless_rf = wireless_rf;
            g.knob_mode = mode;
            g.knob_pressed = pressed;
            g.config.active_preset = preset;
            g.config.custom_mode_enabled = custom_en;
            if online {
                if let Some((s_pct, s_db, s_load, s_span)) = strain_ext {
                    g.strain_supported = true;
                    g.strain_press_pct = s_pct;
                    g.strain_debounce_ms = s_db;
                    g.strain_live_load_pct = s_load;
                    g.strain_span_counts = s_span;
                }
                if let Some((sid, fidx, sval, kbatt, uflags, prem)) = mirror_ext {
                    g.mirror_screen_id = sid;
                    g.mirror_focus_idx = fidx;
                    g.mirror_sub_value = sval;
                    g.knob_batt_pct = kbatt;
                    g.mirror_ui_flags = uflags;
                    g.pomo_rem_sec = prem;
                    if (uflags & (1 << 1)) == 0 {
                        g.active_notify_card = None;
                    }
                }
                let in_servo_grace = now_ms().saturating_sub(g.last_remote_cmd_ms) < 750;
                if !in_servo_grace {
                    let cur_mod = g.virtual_angle_deg.rem_euclid(360.0);
                    let mut d_ang = angle_deg - cur_mod;
                    if d_ang > 180.0 {
                        d_ang -= 360.0;
                    } else if d_ang < -180.0 {
                        d_ang += 360.0;
                    }
                    if d_ang.abs() >= 0.3 || pos != g.step_counter {
                        g.virtual_angle_deg += d_ang;
                        g.step_counter = pos;
                        g.last_action =
                            format!("实体旋钮实时旋转 → {:.1}°（步进 {:+}）", angle_deg, pos);
                        g.updated_at_ms = now_ms();
                        let active_idx = preset as usize;
                        let hp = g
                            .live_haptic_override
                            .unwrap_or_else(|| g.config.presets[active_idx].haptic_profile);
                        changed_evt = Some(KnobRealtimeEvent {
                            kind: "telemetry".to_string(),
                            virtual_angle_deg: g.virtual_angle_deg,
                            step_counter: pos,
                            delta_deg: d_ang,
                            active_preset: preset,
                            custom_mode_enabled: custom_en,
                            live_haptic_profile: hp,
                            summary: g.last_action.clone(),
                        });
                    }
                }
            }
        }
        if let Some(evt) = changed_evt {
            self.emit_event(evt);
        }
        Ok(self.snapshot())
    }
}

pub fn shared_knob_service() -> Arc<KnobService> {
    Arc::new(KnobService::new())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn encodes_and_decodes_140_byte_knob_wire_config_losslessly() {
        let mut cfg = KnobConfig::default();
        cfg.custom_mode_enabled = true;
        cfg.active_preset = 2;
        cfg.trigger_mode = "wheel_ccw_fire".to_string();
        cfg.presets[2].name = "FIGMA_ZOOM".to_string();
        cfg.presets[2].haptic_profile = 10;
        cfg.presets[2].step_multiplier = 2;
        cfg.presets[2].cw = KnobBinding::key(0x01, 0x2E); // Ctrl + '='
        cfg.presets[2].ccw = KnobBinding::key(0x01, 0x2D); // Ctrl + '-'
        cfg.presets[2].click = KnobBinding {
            kind: KnobActionKind::Builtin,
            builtin_op: 10,
            builtin_param: 5,
            ..KnobBinding::none()
        };

        let wire = encode_knob_wire(&cfg).expect("encode 140B wire");
        assert_eq!(wire.len(), KNOB_WIRE_BYTES);
        assert_eq!(wire[0], KNOB_CFG_VERSION);
        assert_eq!(wire[1], 1);
        assert_eq!(wire[2], 2);
        assert_eq!(wire[3], 2);

        let decoded = decode_knob_wire(&wire).expect("decode 140B wire");
        assert_eq!(decoded, cfg);
    }

    #[test]
    fn tracks_virtual_angle_and_preset_switching_without_hardware() {
        let svc = KnobService::new();
        let _ = svc
            .execute_action(
                None,
                KnobActionInput::SetHostInject { enabled: false },
            )
            .unwrap();
        let _ = svc
            .execute_action(None, KnobActionInput::ResetCounter)
            .unwrap();

        let snap1 = svc
            .execute_action(
                None,
                KnobActionInput::RotateSteps {
                    steps: 4,
                    trigger_action: false,
                    hold_down: false,
                },
            )
            .unwrap();
        assert_eq!(snap1.step_counter, 4);
        assert!(snap1.virtual_angle_deg > 0.0);

        let snap2 = svc
            .execute_action(
                None,
                KnobActionInput::SelectPreset {
                    preset_index: Some(1),
                    custom_mode: Some(true),
                },
            )
            .unwrap();
        assert_eq!(snap2.config.active_preset, 1);
        assert!(snap2.config.custom_mode_enabled);
        assert_eq!(snap2.config.presets[1].name, "TIMELINE");
    }

    #[test]
    fn deserializes_camel_case_knob_action_inputs_from_frontend() {
        let hp: KnobActionInput =
            serde_json::from_str(r#"{"kind":"setHapticProfile","profileId":7}"#)
                .expect("camelCase setHapticProfile");
        assert!(matches!(hp, KnobActionInput::SetHapticProfile { profile_id: 7 }));

        let sel: KnobActionInput = serde_json::from_str(
            r#"{"kind":"selectPreset","presetIndex":2,"customMode":true}"#,
        )
        .expect("camelCase selectPreset");
        assert!(matches!(
            sel,
            KnobActionInput::SelectPreset {
                preset_index: Some(2),
                custom_mode: Some(true),
            }
        ));

        let vp: KnobActionInput =
            serde_json::from_str(r#"{"kind":"virtualPress","longPress":true}"#)
                .expect("camelCase virtualPress");
        assert!(matches!(vp, KnobActionInput::VirtualPress { long_press: true }));

        let rot: KnobActionInput = serde_json::from_str(
            r#"{"kind":"rotateSteps","steps":-3,"triggerAction":false,"holdDown":true}"#,
        )
        .expect("camelCase rotateSteps");
        assert!(matches!(
            rot,
            KnobActionInput::RotateSteps {
                steps: -3,
                trigger_action: false,
                hold_down: true,
            }
        ));

        let st: KnobActionInput = serde_json::from_str(
            r#"{"kind":"setStrainTuning","pressPct":45,"debounceMs":75,"saveNvs":true,"tareZero":false}"#,
        )
        .expect("camelCase setStrainTuning");
        assert!(matches!(
            st,
            KnobActionInput::SetStrainTuning {
                press_pct: Some(45),
                debounce_ms: Some(75),
                save_nvs: true,
                tare_zero: false,
            }
        ));

        let sv: KnobActionInput = serde_json::from_str(
            r#"{"kind":"servoAngle","angleDeg":135.5,"triggerAction":true,"release":true}"#,
        )
        .expect("camelCase servoAngle");
        assert!(matches!(
            sv,
            KnobActionInput::ServoAngle {
                trigger_action: true,
                release: true,
                ..
            }
        ));

        let bh: KnobActionInput =
            serde_json::from_str(r#"{"kind":"setBatteryHoldMode","holdMode":3}"#)
                .expect("camelCase setBatteryHoldMode");
        assert!(matches!(bh, KnobActionInput::SetBatteryHoldMode { hold_mode: 3 }));

        let nav: KnobActionInput = serde_json::from_str(
            r#"{"kind":"mirrorNavigate","screenId":11,"focusIdx":25,"subValue":1}"#,
        )
        .expect("camelCase mirrorNavigate");
        assert!(matches!(
            nav,
            KnobActionInput::MirrorNavigate {
                screen_id: 11,
                focus_idx: Some(25),
                sub_value: Some(1),
            }
        ));

        let pomo: KnobActionInput =
            serde_json::from_str(r#"{"kind":"pomodoroControl","cmd":1,"minutes":25}"#)
                .expect("camelCase pomodoroControl");
        assert!(matches!(
            pomo,
            KnobActionInput::PomodoroControl {
                cmd: 1,
                minutes: Some(25),
            }
        ));

        let dis: KnobActionInput =
            serde_json::from_str(r#"{"kind":"dismissNotify"}"#).expect("dismissNotify");
        assert!(matches!(dis, KnobActionInput::DismissNotify));

        let push: KnobActionInput = serde_json::from_str(
            r#"{"kind":"pushNotifyCard","iconId":2,"r":52,"g":211,"b":153,"pulseLevel":2,"durationSecs":8,"title":"CI OK","body":"All checks passed"}"#,
        )
        .expect("camelCase pushNotifyCard");
        assert!(matches!(
            push,
            KnobActionInput::PushNotifyCard {
                icon_id: 2,
                r: 52,
                g: 211,
                b: 153,
                pulse_level: 2,
                duration_secs: 8,
                ..
            }
        ));
    }

    #[test]
    fn phase_b_mirror_pomodoro_and_notify_card_work_locally_in_simulator_mode() {
        let svc = KnobService::new();

        let nav = svc
            .execute_action(
                None,
                KnobActionInput::MirrorNavigate {
                    screen_id: 12,
                    focus_idx: Some(1),
                    sub_value: Some(0),
                },
            )
            .unwrap();
        assert_eq!(nav.mirror_screen_id, 12);
        assert_eq!(nav.mirror_focus_idx, 1);

        let pomo_start = svc
            .execute_action(
                None,
                KnobActionInput::PomodoroControl {
                    cmd: 1,
                    minutes: Some(15),
                },
            )
            .unwrap();
        assert_eq!(pomo_start.mirror_screen_id, 11);
        assert_eq!(pomo_start.mirror_focus_idx, 15);
        assert_eq!(pomo_start.mirror_sub_value, 1);
        assert_eq!(pomo_start.pomo_rem_sec, 900);
        assert_ne!(pomo_start.mirror_ui_flags & (1 << 2), 0);

        let pushed = svc
            .execute_action(
                None,
                KnobActionInput::PushNotifyCard {
                    icon_id: 4,
                    r: 248,
                    g: 113,
                    b: 113,
                    pulse_level: 3,
                    duration_secs: 10,
                    title: "Build Alert".to_string(),
                    body: "Check logs".to_string(),
                },
            )
            .unwrap();
        assert_ne!(pushed.mirror_ui_flags & (1 << 1), 0);
        let card = pushed.active_notify_card.as_ref().expect("notify card stored");
        assert_eq!(card.title, "Build Alert");
        assert_eq!(card.body, "Check logs");
        assert_eq!(card.icon_id, 4);

        let dismissed = svc
            .execute_action(None, KnobActionInput::DismissNotify)
            .unwrap();
        assert_eq!(dismissed.mirror_ui_flags & (1 << 1), 0);
        assert!(dismissed.active_notify_card.is_none());
    }
}
