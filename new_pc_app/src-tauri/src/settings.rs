//! Custom keys (18/19), Power policy (22/23), and 7-slot Battery LED Palette (CONTROL op 36/37, 来自清秋)
//! read/save with readback verification over USB CDC.

use std::time::Duration;

use serde::{Deserialize, Serialize};

use crate::device::{is_device_present, resolve_keyboard_usb, UsbDevice};
use crate::protocol::{
    KIND_CONTROL, KIND_CONTROL_REPLY, KIND_CUSTOM_KEYS, KIND_CUSTOM_KEYS_REPLY, KIND_POWER,
    KIND_POWER_REPLY,
};

const VALID_CUSTOM_ACTIONS: [u8; 11] = [
    0x46, 0x47, 0x48, 0x49, 0x4A, 0x4B, 0x4C, 0x4D, 0x4E, 0x00, 0x01,
];

const LIGHTS_MAX_S: u32 = 12 * 3600;
const SHUTDOWN_MAX_S: u32 = 24 * 3600;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct CustomKeysState {
    pub left_action: u8,
    pub right_action: u8,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct PowerSettingsState {
    pub lights_off_seconds: u32,
    pub shutdown_seconds: u32,
    pub low_battery_percent: u8,
}

pub const BATTERY_PALETTE_SLOTS: usize = 7;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct BatteryPaletteState {
    /// 7 slots of `[r, g, b]` (`0..=255`):
    /// 0: >=80%, 1: >=60%, 2: >=40%, 3: >=20%, 4: >=10%, 5: 没电色, 6: 充电中
    pub slots: Vec<[u8; 3]>,
}

fn validate_custom_keys(left: u8, right: u8) -> Result<(), String> {
    if !VALID_CUSTOM_ACTIONS.contains(&left) || !VALID_CUSTOM_ACTIONS.contains(&right) {
        return Err("请选择两个有效的自定义按键功能。".to_string());
    }
    Ok(())
}

fn parse_custom_keys_reply(p: &[u8], expected_op: u8) -> Result<CustomKeysState, String> {
    if p.len() != 6 || p[0] != 1 || p[1] != expected_op {
        return Err("自定义按键响应格式不正确。".to_string());
    }
    let rc = u16::from_le_bytes([p[2], p[3]]);
    if rc != 0 {
        return Err(format!("键盘未接受自定义按键设置（0x{rc:04x}）。"));
    }
    validate_custom_keys(p[4], p[5])?;
    Ok(CustomKeysState {
        left_action: p[4],
        right_action: p[5],
    })
}

pub fn read_custom_keys(port: Option<String>) -> Result<CustomKeysState, String> {
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    let mut dev = UsbDevice::open(&candidate.port)?;
    let pkt = dev.exchange_v2(
        KIND_CUSTOM_KEYS,
        &[1, 0],
        KIND_CUSTOM_KEYS_REPLY,
        Duration::from_millis(1500),
    )?;
    parse_custom_keys_reply(&pkt.payload, 0)
}

pub fn save_custom_keys(
    port: Option<String>,
    desired: CustomKeysState,
) -> Result<CustomKeysState, String> {
    validate_custom_keys(desired.left_action, desired.right_action)?;
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    if !is_device_present(&candidate) {
        return Err("目标键盘已断开，请重新读取。".to_string());
    }
    let mut dev = UsbDevice::open(&candidate.port)?;
    let timeout = Duration::from_millis(1500);
    let cur_pkt = dev.exchange_v2(KIND_CUSTOM_KEYS, &[1, 0], KIND_CUSTOM_KEYS_REPLY, timeout)?;
    let current = parse_custom_keys_reply(&cur_pkt.payload, 0)?;

    if current != desired {
        if !is_device_present(&candidate) {
            return Err("目标键盘连接已变化，请重新读取。".to_string());
        }
        let set_pkt = dev.exchange_v2(
            KIND_CUSTOM_KEYS,
            &[1, 1, desired.left_action, desired.right_action],
            KIND_CUSTOM_KEYS_REPLY,
            timeout,
        )?;
        let ack = parse_custom_keys_reply(&set_pkt.payload, 1)?;
        let verify_pkt = dev.exchange_v2(KIND_CUSTOM_KEYS, &[1, 0], KIND_CUSTOM_KEYS_REPLY, timeout)?;
        let verified = parse_custom_keys_reply(&verify_pkt.payload, 0)?;
        if ack != desired || verified != desired || !is_device_present(&candidate) {
            return Err("自定义按键保存后回读校验不一致，请重新读取。".to_string());
        }
        return Ok(verified);
    }

    Ok(current)
}

pub fn validate_power_settings(s: &PowerSettingsState) -> Result<(), String> {
    if s.lights_off_seconds != 0 && !(1..=LIGHTS_MAX_S).contains(&s.lights_off_seconds) {
        return Err("空闲熄灯时间需在 1 秒到 12 小时之间（0 表示关闭）。".to_string());
    }
    if s.shutdown_seconds != 0 && !(1..=SHUTDOWN_MAX_S).contains(&s.shutdown_seconds) {
        return Err("自动关机时间需在 1 秒到 24 小时之间（0 表示关闭）。".to_string());
    }
    if s.lights_off_seconds != 0
        && s.shutdown_seconds != 0
        && s.shutdown_seconds < s.lights_off_seconds
    {
        return Err("自动关机时间不能早于空闲熄灯时间。".to_string());
    }
    if s.low_battery_percent > 100 {
        return Err("低电量关灯百分比需在 0%～100% 之间。".to_string());
    }
    Ok(())
}

fn parse_power_reply(p: &[u8], expected_op: u8) -> Result<PowerSettingsState, String> {
    if p.len() != 13 || p[0] != 1 || p[1] != expected_op {
        return Err("电源策略响应格式不正确。".to_string());
    }
    let rc = u16::from_le_bytes([p[2], p[3]]);
    if rc != 0 {
        return Err(format!("键盘未接受电源策略设置（0x{rc:04x}）。"));
    }
    let state = PowerSettingsState {
        lights_off_seconds: u32::from_le_bytes([p[4], p[5], p[6], p[7]]),
        shutdown_seconds: u32::from_le_bytes([p[8], p[9], p[10], p[11]]),
        low_battery_percent: p[12],
    };
    validate_power_settings(&state)?;
    Ok(state)
}

pub fn read_power_settings(port: Option<String>) -> Result<PowerSettingsState, String> {
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    let mut dev = UsbDevice::open(&candidate.port)?;
    let pkt = dev.exchange_v2(KIND_POWER, &[1, 0], KIND_POWER_REPLY, Duration::from_millis(1500))?;
    parse_power_reply(&pkt.payload, 0)
}

pub fn save_power_settings(
    port: Option<String>,
    desired: PowerSettingsState,
) -> Result<PowerSettingsState, String> {
    validate_power_settings(&desired)?;
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    if !is_device_present(&candidate) {
        return Err("目标键盘已断开，请重新读取。".to_string());
    }
    let mut dev = UsbDevice::open(&candidate.port)?;
    let timeout = Duration::from_millis(1500);
    let cur_pkt = dev.exchange_v2(KIND_POWER, &[1, 0], KIND_POWER_REPLY, timeout)?;
    let current = parse_power_reply(&cur_pkt.payload, 0)?;

    if current != desired {
        if !is_device_present(&candidate) {
            return Err("目标键盘连接已变化，请重新读取。".to_string());
        }
        let mut req = Vec::with_capacity(11);
        req.push(1);
        req.push(1);
        req.extend_from_slice(&desired.lights_off_seconds.to_le_bytes());
        req.extend_from_slice(&desired.shutdown_seconds.to_le_bytes());
        req.push(desired.low_battery_percent);

        let set_pkt = dev.exchange_v2(KIND_POWER, &req, KIND_POWER_REPLY, timeout)?;
        let ack = parse_power_reply(&set_pkt.payload, 1)?;
        let verify_pkt = dev.exchange_v2(KIND_POWER, &[1, 0], KIND_POWER_REPLY, timeout)?;
        let verified = parse_power_reply(&verify_pkt.payload, 0)?;
        if ack != desired || verified != desired || !is_device_present(&candidate) {
            return Err("电源策略保存后回读校验不一致，请重新读取。".to_string());
        }
        return Ok(verified);
    }

    Ok(current)
}

pub fn parse_battery_palette_chunk(payload: &[u8], expected_first: u8) -> Result<[[u8; 3]; 3], String> {
    if payload.len() != 10 || payload[0] != expected_first {
        return Err(
            "当前键盘固件暂不支持 7 色电量条调色板（op 36/37），请烧录最新固件后再试。".to_string(),
        );
    }
    // When `expected_first == 6`, slots 7 and 8 are out of range and zero-padded by `link_control.c`.
    // Checking zero-padding guarantees an older firmware's 10-byte MAC reply cannot masquerade as op 37.
    if expected_first == 6 && payload[4..10] != [0, 0, 0, 0, 0, 0] {
        return Err(
            "当前键盘固件暂不支持 7 色电量条调色板（op 36/37），请烧录最新固件后再试。".to_string(),
        );
    }
    Ok([
        [payload[1], payload[2], payload[3]],
        [payload[4], payload[5], payload[6]],
        [payload[7], payload[8], payload[9]],
    ])
}

fn read_palette_from_device(dev: &mut UsbDevice, timeout: Duration) -> Result<BatteryPaletteState, String> {
    let mut slots = Vec::with_capacity(BATTERY_PALETTE_SLOTS);
    for first in [0u8, 3u8, 6u8] {
        let pkt = dev.exchange_v2(KIND_CONTROL, &[37, first], KIND_CONTROL_REPLY, timeout)?;
        let triple = parse_battery_palette_chunk(&pkt.payload, first)?;
        for (k, rgb) in triple.into_iter().enumerate() {
            if (first as usize) + k < BATTERY_PALETTE_SLOTS {
                slots.push(rgb);
            }
        }
    }
    Ok(BatteryPaletteState { slots })
}

pub fn read_battery_palette(port: Option<String>) -> Result<BatteryPaletteState, String> {
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    let mut dev = UsbDevice::open(&candidate.port)?;
    read_palette_from_device(&mut dev, Duration::from_millis(1200))
}

pub fn save_battery_palette(
    port: Option<String>,
    desired: BatteryPaletteState,
) -> Result<BatteryPaletteState, String> {
    if desired.slots.len() != BATTERY_PALETTE_SLOTS {
        return Err(format!(
            "电量条调色板必须包含 {BATTERY_PALETTE_SLOTS} 个槽位。"
        ));
    }
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    if !is_device_present(&candidate) {
        return Err("目标键盘已断开，请重新扫描设备。".to_string());
    }
    let mut dev = UsbDevice::open(&candidate.port)?;
    let timeout = Duration::from_millis(1200);
    let current = read_palette_from_device(&mut dev, timeout)?;

    if current != desired {
        for (slot, rgb) in desired.slots.iter().enumerate() {
            if current.slots.get(slot) == Some(rgb) {
                continue;
            }
            if !is_device_present(&candidate) {
                return Err("目标键盘连接已变化，请重新读取。".to_string());
            }
            let req = [36u8, slot as u8, rgb[0], rgb[1], rgb[2]];
            let reply = dev.exchange_v2(KIND_CONTROL, &req, KIND_CONTROL_REPLY, timeout)?;
            if reply.payload.len() < 2 {
                return Err("写入电量条颜色响应格式不正确。".to_string());
            }
            let rc = u16::from_le_bytes([reply.payload[0], reply.payload[1]]);
            if rc != 0 {
                return Err(format!("键盘拒绝电量条调色板写入（0x{rc:04x}）。"));
            }
        }
        let verified = read_palette_from_device(&mut dev, timeout)?;
        if verified != desired || !is_device_present(&candidate) {
            return Err("电量条颜色保存后回读校验不一致，请重新读取。".to_string());
        }
        return Ok(verified);
    }

    Ok(current)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn validates_power_ranges_and_order() {
        assert!(validate_power_settings(&PowerSettingsState {
            lights_off_seconds: 0,
            shutdown_seconds: 0,
            low_battery_percent: 0,
        })
        .is_ok());
        assert!(validate_power_settings(&PowerSettingsState {
            lights_off_seconds: 300,
            shutdown_seconds: 120,
            low_battery_percent: 20,
        })
        .is_err());
        assert!(validate_power_settings(&PowerSettingsState {
            lights_off_seconds: 180,
            shutdown_seconds: 1800,
            low_battery_percent: 105,
        })
        .is_err());
    }

    #[test]
    fn parses_battery_palette_chunks_and_rejects_legacy_mac_replies() {
        let chunk0 = [0u8, 0x00, 0x29, 0x00, 0x29, 0x29, 0x00, 0x00, 0x00, 0x29];
        let parsed0 = parse_battery_palette_chunk(&chunk0, 0).expect("valid chunk 0");
        assert_eq!(parsed0[0], [0x00, 0x29, 0x00]);
        assert_eq!(parsed0[1], [0x29, 0x29, 0x00]);

        let chunk6 = [6u8, 0x00, 0x29, 0x00, 0, 0, 0, 0, 0, 0];
        let parsed6 = parse_battery_palette_chunk(&chunk6, 6).expect("valid chunk 6");
        assert_eq!(parsed6[0], [0x00, 0x29, 0x00]);

        // Legacy firmware without op 37 returns `[rc_lo=0x02, rc_hi=0x01, mode, target_pc, mac0..5]`
        let legacy_reply = [0x02u8, 0x01, 0x00, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF];
        assert!(parse_battery_palette_chunk(&legacy_reply, 0).is_err());
        let forged_chunk6_with_mac = [6u8, 0x00, 0x29, 0x00, 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF];
        assert!(parse_battery_palette_chunk(&forged_chunk6_with_mac, 6).is_err());
    }
}
