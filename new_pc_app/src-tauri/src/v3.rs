//! LX v3 device overview, runtime status, cached battery, mode/USB policy, and BLE management.

use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::ble_v3::{
    list_connected_ble_devices, resolve_ble_device, BleDeviceInfo, BleOpenError, BleV3Session,
};
use crate::device::{list_usb_devices, resolve_keyboard_usb, UsbDevice, UsbDeviceInfo};
use crate::protocol::{
    v3_status_message, Packet, V3_ACCEPTED_REBOOT, V3_BATTERY_GET, V3_BATTERY_REPLY,
    V3_BLE_ACTION, V3_BLE_ACTION_REPLY, V3_BLE_STATUS_GET, V3_BLE_STATUS_REPLY, V3_INFO_GET,
    V3_INFO_REPLY, V3_MODE_REPLY, V3_MODE_SET, V3_OK, V3_STATUS_GET, V3_STATUS_REPLY,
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
    let max_payload = u16::from_le_bytes([p[16], p[17]]);
    let fw_version = String::from_utf8_lossy(&p[19..19 + ver_len]).to_string();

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
        flavor_label: if p[3] == 1 { "ModdedVersion".to_string() } else { "Original".to_string() },
        v3_major: p[4],
        v3_minor: p[5],
        capabilities: CapabilityFlags::from_bits(caps),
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
        assert_eq!(info.mac, "11:22:33:44:55:66");
        assert_eq!(info.fw_version, "1.0.2-modded");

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
    }
}
