//! LX v3 device overview, runtime status, cached battery, mode/USB policy, and BLE management.

use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::ble_v3::{
    list_connected_ble_devices, resolve_ble_device, BleDeviceInfo, BleOpenError, BleV3Session,
};
use crate::device::{list_usb_devices, resolve_keyboard_usb, UsbDevice, UsbDeviceInfo};
use crate::protocol::{
    v3_status_message, Packet, V3_ACCEPTED_REBOOT, V3_BATTERY_GET, V3_BATTERY_REPLY,
    V3_BLE_ACTION, V3_BLE_ACTION_REPLY, V3_BLE_STATUS_GET, V3_BLE_STATUS_REPLY, V3_DIAG_LOG_GET,
    V3_DIAG_LOG_REPLY, V3_INFO_GET, V3_INFO_REPLY, V3_INPUT_CFG_GET, V3_INPUT_CFG_REPLY,
    V3_INPUT_CFG_SET, V3_KEYMAP_OP, V3_KEYMAP_REPLY, V3_MODE_REPLY, V3_MODE_SET, V3_OK,
    V3_RESET_MODULE, V3_RESET_MODULE_REPLY, V3_STATUS_GET, V3_STATUS_REPLY, V3_TOUCH_CFG_GET,
    V3_TOUCH_CFG_REPLY, V3_TOUCH_CFG_SET, V3_TYPING_STATS_GET, V3_TYPING_STATS_REPLY,
    V3_WIFI_GET, V3_WIFI_REPLY, V3_WIFI_SET, V3_NOTIFY_CFG_GET, V3_NOTIFY_CFG_REPLY,
    V3_NOTIFY_CFG_SET,
};

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ConnectionTarget {
    pub transport: String, /* "usb" | "ble" */
    pub id: String,        /* COM port or WinRT BLE device ID */
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiscoveredTargets {
    pub usb_devices: Vec<UsbDeviceInfo>,
    pub ble_devices: Vec<BleDeviceInfo>,
}

pub fn discover_targets() -> Result<DiscoveredTargets, String> {
    let usb_devices = list_usb_devices()?;
    let ble_devices = list_connected_ble_devices().unwrap_or_default();
    Ok(DiscoveredTargets {
        usb_devices,
        ble_devices,
    })
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct CapabilityFlags {
    pub raw: u32,
    pub battery: bool,
    pub battery_exact: bool,
    pub sle: bool,
    pub usb_cdc_only: bool,
    pub ble_mgmt: bool,
    pub ble_bas: bool,
    pub voice: bool,
    pub lighting: bool,
    pub power_policy: bool,
    pub custom_keys: bool,
    pub knob_ctrl: bool,
    pub hot_switch: bool,
    pub diag_log: bool,
    pub nkro_eager: bool,
    pub via_raw: bool,
    pub typing_hud: bool,
    pub touch_bar: bool,
    pub keymap_v3: bool,
    pub wifi_net: bool,
    pub ota_wireless: bool,
}

impl CapabilityFlags {
    pub fn from_bits(bits: u32) -> Self {
        Self {
            raw: bits,
            battery: (bits & (1 << 0)) != 0,
            battery_exact: (bits & (1 << 1)) != 0,
            sle: (bits & (1 << 2)) != 0,
            usb_cdc_only: (bits & (1 << 3)) != 0,
            ble_mgmt: (bits & (1 << 4)) != 0,
            ble_bas: (bits & (1 << 5)) != 0,
            voice: (bits & (1 << 6)) != 0,
            lighting: (bits & (1 << 7)) != 0,
            power_policy: (bits & (1 << 8)) != 0,
            custom_keys: (bits & (1 << 9)) != 0,
            knob_ctrl: (bits & (1 << 10)) != 0,
            hot_switch: (bits & (1 << 11)) != 0,
            diag_log: (bits & (1 << 12)) != 0,
            nkro_eager: (bits & (1 << 13)) != 0,
            via_raw: (bits & (1 << 14)) != 0,
            typing_hud: (bits & (1 << 15)) != 0,
            touch_bar: (bits & (1 << 16)) != 0,
            keymap_v3: (bits & (1 << 17)) != 0,
            wifi_net: (bits & (1 << 18)) != 0,
            ota_wireless: (bits & (1 << 19)) != 0,
        }
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3DeviceInfo {
    pub device_role: u8,
    pub role_label: String,
    pub hw_variant: u8,
    pub hw_label: String,
    pub fw_flavor: u8,
    pub flavor_label: String,
    pub v3_major: u8,
    pub v3_minor: u8,
    pub capabilities: CapabilityFlags,
    pub mac: String,
    pub max_payload: u16,
    pub fw_version: String,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3RuntimeStatus {
    pub active_input: u8,
    pub active_input_label: String,
    pub saved_input: u8,
    pub saved_input_label: String,
    pub active_usb_policy: u8,
    pub active_usb_policy_label: String,
    pub saved_usb_policy: u8,
    pub saved_usb_policy_label: String,
    pub usb_role: u8,
    pub usb_mounted: bool,
    pub usb_hid_enabled: bool,
    pub usb_cdc_active: bool,
    pub usb_host_mouse_connected: bool,
    pub ble_connected: bool,
    pub ble_encrypted: bool,
    pub ble_advertising: bool,
    pub wifi_receiver_online: bool,
    pub espnow_receiver_online: bool,
    pub sle_active: bool,
    pub switching: bool,
    pub keypad_attached: bool,
    pub ble_active_slot: u8,
    pub ble_bond_count: u8,
    pub uptime_ms: u32,
    pub voice_compiled_in: bool,
    pub voice_active: bool,
    pub lights_off_dark: bool,
    pub pseudo_off_standby: bool,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3BatteryStatus {
    pub valid: bool,
    pub percent: Option<u8>,
    pub charging: Option<bool>,
    pub estimated: bool,
    pub low_voltage_blocked: bool,
    pub low_percent_blocked: bool,
    pub source: u8,
    pub source_label: String,
    pub voltage_mv: Option<u16>,
    pub current_ma: Option<i16>,
    pub sample_age_ms: Option<u32>,
    pub read_at_ms: u64,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DeviceOverviewSnapshot {
    pub transport: String,
    pub target_id: String,
    pub display_name: String,
    pub protocol_version: u8,
    pub v3_supported: bool,
    pub info: Option<V3DeviceInfo>,
    pub status: Option<V3RuntimeStatus>,
    pub battery: Option<V3BatteryStatus>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3StatusAndBattery {
    pub status: V3RuntimeStatus,
    pub battery: V3BatteryStatus,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3ModeSetResult {
    pub reboot_required: bool,
    pub message: String,
    pub target_input: u8,
    pub target_usb_policy: u8,
    pub active_input: u8,
    pub active_usb_policy: u8,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct BleSlotRecord {
    pub slot: u8,
    pub bonded: bool,
    pub active: bool,
    pub connected: bool,
    pub peer_addr_type: Option<u8>,
    pub peer_addr: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3BleStatus {
    pub ble_running: bool,
    pub connected: bool,
    pub encrypted: bool,
    pub advertising: bool,
    pub pairing_open: bool,
    pub bas_subscribed: bool,
    pub mgmt_subscribed: bool,
    pub active_slot: u8,
    pub slot_count: u8,
    pub bond_count: u8,
    pub rssi: Option<i8>,
    pub tx_power_mode: u8,
    pub current_tx_dbm: u8,
    pub device_name: String,
    pub slots: Vec<BleSlotRecord>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase", tag = "kind")]
pub enum BleActionInput {
    PairingStart { slot: Option<u8> },
    SelectSlot { slot: u8 },
    ClearSlot { slot: u8 },
    ClearAll,
    Disconnect,
    SetPowerMode { mode: u8 },
    SetName { name: String },
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3BleActionResult {
    pub active_slot: u8,
    pub bond_count: u8,
    pub refreshed: Option<V3BleStatus>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiagLogEntry {
    pub seq: u32,
    pub uptime_ms: u32,
    pub level: String,
    pub category: String,
    pub message: String,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DiagBatteryPoint {
    pub uptime_s: u32,
    pub voltage_mv: u16,
    pub percent: u8,
    pub charging: bool,
    pub estimated: bool,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3DiagLogSnapshot {
    pub total_seq: u32,
    pub stored_count: u16,
    pub capacity: u16,
    pub reset_reason: u8,
    pub reset_reason_label: String,
    pub heap_int_kb: u16,
    pub heap_psram_kb: u16,
    pub entries: Vec<DiagLogEntry>,
    pub battery_history: Vec<DiagBatteryPoint>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3TypingStatsSnapshot {
    pub live_wpm: u16,
    pub peak_wpm: u16,
    pub total_strokes: u32,
    pub top_led: Option<u8>,
    pub top_count: u32,
    pub active_mode: u8,
    pub ble_slot: u8,
    pub typing_now: bool,
    pub pure_hot_switch: bool,
    pub nkro_enabled: bool,
    pub eager_press: bool,
    pub key_counts: Vec<u32>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct V3InputCfg {
    pub eager_press: bool,
    pub nkro_enabled: bool,
    #[serde(default)]
    pub via_raw_hid: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct V3TouchBarCfg {
    #[serde(default)]
    pub hw_supported: bool,
    pub mode: u8,
    pub invert_dir: bool,
    pub led_overlay: bool,
    pub sensitivity: u8,
    #[serde(default)]
    pub live_pad_mask: u8,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct V3KeymapSnapshot {
    pub rows: u8,
    pub cols: u8,
    pub customized: bool,
    pub layers: Vec<Vec<u16>>,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct V3MacrosSnapshot {
    pub used_bytes: u16,
    pub capacity_bytes: u16,
    pub macros: Vec<String>,
}

pub fn input_label(mode: u8) -> &'static str {
    match mode {
        0 => "USB 有线",
        1 => "蓝牙 BLE",
        2 => "接收器 Wi-Fi",
        3 => "接收器 ESP-NOW",
        4 => "星闪 SLE",
        _ => "未知模式",
    }
}

pub fn usb_policy_label(policy: u8) -> &'static str {
    match policy {
        0 => "HID + CDC（有线打字 + 管理）",
        1 => "强制保留 CDC（禁 USB 打字 + Hub 鼠标）",
        2 => "强制 USB Host（H1 无线鼠标转发）",
        3 => "自动检测（插电脑保留 CDC + Hub 鼠标，拔线转发 H1 鼠标）",
        _ => "未知策略",
    }
}

fn format_mac(bytes: &[u8]) -> String {
    bytes
        .iter()
        .map(|b| format!("{b:02X}"))
        .collect::<Vec<_>>()
        .join(":")
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

pub fn parse_info_reply(p: &[u8]) -> Result<V3DeviceInfo, String> {
    if p.is_empty() {
        return Err("INFO 响应为空".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("读取设备信息失败：{}", v3_status_message(p[0])));
    }
    if p.len() < 19 {
        return Err("INFO 响应长度不完整".to_string());
    }
    let ver_len = p[18] as usize;
    if p.len() < 19 + ver_len {
        return Err("INFO 固件版本字段长度不匹配".to_string());
    }
    let caps = u32::from_le_bytes([p[6], p[7], p[8], p[9]]);
    let capabilities = CapabilityFlags::from_bits(caps);
    let max_payload = u16::from_le_bytes([p[16], p[17]]);
    let fw_version = String::from_utf8_lossy(&p[19..19 + ver_len]).to_string();
    let flavor_label = if p[1] == 0 {
        if p[3] == 0 {
            "Origin 原版".to_string()
        } else if capabilities.hot_switch {
            "Pure 纯净极速版".to_string()
        } else if !capabilities.voice {
            "Pure 无语音版".to_string()
        } else {
            "Nova 魔改全功能版".to_string()
        }
    } else if p[3] == 1 {
        "ModdedVersion".to_string()
    } else {
        "Original".to_string()
    };

    Ok(V3DeviceInfo {
        device_role: p[1],
        role_label: match p[1] {
            0 => "键盘".to_string(),
            1 => "旋钮".to_string(),
            2 => "接收器".to_string(),
            other => format!("设备({other})"),
        },
        hw_variant: p[2],
        hw_label: match p[2] {
            0 => "原版 V0 (INA219)".to_string(),
            1 => "魔改 V1 (SW6224)".to_string(),
            other => format!("未知硬件({other})"),
        },
        fw_flavor: p[3],
        flavor_label,
        v3_major: p[4],
        v3_minor: p[5],
        capabilities,
        mac: format_mac(&p[10..16]),
        max_payload,
        fw_version,
    })
}

pub fn parse_status_reply(p: &[u8]) -> Result<V3RuntimeStatus, String> {
    if p.is_empty() {
        return Err("STATUS 响应为空".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("读取运行状态失败：{}", v3_status_message(p[0])));
    }
    if p.len() < 16 {
        return Err("STATUS 响应长度不完整".to_string());
    }
    let usb_flags = p[6];
    let link_flags = p[7];
    let voice_flags = p[14];
    let power_flags = p[15];
    let uptime_ms = u32::from_le_bytes([p[10], p[11], p[12], p[13]]);

    Ok(V3RuntimeStatus {
        active_input: p[1],
        active_input_label: input_label(p[1]).to_string(),
        saved_input: p[2],
        saved_input_label: input_label(p[2]).to_string(),
        active_usb_policy: p[3],
        active_usb_policy_label: usb_policy_label(p[3]).to_string(),
        saved_usb_policy: p[4],
        saved_usb_policy_label: usb_policy_label(p[4]).to_string(),
        usb_role: p[5],
        usb_mounted: (usb_flags & (1 << 0)) != 0,
        usb_hid_enabled: (usb_flags & (1 << 1)) != 0,
        usb_cdc_active: (usb_flags & (1 << 2)) != 0,
        usb_host_mouse_connected: (usb_flags & (1 << 3)) != 0,
        ble_connected: (link_flags & (1 << 0)) != 0,
        ble_encrypted: (link_flags & (1 << 1)) != 0,
        ble_advertising: (link_flags & (1 << 2)) != 0,
        wifi_receiver_online: (link_flags & (1 << 3)) != 0,
        espnow_receiver_online: (link_flags & (1 << 4)) != 0,
        sle_active: (link_flags & (1 << 5)) != 0,
        switching: (link_flags & (1 << 6)) != 0,
        keypad_attached: (link_flags & (1 << 7)) != 0,
        ble_active_slot: p[8],
        ble_bond_count: p[9],
        uptime_ms,
        voice_compiled_in: (voice_flags & (1 << 0)) != 0,
        voice_active: (voice_flags & (1 << 1)) != 0,
        lights_off_dark: (power_flags & (1 << 0)) != 0,
        pseudo_off_standby: (power_flags & (1 << 1)) != 0,
    })
}

pub fn parse_battery_reply(p: &[u8]) -> Result<V3BatteryStatus, String> {
    if p.is_empty() {
        return Err("BATTERY 响应为空".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("读取电池状态失败：{}", v3_status_message(p[0])));
    }
    if p.len() < 15 {
        return Err("BATTERY 响应长度不完整".to_string());
    }
    let valid = p[1] == 1;
    let percent = if valid && p[2] <= 100 { Some(p[2]) } else { None };
    let charging = match p[3] {
        0 if valid => Some(false),
        1 if valid => Some(true),
        _ => None,
    };
    let flags = p[4];
    let source = p[5];
    let mv = u16::from_le_bytes([p[6], p[7]]);
    let ma = i16::from_le_bytes([p[8], p[9]]);
    let age = u32::from_le_bytes([p[10], p[11], p[12], p[13]]);

    Ok(V3BatteryStatus {
        valid,
        percent,
        charging,
        estimated: (flags & (1 << 0)) != 0,
        low_voltage_blocked: (flags & (1 << 1)) != 0,
        low_percent_blocked: (flags & (1 << 2)) != 0,
        source,
        source_label: match source {
            1 => "INA219（电压估算）".to_string(),
            2 => "SW6224（电量计芯片）".to_string(),
            _ => "未知传感器".to_string(),
        },
        voltage_mv: if valid && mv > 0 { Some(mv) } else { None },
        current_ma: if valid { Some(ma) } else { None },
        sample_age_ms: if age != u32::MAX { Some(age) } else { None },
        read_at_ms: now_ms(),
    })
}

pub fn parse_ble_status_reply(p: &[u8]) -> Result<V3BleStatus, String> {
    if p.is_empty() {
        return Err("BLE_STATUS 响应为空".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("读取蓝牙状态失败：{}", v3_status_message(p[0])));
    }
    if p.len() < 9 {
        return Err("BLE_STATUS 响应长度不完整".to_string());
    }
    let flags = p[1];
    let active_slot = p[2];
    let slot_count = p[3];
    let bond_count = p[4];
    let raw_rssi = p[5] as i8;
    let tx_power_mode = p[6];
    let current_tx_dbm = p[7];
    let name_len = p[8] as usize;

    let expected_len = 9 + name_len + (slot_count as usize) * 9;
    if p.len() < expected_len {
        return Err("BLE_STATUS 槽位记录长度不完整".to_string());
    }
    let device_name = String::from_utf8_lossy(&p[9..9 + name_len]).to_string();

    let mut slots = Vec::with_capacity(slot_count as usize);
    let mut off = 9 + name_len;
    for _ in 0..slot_count {
        let slot_idx = p[off];
        let sflags = p[off + 1];
        let bonded = (sflags & (1 << 0)) != 0;
        let active = (sflags & (1 << 1)) != 0;
        let connected = (sflags & (1 << 2)) != 0;
        let addr_type = if bonded && p[off + 2] != 0xFF { Some(p[off + 2]) } else { None };
        let peer_addr = if bonded {
            /* NimBLE stores little-endian BLE addr bytes; display MSB:..:LSB. */
            let mut rev = [0u8; 6];
            for i in 0..6 {
                rev[i] = p[off + 3 + (5 - i)];
            }
            Some(format_mac(&rev))
        } else {
            None
        };
        slots.push(BleSlotRecord {
            slot: slot_idx,
            bonded,
            active,
            connected,
            peer_addr_type: addr_type,
            peer_addr,
        });
        off += 9;
    }

    Ok(V3BleStatus {
        ble_running: (flags & (1 << 0)) != 0,
        connected: (flags & (1 << 1)) != 0,
        encrypted: (flags & (1 << 2)) != 0,
        advertising: (flags & (1 << 3)) != 0,
        pairing_open: (flags & (1 << 4)) != 0,
        bas_subscribed: (flags & (1 << 5)) != 0,
        mgmt_subscribed: (flags & (1 << 6)) != 0,
        active_slot,
        slot_count,
        bond_count,
        rssi: if (-127..=20).contains(&raw_rssi) { Some(raw_rssi) } else { None },
        tx_power_mode,
        current_tx_dbm,
        device_name,
        slots,
    })
}

pub(crate) enum ResolvedSession {
    Usb(UsbDevice),
    Ble(BleV3Session, BleDeviceInfo),
}

impl ResolvedSession {
    pub(crate) fn open(target: Option<&ConnectionTarget>) -> Result<Self, String> {
        match target.map(|t| (t.transport.as_str(), t.id.as_str())) {
            Some(("usb", id)) => {
                let info = resolve_keyboard_usb(Some(id))?;
                Ok(Self::Usb(UsbDevice::open(&info.port)?))
            }
            Some(("ble", id)) => {
                let info = resolve_ble_device(Some(id))?;
                let session = BleV3Session::open(&info.id).map_err(BleOpenError::into_message)?;
                Ok(Self::Ble(session, info))
            }
            _ => {
                /* Auto-select: prefer USB keyboard if present, else connected BLE v3 keyboard. */
                if let Ok(usb_info) = resolve_keyboard_usb(None) {
                    return Ok(Self::Usb(UsbDevice::open(&usb_info.port)?));
                }
                let ble_info = resolve_ble_device(None)?;
                let session =
                    BleV3Session::open(&ble_info.id).map_err(BleOpenError::into_message)?;
                Ok(Self::Ble(session, ble_info))
            }
        }
    }

    pub(crate) fn exchange_v3(
        &mut self,
        kind: u8,
        payload: &[u8],
        reply_kind: u8,
        timeout: Duration,
    ) -> Result<Packet, String> {
        match self {
            Self::Usb(dev) => dev.exchange_v3(kind, payload, reply_kind, timeout),
            Self::Ble(ble, _) => ble.exchange_v3(kind, payload, reply_kind, timeout),
        }
    }
}

pub fn probe_overview(target: Option<ConnectionTarget>) -> Result<DeviceOverviewSnapshot, String> {
    // 若当前连接为蓝牙，但该蓝牙设备尚未暴露 7db8c003（旧版 v2 固件或 Windows 尚未刷新 GATT 缓存），平滑返回 v2 兼容快照而非报错。
    let is_ble_request = match target.as_ref().map(|t| t.transport.as_str()) {
        Some("ble") => true,
        Some("usb") => false,
        _ => resolve_keyboard_usb(None).is_err(),
    };
    if is_ble_request {
        let req_id = target.as_ref().map(|t| t.id.as_str());
        let ble_info = resolve_ble_device(req_id)?;
        match BleV3Session::open(&ble_info.id) {
            Ok(ble_session) => {
                return probe_with_open_session(ResolvedSession::Ble(ble_session, ble_info));
            }
            Err(BleOpenError::MissingV3Characteristic) => {
                return Ok(DeviceOverviewSnapshot {
                    transport: "ble".to_string(),
                    target_id: ble_info.id,
                    display_name: format!("蓝牙 · {}", ble_info.name),
                    protocol_version: 2,
                    v3_supported: false,
                    info: None,
                    status: None,
                    battery: None,
                });
            }
            Err(BleOpenError::Other(msg)) => return Err(msg),
        }
    }

    let session = ResolvedSession::open(target.as_ref())?;
    probe_with_open_session(session)
}

fn probe_with_open_session(mut session: ResolvedSession) -> Result<DeviceOverviewSnapshot, String> {
    let (transport, target_id, display_name) = match &session {
        ResolvedSession::Usb(dev) => (
            "usb".to_string(),
            dev.info.port.clone(),
            format!("{} · {}", dev.info.port, dev.info.serial),
        ),
        ResolvedSession::Ble(_, info) => (
            "ble".to_string(),
            info.id.clone(),
            format!("蓝牙 · {}", info.name),
        ),
    };

    /* Probe v3 INFO_GET with a short timeout; on USB, timeout cleanly degrades to v2 legacy. */
    let info_pkt = match session.exchange_v3(V3_INFO_GET, &[], V3_INFO_REPLY, Duration::from_millis(750)) {
        Ok(pkt) => pkt,
        Err(err) => {
            if transport == "usb" {
                return Ok(DeviceOverviewSnapshot {
                    transport,
                    target_id,
                    display_name,
                    protocol_version: 2,
                    v3_supported: false,
                    info: None,
                    status: None,
                    battery: None,
                });
            }
            return Err(err);
        }
    };

    let info = parse_info_reply(&info_pkt.payload)?;
    let status_pkt = session.exchange_v3(V3_STATUS_GET, &[], V3_STATUS_REPLY, Duration::from_millis(1200))?;
    let status = parse_status_reply(&status_pkt.payload)?;
    let battery = if info.capabilities.battery {
        let batt_pkt = session.exchange_v3(V3_BATTERY_GET, &[], V3_BATTERY_REPLY, Duration::from_millis(1200))?;
        Some(parse_battery_reply(&batt_pkt.payload)?)
    } else {
        None
    };

    Ok(DeviceOverviewSnapshot {
        transport,
        target_id,
        display_name,
        protocol_version: 3,
        v3_supported: true,
        info: Some(info),
        status: Some(status),
        battery,
    })
}

pub fn refresh_status_and_battery(target: Option<ConnectionTarget>) -> Result<V3StatusAndBattery, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let timeout = Duration::from_millis(1200);
    let status_pkt = session.exchange_v3(V3_STATUS_GET, &[], V3_STATUS_REPLY, timeout)?;
    let batt_pkt = session.exchange_v3(V3_BATTERY_GET, &[], V3_BATTERY_REPLY, timeout)?;
    Ok(V3StatusAndBattery {
        status: parse_status_reply(&status_pkt.payload)?,
        battery: parse_battery_reply(&batt_pkt.payload)?,
    })
}

pub fn set_mode_and_usb_policy(
    target: Option<ConnectionTarget>,
    input_transport: u8,
    usb_policy: u8,
) -> Result<V3ModeSetResult, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_MODE_SET,
        &[input_transport, usb_policy],
        V3_MODE_REPLY,
        Duration::from_millis(1800),
    )?;
    let p = &pkt.payload;
    if p.len() < 5 {
        return Err("MODE_REPLY 响应长度不完整".to_string());
    }
    let code = p[0];
    if code != V3_OK && code != V3_ACCEPTED_REBOOT {
        return Err(format!("切换模式失败：{}", v3_status_message(code)));
    }
    Ok(V3ModeSetResult {
        reboot_required: code == V3_ACCEPTED_REBOOT,
        message: v3_status_message(code).to_string(),
        target_input: p[1],
        target_usb_policy: p[2],
        active_input: p[3],
        active_usb_policy: p[4],
    })
}

pub fn read_ble_status(target: Option<ConnectionTarget>) -> Result<V3BleStatus, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_BLE_STATUS_GET,
        &[],
        V3_BLE_STATUS_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_ble_status_reply(&pkt.payload)
}

pub fn execute_ble_action(
    target: Option<ConnectionTarget>,
    action: BleActionInput,
) -> Result<V3BleActionResult, String> {
    let mut payload = Vec::new();
    let mut drops_ble_link = false;
    match action {
        BleActionInput::PairingStart { slot } => {
            payload.push(1);
            if let Some(s) = slot {
                payload.push(s);
            }
            drops_ble_link = true;
        }
        BleActionInput::SelectSlot { slot } => {
            payload.push(2);
            payload.push(slot);
            drops_ble_link = true;
        }
        BleActionInput::ClearSlot { slot } => {
            payload.push(3);
            payload.push(slot);
            drops_ble_link = true;
        }
        BleActionInput::ClearAll => {
            payload.push(4);
            drops_ble_link = true;
        }
        BleActionInput::Disconnect => {
            payload.push(5);
            drops_ble_link = true;
        }
        BleActionInput::SetPowerMode { mode } => {
            payload.push(6);
            payload.push(mode);
        }
        BleActionInput::SetName { name } => {
            let trimmed = name.trim();
            let bytes = trimmed.as_bytes();
            if bytes.is_empty() || bytes.len() > 24 || bytes.contains(&0) {
                return Err("蓝牙名称长度需在 1～24 字节之间（UTF-8）".to_string());
            }
            payload.push(7);
            payload.extend_from_slice(bytes);
        }
    }

    let mut session = ResolvedSession::open(target.as_ref())?;
    let is_ble_transport = matches!(session, ResolvedSession::Ble(_, _));
    let pkt = session.exchange_v3(
        V3_BLE_ACTION,
        &payload,
        V3_BLE_ACTION_REPLY,
        Duration::from_millis(1800),
    )?;
    if pkt.payload.len() < 4 {
        return Err("BLE_ACTION_REPLY 响应长度不完整".to_string());
    }
    let code = pkt.payload[0];
    if code != V3_OK {
        return Err(format!("蓝牙操作失败：{}", v3_status_message(code)));
    }

    let refreshed = if !(is_ble_transport && drops_ble_link) {
        session
            .exchange_v3(
                V3_BLE_STATUS_GET,
                &[],
                V3_BLE_STATUS_REPLY,
                Duration::from_millis(1200),
            )
            .ok()
            .and_then(|p| parse_ble_status_reply(&p.payload).ok())
    } else {
        None
    };

    Ok(V3BleActionResult {
        active_slot: pkt.payload[2],
        bond_count: pkt.payload[3],
        refreshed,
    })
}

fn diag_reset_reason_label(code: u8) -> &'static str {
    match code {
        1 => "正常上电 (POWERON)",
        3 => "软件重启 (SW)",
        4 => "异常崩溃 (PANIC)",
        5 => "中断看门狗 (INT_WDT)",
        6 => "任务看门狗 (TASK_WDT)",
        7 => "其他看门狗 (WDT)",
        8 => "深度睡眠唤醒 (DEEPSLEEP)",
        9 => "欠压复位 (BROWNOUT)",
        12 => "USB 复位 (USB)",
        _ => "未知复位源",
    }
}

fn diag_level_str(lvl: u8) -> &'static str {
    match lvl {
        2 => "ERR",
        1 => "WARN",
        _ => "INFO",
    }
}

fn diag_cat_str(cat: u8) -> &'static str {
    match cat {
        0 => "SYS",
        1 => "MODE",
        2 => "USB",
        3 => "BLE",
        4 => "WIFI",
        5 => "PWR",
        6 => "KNOB",
        7 => "VIA",
        _ => "UNK",
    }
}

pub fn read_diag_log(target: Option<ConnectionTarget>) -> Result<V3DiagLogSnapshot, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let timeout = Duration::from_millis(1200);
    let meta_pkt = session.exchange_v3(V3_DIAG_LOG_GET, &[0], V3_DIAG_LOG_REPLY, timeout)?;
    let mp = &meta_pkt.payload;
    if mp.len() < 17 || mp[0] != V3_OK {
        return Err("读取诊断日志元数据失败（请确认固件已支持环形日志）".to_string());
    }
    let total_seq = u32::from_le_bytes([mp[2], mp[3], mp[4], mp[5]]);
    let stored_count = u16::from_le_bytes([mp[6], mp[7]]);
    let capacity = u16::from_le_bytes([mp[8], mp[9]]);
    let batt_count = u16::from_le_bytes([mp[10], mp[11]]);
    let reset_reason = mp[12];
    let heap_int_kb = u16::from_le_bytes([mp[13], mp[14]]);
    let heap_psram_kb = u16::from_le_bytes([mp[15], mp[16]]);

    let mut entries = Vec::new();
    let mut start_idx: u16 = stored_count.saturating_sub(64);
    let mut guard = 0u8;
    while start_idx < stored_count && guard < 24 {
        guard += 1;
        let req = [1, (start_idx & 0xFF) as u8, (start_idx >> 8) as u8, 8];
        let pkt = session.exchange_v3(V3_DIAG_LOG_GET, &req, V3_DIAG_LOG_REPLY, timeout)?;
        let p = &pkt.payload;
        if p.len() < 7 || p[0] != V3_OK {
            break;
        }
        let emitted = p[4] as usize;
        let next_idx = u16::from_le_bytes([p[5], p[6]]);
        let mut off = 7usize;
        for _ in 0..emitted {
            if off + 11 > p.len() {
                break;
            }
            let seq = u32::from_le_bytes([p[off], p[off + 1], p[off + 2], p[off + 3]]);
            let uptime_ms = u32::from_le_bytes([p[off + 4], p[off + 5], p[off + 6], p[off + 7]]);
            let level = diag_level_str(p[off + 8]).to_string();
            let category = diag_cat_str(p[off + 9]).to_string();
            let mlen = p[off + 10] as usize;
            if off + 11 + mlen > p.len() {
                break;
            }
            let message = String::from_utf8_lossy(&p[off + 11..off + 11 + mlen]).to_string();
            entries.push(DiagLogEntry {
                seq,
                uptime_ms,
                level,
                category,
                message,
            });
            off += 11 + mlen;
        }
        if next_idx <= start_idx || emitted == 0 {
            break;
        }
        start_idx = next_idx;
    }

    let mut battery_history = Vec::new();
    let mut b_idx: u16 = 0;
    let mut b_guard = 0u8;
    while b_idx < batt_count && b_guard < 8 {
        b_guard += 1;
        let req = [3, (b_idx & 0xFF) as u8, (b_idx >> 8) as u8];
        let pkt = session.exchange_v3(V3_DIAG_LOG_GET, &req, V3_DIAG_LOG_REPLY, timeout)?;
        let p = &pkt.payload;
        if p.len() < 7 || p[0] != V3_OK {
            break;
        }
        let emitted = p[4] as usize;
        let next_idx = u16::from_le_bytes([p[5], p[6]]);
        let mut off = 7usize;
        for _ in 0..emitted {
            if off + 8 > p.len() {
                break;
            }
            let uptime_s = u32::from_le_bytes([p[off], p[off + 1], p[off + 2], p[off + 3]]);
            let voltage_mv = u16::from_le_bytes([p[off + 4], p[off + 5]]);
            let percent = p[off + 6];
            let flags = p[off + 7];
            battery_history.push(DiagBatteryPoint {
                uptime_s,
                voltage_mv,
                percent,
                charging: (flags & 1) != 0,
                estimated: (flags & 2) != 0,
            });
            off += 8;
        }
        if next_idx <= b_idx || emitted == 0 {
            break;
        }
        b_idx = next_idx;
    }

    Ok(V3DiagLogSnapshot {
        total_seq,
        stored_count,
        capacity,
        reset_reason,
        reset_reason_label: diag_reset_reason_label(reset_reason).to_string(),
        heap_int_kb,
        heap_psram_kb,
        entries,
        battery_history,
    })
}

pub fn clear_diag_log(target: Option<ConnectionTarget>) -> Result<(), String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_DIAG_LOG_GET,
        &[2],
        V3_DIAG_LOG_REPLY,
        Duration::from_millis(1200),
    )?;
    if pkt.payload.first().copied() != Some(V3_OK) {
        return Err("清空诊断日志失败".to_string());
    }
    Ok(())
}

pub fn read_typing_stats(target: Option<ConnectionTarget>) -> Result<V3TypingStatsSnapshot, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let timeout = Duration::from_millis(1200);
    let sum_pkt = session.exchange_v3(V3_TYPING_STATS_GET, &[0], V3_TYPING_STATS_REPLY, timeout)?;
    let sp = &sum_pkt.payload;
    if sp.len() < 18 || sp[0] != V3_OK {
        return Err("读取打字热力图与 WPM 统计失败".to_string());
    }
    let live_wpm = u16::from_le_bytes([sp[2], sp[3]]);
    let peak_wpm = u16::from_le_bytes([sp[4], sp[5]]);
    let total_strokes = u32::from_le_bytes([sp[6], sp[7], sp[8], sp[9]]);
    let top_led = if sp[10] < 80 { Some(sp[10]) } else { None };
    let top_count = u32::from_le_bytes([sp[11], sp[12], sp[13], sp[14]]);
    let active_mode = sp[15];
    let ble_slot = sp[16];
    let flags = sp[17];

    let mut key_counts = vec![0u32; 80];
    for start in [0u8, 40u8] {
        let pkt = session.exchange_v3(
            V3_TYPING_STATS_GET,
            &[1, start],
            V3_TYPING_STATS_REPLY,
            timeout,
        )?;
        let p = &pkt.payload;
        if p.len() < 5 || p[0] != V3_OK {
            continue;
        }
        let cnt = p[4] as usize;
        for i in 0..cnt {
            let off = 5 + i * 4;
            let idx = (start as usize) + i;
            if idx < 80 && off + 4 <= p.len() {
                key_counts[idx] = u32::from_le_bytes([p[off], p[off + 1], p[off + 2], p[off + 3]]);
            }
        }
    }

    Ok(V3TypingStatsSnapshot {
        live_wpm,
        peak_wpm,
        total_strokes,
        top_led,
        top_count,
        active_mode,
        ble_slot,
        typing_now: (flags & 1) != 0,
        pure_hot_switch: (flags & 4) != 0,
        nkro_enabled: (flags & 8) != 0,
        eager_press: (flags & 16) != 0,
        key_counts,
    })
}

pub fn reset_typing_stats(target: Option<ConnectionTarget>) -> Result<(), String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_TYPING_STATS_GET,
        &[2],
        V3_TYPING_STATS_REPLY,
        Duration::from_millis(1200),
    )?;
    if pkt.payload.first().copied() != Some(V3_OK) {
        return Err("重置打字统计失败".to_string());
    }
    Ok(())
}

pub fn parse_input_cfg_reply(p: &[u8]) -> Result<V3InputCfg, String> {
    if p.len() < 4 || p[0] != V3_OK {
        return Err("读取输入性能配置失败".to_string());
    }
    Ok(V3InputCfg {
        eager_press: p[1] != 0,
        nkro_enabled: p[2] != 0,
        via_raw_hid: p[3] != 0,
    })
}

pub fn read_input_cfg(target: Option<ConnectionTarget>) -> Result<V3InputCfg, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_INPUT_CFG_GET,
        &[],
        V3_INPUT_CFG_REPLY,
        Duration::from_millis(1200),
    )?;
    parse_input_cfg_reply(&pkt.payload)
}

pub fn save_input_cfg(
    target: Option<ConnectionTarget>,
    eager_press: Option<bool>,
    nkro_enabled: Option<bool>,
) -> Result<V3InputCfg, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let e_byte = eager_press.map(|b| if b { 1 } else { 0 }).unwrap_or(0xFF);
    let n_byte = nkro_enabled.map(|b| if b { 1 } else { 0 }).unwrap_or(0xFF);
    let pkt = session.exchange_v3(
        V3_INPUT_CFG_SET,
        &[e_byte, n_byte],
        V3_INPUT_CFG_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_input_cfg_reply(&pkt.payload)
}

pub fn parse_touch_bar_reply(p: &[u8]) -> Result<V3TouchBarCfg, String> {
    if p.len() < 6 || p[0] != V3_OK {
        let code = p.first().copied().unwrap_or(255);
        return Err(format!("读取/设置触摸条配置失败：{}", v3_status_message(code)));
    }
    Ok(V3TouchBarCfg {
        hw_supported: p[1] != 0,
        mode: p[2].min(3),
        invert_dir: (p[3] & 0x01) != 0,
        led_overlay: (p[3] & 0x02) != 0,
        sensitivity: p[4].clamp(1, 5),
        live_pad_mask: p[5] & 0x3F,
    })
}

pub fn read_touch_bar_cfg(target: Option<ConnectionTarget>) -> Result<V3TouchBarCfg, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_TOUCH_CFG_GET,
        &[],
        V3_TOUCH_CFG_REPLY,
        Duration::from_millis(1200),
    )?;
    parse_touch_bar_reply(&pkt.payload)
}

pub fn save_touch_bar_cfg(
    target: Option<ConnectionTarget>,
    mode: u8,
    invert_dir: bool,
    led_overlay: bool,
    sensitivity: u8,
) -> Result<V3TouchBarCfg, String> {
    if mode > 3 || !(1..=5).contains(&sensitivity) {
        return Err("触摸条模式（0..3）或灵敏度（1..5）超出范围".to_string());
    }
    let flags = (if invert_dir { 0x01 } else { 0 }) | (if led_overlay { 0x02 } else { 0 });
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_TOUCH_CFG_SET,
        &[mode, flags, sensitivity],
        V3_TOUCH_CFG_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_touch_bar_reply(&pkt.payload)
}

pub fn parse_keymap_layer_reply(p: &[u8]) -> Result<(u8, u8, u8, bool, Vec<u16>), String> {
    if p.len() < 6 || p[0] != V3_OK || p[1] != 0 {
        let code = p.first().copied().unwrap_or(255);
        return Err(format!("读取键位层失败：{}", v3_status_message(code)));
    }
    let layer = p[2];
    let rows = p[3];
    let cols = p[4];
    let customized = p[5] != 0;
    let cell_count = (rows as usize) * (cols as usize);
    if p.len() < 6 + cell_count * 2 {
        return Err("键位层响应长度不完整".to_string());
    }
    let mut codes = Vec::with_capacity(cell_count);
    for i in 0..cell_count {
        let off = 6 + i * 2;
        codes.push(u16::from_le_bytes([p[off], p[off + 1]]));
    }
    Ok((layer, rows, cols, customized, codes))
}

pub fn read_keymap_all(target: Option<ConnectionTarget>) -> Result<V3KeymapSnapshot, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let timeout = Duration::from_millis(1400);
    let mut layers = Vec::with_capacity(4);
    let mut rows = 6u8;
    let mut cols = 16u8;
    let mut customized = false;
    for l in 0u8..4u8 {
        let pkt = session.exchange_v3(V3_KEYMAP_OP, &[0, l], V3_KEYMAP_REPLY, timeout)?;
        let (_rl, r, c, cust, codes) = parse_keymap_layer_reply(&pkt.payload)?;
        rows = r;
        cols = c;
        customized = cust;
        layers.push(codes);
    }
    Ok(V3KeymapSnapshot {
        rows,
        cols,
        customized,
        layers,
    })
}

pub fn set_keymap_key(
    target: Option<ConnectionTarget>,
    layer: u8,
    row: u8,
    col: u8,
    keycode: u16,
) -> Result<u16, String> {
    if layer >= 4 || row >= 6 || col >= 16 {
        return Err("层/行/列索引超出 4×6×16 范围".to_string());
    }
    let le = keycode.to_le_bytes();
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_KEYMAP_OP,
        &[1, layer, row, col, le[0], le[1]],
        V3_KEYMAP_REPLY,
        Duration::from_millis(1500),
    )?;
    let p = &pkt.payload;
    if p.len() < 7 || p[0] != V3_OK {
        let code = p.first().copied().unwrap_or(255);
        return Err(format!("写入键位失败：{}", v3_status_message(code)));
    }
    Ok(u16::from_le_bytes([p[5], p[6]]))
}

pub fn set_keymap_layer_batch(
    target: Option<ConnectionTarget>,
    layer: u8,
    keycodes: &[u16],
) -> Result<(), String> {
    if layer >= 4 || keycodes.len() != 96 {
        return Err("整层写入需要层号 0..3 与完整 96 个键码".to_string());
    }
    let mut req = Vec::with_capacity(2 + 96 * 2);
    req.push(2);
    req.push(layer);
    for &kc in keycodes {
        req.extend_from_slice(&kc.to_le_bytes());
    }
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(V3_KEYMAP_OP, &req, V3_KEYMAP_REPLY, Duration::from_millis(1800))?;
    if pkt.payload.first().copied() != Some(V3_OK) {
        let code = pkt.payload.first().copied().unwrap_or(255);
        return Err(format!("批量写入键位层失败：{}", v3_status_message(code)));
    }
    Ok(())
}

pub fn read_macros_all(target: Option<ConnectionTarget>) -> Result<V3MacrosSnapshot, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let timeout = Duration::from_millis(1200);
    let mut macros = Vec::with_capacity(16);
    let mut used_bytes = 0u16;
    let mut capacity_bytes = 512u16;
    for mid in 0u8..16u8 {
        let pkt = session.exchange_v3(V3_KEYMAP_OP, &[3, mid], V3_KEYMAP_REPLY, timeout)?;
        let p = &pkt.payload;
        if p.len() < 8 || p[0] != V3_OK || p[1] != 3 {
            let code = p.first().copied().unwrap_or(255);
            return Err(format!("读取宏 M{mid} 失败：{}", v3_status_message(code)));
        }
        used_bytes = u16::from_le_bytes([p[3], p[4]]);
        capacity_bytes = u16::from_le_bytes([p[5], p[6]]);
        let tlen = p[7] as usize;
        if p.len() < 8 + tlen {
            return Err("宏内容响应长度不完整".to_string());
        }
        macros.push(String::from_utf8_lossy(&p[8..8 + tlen]).to_string());
    }
    Ok(V3MacrosSnapshot {
        used_bytes,
        capacity_bytes,
        macros,
    })
}

pub fn set_macro_text(
    target: Option<ConnectionTarget>,
    macro_id: u8,
    text: &str,
) -> Result<V3MacrosSnapshot, String> {
    if macro_id >= 16 {
        return Err("宏槽位编号需在 0..15 之间".to_string());
    }
    let bytes = text.as_bytes();
    if bytes.len() > 128 {
        return Err("单条宏最长支持 128 个可见 ASCII 字符".to_string());
    }
    if bytes.iter().any(|&b| !(0x20..=0x7E).contains(&b)) {
        return Err("宏内容目前仅支持可见英文/数字/符号（ASCII 0x20..0x7E）".to_string());
    }
    let mut req = Vec::with_capacity(3 + bytes.len());
    req.push(4);
    req.push(macro_id);
    req.push(bytes.len() as u8);
    req.extend_from_slice(bytes);
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(V3_KEYMAP_OP, &req, V3_KEYMAP_REPLY, Duration::from_millis(1600))?;
    let p = &pkt.payload;
    if p.len() < 8 || p[0] != V3_OK {
        let code = p.first().copied().unwrap_or(255);
        return Err(format!(
            "保存宏 M{macro_id} 失败（可能超出 512 字节总容量）：{}",
            v3_status_message(code)
        ));
    }
    drop(session);
    read_macros_all(target)
}

pub fn reset_keymap(target: Option<ConnectionTarget>, reset_macros: bool) -> Result<(), String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_KEYMAP_OP,
        &[5, if reset_macros { 1 } else { 0 }],
        V3_KEYMAP_REPLY,
        Duration::from_millis(1600),
    )?;
    if pkt.payload.first().copied() != Some(V3_OK) {
        let code = pkt.payload.first().copied().unwrap_or(255);
        return Err(format!("恢复默认键位失败：{}", v3_status_message(code)));
    }
    Ok(())
}

pub fn reset_firmware_module(
    target: Option<ConnectionTarget>,
    module_id: u8,
) -> Result<(), String> {
    if module_id != 0xFF && !(1..=6).contains(&module_id) {
        return Err("无效的固件重置模块编号".to_string());
    }
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_RESET_MODULE,
        &[module_id],
        V3_RESET_MODULE_REPLY,
        Duration::from_millis(2500),
    )?;
    let p = &pkt.payload;
    if p.len() < 2 || p[0] != V3_OK {
        let code = p.first().copied().unwrap_or(255);
        return Err(format!("固件恢复出厂模块失败：{}", v3_status_message(code)));
    }
    Ok(())
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3WifiStatus {
    pub started: bool,
    pub ready: bool,
    pub connecting: bool,
    pub power_save: bool,
    pub profile_present: bool,
    pub web_running: bool,
    pub mqtt_connected: bool,
    pub mqtt_enabled: bool,
    pub channel: u8,
    pub rssi: Option<i8>,
    pub ip: Option<String>,
    pub disconnect_reason: u16,
    pub peer_ip: Option<String>,
    pub http_port: u16,
    pub ssid: String,
    pub mdns_host: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase", tag = "kind")]
pub enum WifiActionInput {
    Reconnect,
    Disconnect,
    SetCredentials { ssid: String, password: String },
    SetReceiverIp { ip: String },
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct V3NotifyConfig {
    pub web_enabled: bool,
    pub mqtt_enabled: bool,
    pub ha_discovery: bool,
    pub knob_haptic: bool,
    pub web_running: bool,
    pub mqtt_connected: bool,
    pub has_password: bool,
    pub storage_ready: bool,
    pub coredump_present: bool,
    pub http_port: u16,
    pub mqtt_uri: String,
    pub mqtt_topic: String,
    pub mqtt_user: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct V3NotifyConfigSaveInput {
    pub web_enabled: bool,
    pub mqtt_enabled: bool,
    pub ha_discovery: bool,
    pub knob_haptic: bool,
    pub http_port: u16,
    pub mqtt_uri: String,
    pub mqtt_topic: String,
    pub mqtt_user: String,
    /// `None` keeps existing password in NVS; `Some("")` clears it; `Some(pw)` replaces it.
    pub mqtt_pass: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct V3NotifyTriggerInput {
    pub effect: u8,
    pub r: u8,
    pub g: u8,
    pub b: u8,
    pub duration_ms: u16,
    pub knob_pulse: u8,
}

fn format_ipv4_opt(b: &[u8]) -> Option<String> {
    if b.len() < 4 || (b[0] == 0 && b[1] == 0 && b[2] == 0 && b[3] == 0) {
        None
    } else {
        Some(format!("{}.{}.{}.{}", b[0], b[1], b[2], b[3]))
    }
}

pub fn parse_wifi_reply(p: &[u8]) -> Result<V3WifiStatus, String> {
    if p.len() < 18 {
        return Err("WIFI_REPLY 响应长度不完整".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("Wi-Fi 请求失败：{}", v3_status_message(p[0])));
    }
    let flags = p[1];
    let channel = p[2];
    let rssi_raw = p[3] as i8;
    let rssi = if rssi_raw == 127 { None } else { Some(rssi_raw) };
    let ip = format_ipv4_opt(&p[4..8]);
    let disconnect_reason = u16::from_le_bytes([p[8], p[9]]);
    let peer_ip = format_ipv4_opt(&p[10..14]);
    let http_port = u16::from_le_bytes([p[14], p[15]]);
    let ssid_len = p[16] as usize;
    if 18 + ssid_len > p.len() {
        return Err("WIFI_REPLY SSID 长度越界".to_string());
    }
    let ssid = String::from_utf8_lossy(&p[17..17 + ssid_len]).to_string();
    let host_len_idx = 17 + ssid_len;
    let host_len = p[host_len_idx] as usize;
    if host_len_idx + 1 + host_len > p.len() {
        return Err("WIFI_REPLY 主机名长度越界".to_string());
    }
    let mdns_host = String::from_utf8_lossy(&p[host_len_idx + 1..host_len_idx + 1 + host_len]).to_string();

    Ok(V3WifiStatus {
        started: (flags & (1 << 0)) != 0,
        ready: (flags & (1 << 1)) != 0,
        connecting: (flags & (1 << 2)) != 0,
        power_save: (flags & (1 << 3)) != 0,
        profile_present: (flags & (1 << 4)) != 0,
        web_running: (flags & (1 << 5)) != 0,
        mqtt_connected: (flags & (1 << 6)) != 0,
        mqtt_enabled: (flags & (1 << 7)) != 0,
        channel,
        rssi,
        ip,
        disconnect_reason,
        peer_ip,
        http_port: if http_port == 0 { 80 } else { http_port },
        ssid,
        mdns_host,
    })
}

pub fn read_wifi_status(target: Option<ConnectionTarget>) -> Result<V3WifiStatus, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(V3_WIFI_GET, &[], V3_WIFI_REPLY, Duration::from_millis(1500))?;
    parse_wifi_reply(&pkt.payload)
}

pub fn execute_wifi_action(
    target: Option<ConnectionTarget>,
    action: WifiActionInput,
) -> Result<V3WifiStatus, String> {
    let mut payload = Vec::new();
    match action {
        WifiActionInput::Reconnect => payload.push(0),
        WifiActionInput::Disconnect => payload.push(1),
        WifiActionInput::SetCredentials { ssid, password } => {
            let sb = ssid.trim().as_bytes();
            let pb = password.as_bytes();
            if sb.is_empty() || sb.len() > 32 {
                return Err("Wi-Fi 名称（SSID）长度需为 1～32 字节".to_string());
            }
            if !pb.is_empty() && (pb.len() < 8 || pb.len() > 63) {
                return Err("Wi-Fi 密码需为空（开放网络）或 8～63 字节".to_string());
            }
            payload.push(2);
            payload.push(sb.len() as u8);
            payload.extend_from_slice(sb);
            payload.push(pb.len() as u8);
            payload.extend_from_slice(pb);
        }
        WifiActionInput::SetReceiverIp { ip } => {
            let parsed: std::net::Ipv4Addr = ip
                .trim()
                .parse()
                .map_err(|_| "请输入有效的 IPv4 地址（如 192.168.1.50）".to_string())?;
            payload.push(3);
            payload.extend_from_slice(&parsed.octets());
        }
    }
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_WIFI_SET,
        &payload,
        V3_WIFI_REPLY,
        Duration::from_millis(3000),
    )?;
    parse_wifi_reply(&pkt.payload)
}

pub fn parse_notify_cfg_reply(p: &[u8]) -> Result<V3NotifyConfig, String> {
    if p.len() < 9 {
        return Err("NOTIFY_CFG_REPLY 响应长度不完整".to_string());
    }
    if p[0] != V3_OK {
        return Err(format!("通知/MQTT 配置操作失败：{}", v3_status_message(p[0])));
    }
    let cfg_flags = p[2];
    let rt_flags = p[3];
    let http_port = u16::from_le_bytes([p[4], p[5]]);
    let mut pos = 6usize;

    let read_str = |buf: &[u8], idx: &mut usize| -> Result<String, String> {
        if *idx >= buf.len() {
            return Err("NOTIFY_CFG_REPLY 字段截断".to_string());
        }
        let len = buf[*idx] as usize;
        *idx += 1;
        if *idx + len > buf.len() {
            return Err("NOTIFY_CFG_REPLY 字符串越界".to_string());
        }
        let s = String::from_utf8_lossy(&buf[*idx..*idx + len]).to_string();
        *idx += len;
        Ok(s)
    };

    let mqtt_uri = read_str(p, &mut pos)?;
    let mqtt_topic = read_str(p, &mut pos)?;
    let mqtt_user = read_str(p, &mut pos)?;

    Ok(V3NotifyConfig {
        web_enabled: (cfg_flags & (1 << 0)) != 0,
        mqtt_enabled: (cfg_flags & (1 << 1)) != 0,
        ha_discovery: (cfg_flags & (1 << 2)) != 0,
        knob_haptic: (cfg_flags & (1 << 3)) != 0,
        web_running: (rt_flags & (1 << 0)) != 0,
        mqtt_connected: (rt_flags & (1 << 1)) != 0,
        has_password: (rt_flags & (1 << 2)) != 0,
        storage_ready: (rt_flags & (1 << 3)) != 0,
        coredump_present: (rt_flags & (1 << 4)) != 0,
        http_port: if http_port == 0 { 80 } else { http_port },
        mqtt_uri,
        mqtt_topic,
        mqtt_user,
    })
}

pub fn read_notify_config(target: Option<ConnectionTarget>) -> Result<V3NotifyConfig, String> {
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_NOTIFY_CFG_GET,
        &[],
        V3_NOTIFY_CFG_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_notify_cfg_reply(&pkt.payload)
}

pub fn save_notify_config(
    target: Option<ConnectionTarget>,
    input: V3NotifyConfigSaveInput,
) -> Result<V3NotifyConfig, String> {
    let uri_b = input.mqtt_uri.trim().as_bytes();
    let topic_b = input.mqtt_topic.trim().as_bytes();
    let user_b = input.mqtt_user.trim().as_bytes();
    if uri_b.len() > 96 {
        return Err("MQTT Broker URI 最长 96 字节（如 mqtt://192.168.1.10:1883）".to_string());
    }
    if topic_b.len() > 40 {
        return Err("MQTT 主题前缀最长 40 字节（如 lx/keyboard）".to_string());
    }
    if user_b.len() > 32 {
        return Err("MQTT 用户名最长 32 字节".to_string());
    }
    if let Some(ref pw) = input.mqtt_pass {
        if pw.as_bytes().len() > 48 {
            return Err("MQTT 密码最长 48 字节".to_string());
        }
    }
    let port = if input.http_port == 0 { 80 } else { input.http_port };
    let flags = (if input.web_enabled { 1 << 0 } else { 0 })
        | (if input.mqtt_enabled { 1 << 1 } else { 0 })
        | (if input.ha_discovery { 1 << 2 } else { 0 })
        | (if input.knob_haptic { 1 << 3 } else { 0 });

    let mut payload = Vec::with_capacity(12 + uri_b.len() + topic_b.len() + user_b.len() + 48);
    payload.push(0);
    payload.push(flags);
    payload.extend_from_slice(&port.to_le_bytes());
    payload.push(uri_b.len() as u8);
    payload.extend_from_slice(uri_b);
    payload.push(topic_b.len() as u8);
    payload.extend_from_slice(topic_b);
    payload.push(user_b.len() as u8);
    payload.extend_from_slice(user_b);
    match input.mqtt_pass {
        None => payload.push(0xFF),
        Some(pw) => {
            let pb = pw.as_bytes();
            payload.push(pb.len() as u8);
            payload.extend_from_slice(pb);
        }
    }

    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_NOTIFY_CFG_SET,
        &payload,
        V3_NOTIFY_CFG_REPLY,
        Duration::from_millis(2000),
    )?;
    parse_notify_cfg_reply(&pkt.payload)
}

pub fn trigger_notify(
    target: Option<ConnectionTarget>,
    input: V3NotifyTriggerInput,
) -> Result<V3NotifyConfig, String> {
    let effect = input.effect.min(3);
    let dur_ds = ((input.duration_ms.clamp(200, 10000) + 50) / 100).clamp(2, 100) as u8;
    let pulse = input.knob_pulse.min(3);
    let payload = [1, effect, input.r, input.g, input.b, dur_ds, pulse];
    let mut session = ResolvedSession::open(target.as_ref())?;
    let pkt = session.exchange_v3(
        V3_NOTIFY_CFG_SET,
        &payload,
        V3_NOTIFY_CFG_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_notify_cfg_reply(&pkt.payload)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_v3_info_status_and_battery_payloads() {
        let mut info_buf = vec![
            0, 0, 1, 1, 3, 0, // status, role=keyboard, hw=V1, flavor=modded, v3.0
            0xFF, 0x03, 0, 0, // caps = bits 0..9
            0x11, 0x22, 0x33, 0x44, 0x55, 0x66, // mac
            234, 0, // max_payload
            12, // ver len
        ];
        info_buf.extend_from_slice(b"1.0.2-modded");
        let info = parse_info_reply(&info_buf).expect("parse info");
        assert_eq!(info.v3_major, 3);
        assert!(info.capabilities.sle);
        assert!(info.capabilities.voice);
        assert!(!info.capabilities.hot_switch);
        assert!(info.flavor_label.contains("Nova"));
        assert_eq!(info.mac, "11:22:33:44:55:66");
        assert_eq!(info.fw_version, "1.0.2-modded");

        // Pure edition: voice=0 (bit6 clear), bits 10..15 set (knob, hot_switch, diag_log, nkro_eager, via_raw, typing_hud)
        let pure_caps: u32 = ((1 << 16) - 1) & !(1 << 6);
        let mut pure_buf = vec![
            0, 0, 1, 1, 3, 0,
            (pure_caps & 0xFF) as u8,
            ((pure_caps >> 8) & 0xFF) as u8,
            0,
            0,
            0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF,
            234, 0,
            11,
        ];
        pure_buf.extend_from_slice(b"v1.0.6_Pure");
        let pure_info = parse_info_reply(&pure_buf).expect("parse pure info");
        assert!(pure_info.capabilities.knob_ctrl);
        assert!(pure_info.capabilities.hot_switch);
        assert!(pure_info.capabilities.diag_log);
        assert!(pure_info.capabilities.nkro_eager);
        assert!(pure_info.capabilities.via_raw);
        assert!(pure_info.capabilities.typing_hud);
        assert!(!pure_info.capabilities.voice);
        assert!(pure_info.flavor_label.contains("Pure"));

        let icfg = parse_input_cfg_reply(&[0, 1, 1, 1]).expect("parse input cfg");
        assert!(icfg.eager_press && icfg.nkro_enabled && icfg.via_raw_hid);

        // Origin edition: flavor=0
        let mut orig_buf = info_buf.clone();
        orig_buf[2] = 0;
        orig_buf[3] = 0;
        let orig_info = parse_info_reply(&orig_buf).expect("parse origin info");
        assert!(orig_info.flavor_label.contains("Origin"));

        let status_buf = [0, 1, 1, 3, 3, 0, 0b0101, 0b1000_0011, 2, 1, 100, 0, 0, 0, 1, 0b0010];
        let st = parse_status_reply(&status_buf).expect("parse status");
        assert_eq!(st.active_input, 1);
        assert_eq!(st.active_usb_policy, 3);
        assert!(st.active_usb_policy_label.contains("自动检测"));
        assert!(st.usb_mounted && !st.usb_hid_enabled && st.usb_cdc_active);
        assert!(st.ble_connected && st.ble_encrypted);
        assert!(st.keypad_attached);
        assert!(st.pseudo_off_standby && !st.lights_off_dark);
        assert_eq!(st.ble_active_slot, 2);

        /* Invalid battery sample must produce None instead of 0%. */
        let invalid_batt = [0, 0, 0xFF, 0xFF, 1, 1, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0];
        let b_bad = parse_battery_reply(&invalid_batt).expect("parse invalid battery");
        assert!(!b_bad.valid);
        assert_eq!(b_bad.percent, None);
        assert_eq!(b_bad.charging, None);
        assert!(b_bad.estimated);

        let tb = parse_touch_bar_reply(&[0, 1, 2, 0x03, 4, 0x09]).expect("parse touch bar");
        assert!(tb.hw_supported && tb.mode == 2 && tb.invert_dir && tb.led_overlay && tb.sensitivity == 4 && tb.live_pad_mask == 0x09);

        let mut km_buf = vec![0, 0, 1, 6, 16, 1];
        for i in 0u16..96u16 {
            km_buf.extend_from_slice(&(0x0100u16 + i).to_le_bytes());
        }
        let (layer, rows, cols, cust, codes) = parse_keymap_layer_reply(&km_buf).expect("parse keymap layer");
        assert_eq!((layer, rows, cols, cust, codes.len()), (1, 6, 16, true, 96));
        assert_eq!(codes[0], 0x0100);
        assert_eq!(codes[95], 0x015F);

        let mut wifi_buf = vec![
            0, 0b0111_0011, 6, (-52i8) as u8,
            192, 168, 1, 206, 0, 0, 0, 0, 0, 0, 80, 0, 4,
        ];
        wifi_buf.extend_from_slice(b"Home");
        wifi_buf.push(17);
        wifi_buf.extend_from_slice(b"lx-keyboard.local");
        let w = parse_wifi_reply(&wifi_buf).expect("parse wifi reply");
        assert!(w.started && w.ready && w.web_running && w.mqtt_connected);
        assert_eq!(w.rssi, Some(-52));
        assert_eq!(w.ip.as_deref(), Some("192.168.1.206"));
        assert_eq!(w.ssid, "Home");
        assert_eq!(w.mdns_host, "lx-keyboard.local");

        let mut ntf_buf = vec![0, 0, 0b1111, 0b01111, 80, 0, 23];
        ntf_buf.extend_from_slice(b"mqtt://192.168.1.2:1883");
        ntf_buf.push(11);
        ntf_buf.extend_from_slice(b"lx/keyboard");
        ntf_buf.push(4);
        ntf_buf.extend_from_slice(b"user");
        let ncfg = parse_notify_cfg_reply(&ntf_buf).expect("parse notify cfg");
        assert!(ncfg.web_enabled && ncfg.mqtt_enabled && ncfg.ha_discovery && ncfg.knob_haptic);
        assert!(ncfg.web_running && ncfg.mqtt_connected && ncfg.has_password && ncfg.storage_ready);
        assert_eq!(ncfg.mqtt_uri, "mqtt://192.168.1.2:1883");
        assert_eq!(ncfg.mqtt_topic, "lx/keyboard");
        assert_eq!(ncfg.mqtt_user, "user");
    }
}
