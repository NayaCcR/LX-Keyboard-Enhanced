//! Keyboard lighting read & save with read-back verification over product USB (LIGHTING 20 / 21).
//! Matches `pc_app/lighting.py` and `keyboard/components/protocol/LIGHTING.md`.

use std::time::{Duration, SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::device::{is_device_present, resolve_keyboard_usb, UsbDevice};
use crate::protocol::{KIND_LIGHTING, KIND_LIGHTING_REPLY};

pub const MODE_LABELS: [&str; 19] = [
    "常亮",
    "呼吸",
    "律动",
    "旧闪烁效果",
    "旧渐变效果",
    "关闭装饰灯",
    "彩虹·流动",
    "彩虹·漂移",
    "彩虹·擦除",
    "音乐律动",
    "音乐涟漪",
    "彩虹涟漪",
    "区域涟漪",
    "频谱·渐进",
    "频谱·翻转",
    "按键余晖",
    "按键涟漪",
    "按键激光",
    "糖果霓虹",
];

pub const AVAILABLE_MODES: [u8; 17] = [0, 1, 2, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 17, 18, 5];

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct LightingEffect {
    pub mode: u8,
    pub hue: u8,
    pub saturation: u8,
    pub value: u8,
    pub speed: u8,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct KeyboardLightingState {
    pub port: String,
    pub serial: String,
    pub low_voltage_protection: bool,
    pub mode: u8,
    pub mode_label: String,
    pub hue: u8,
    pub saturation: u8,
    pub value: u8,
    pub brightness_percent: u8,
    pub speed: u8,
    pub period_ms: u32,
    pub hex_color: String,
    pub read_at_ms: u64,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct SaveLightingInput {
    pub mode: u8,
    pub hue: u8,
    pub saturation: u8,
    pub value: u8,
    pub speed: u8,
    pub low_voltage_protection: bool,
}

pub fn parse_low_voltage_reply(payload: &[u8], expected_op: u8) -> Result<bool, String> {
    if payload.len() != 5 || payload[0] != 1 || payload[1] != expected_op || payload[4] > 1 {
        return Err("灯光低电压保护响应格式不正确。".to_string());
    }
    let result = u16::from_le_bytes([payload[2], payload[3]]);
    if result != 0 {
        return Err(format!(
            "键盘未接受低电压保护操作（0x{result:04x}），请结束当前配置操作后重试。"
        ));
    }
    Ok(payload[4] == 1)
}

pub fn parse_effect_reply(payload: &[u8], expected_op: u8) -> Result<LightingEffect, String> {
    if payload.len() != 9 || payload[0] != 1 || payload[1] != expected_op {
        return Err("灯效响应格式不正确，请确认固件已更新。".to_string());
    }
    let result = u16::from_le_bytes([payload[2], payload[3]]);
    if result != 0 {
        return Err(format!("键盘未接受灯效操作（0x{result:04x}）。"));
    }
    let mode = payload[4];
    let hue = payload[5];
    let saturation = payload[6];
    let value = payload[7];
    let speed = payload[8];
    if (mode as usize) >= MODE_LABELS.len() || !(1..=100).contains(&speed) {
        return Err("键盘返回的灯效参数超出有效范围。".to_string());
    }
    Ok(LightingEffect {
        mode,
        hue,
        saturation,
        value,
        speed,
    })
}

/// Convert HSV (H: 0..255, S: 0..255, V: 1.0) to `#RRGGBB`, matching `pc_app/lighting.py`.
pub fn hsv_to_hex(hue: u8, saturation: u8) -> String {
    let h = (hue as f64) / 255.0;
    let s = (saturation as f64) / 255.0;
    let (r, g, b) = if s == 0.0 {
        (1.0, 1.0, 1.0)
    } else {
        let sector = (h * 6.0).floor();
        let f = h * 6.0 - sector;
        let p = 1.0 - s;
        let q = 1.0 - s * f;
        let t = 1.0 - s * (1.0 - f);
        match (sector as i32).rem_euclid(6) {
            0 => (1.0, t, p),
            1 => (q, 1.0, p),
            2 => (p, 1.0, t),
            3 => (p, q, 1.0),
            4 => (t, p, 1.0),
            _ => (1.0, p, q),
        }
    };
    let to_u8 = |v: f64| (v * 255.0).round().clamp(0.0, 255.0) as u8;
    format!("#{:02X}{:02X}{:02X}", to_u8(r), to_u8(g), to_u8(b))
}

fn build_state(port: String, serial: String, protection: bool, effect: LightingEffect) -> KeyboardLightingState {
    let brightness_percent = ((effect.value as f64) * 100.0 / 255.0).round() as u8;
    let period_ms = 6000u32.saturating_sub((effect.speed as u32) * 50);
    let read_at_ms = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0);
    KeyboardLightingState {
        port,
        serial,
        low_voltage_protection: protection,
        mode: effect.mode,
        mode_label: MODE_LABELS[effect.mode as usize].to_string(),
        hue: effect.hue,
        saturation: effect.saturation,
        value: effect.value,
        brightness_percent,
        speed: effect.speed,
        period_ms,
        hex_color: hsv_to_hex(effect.hue, effect.saturation),
        read_at_ms,
    }
}

pub fn read_keyboard_lighting(port: Option<String>) -> Result<KeyboardLightingState, String> {
    let candidate = resolve_keyboard_usb(port.as_deref())?;
    if !is_device_present(&candidate) {
        return Err("目标键盘已断开，请重新扫描设备。".to_string());
    }

    let mut device = UsbDevice::open(&candidate.port)?;
    let timeout = Duration::from_millis(1500);

    let policy_reply = device
        .exchange_v2(KIND_LIGHTING, &[1, 0], KIND_LIGHTING_REPLY, timeout)
        .map_err(|_| "键盘未响应低电压保护查询，请确认已升级支持灯光协议的固件。".to_string())?;
    let protection = parse_low_voltage_reply(&policy_reply.payload, 0)?;

    let effect_reply = device
        .exchange_v2(KIND_LIGHTING, &[1, 2], KIND_LIGHTING_REPLY, timeout)
        .map_err(|_| "键盘未响应灯效查询，请确认已升级支持调色和灯效的固件。".to_string())?;
    let effect = parse_effect_reply(&effect_reply.payload, 2)?;

    Ok(build_state(candidate.port, candidate.serial, protection, effect))
}

pub fn save_keyboard_lighting(
    port: Option<String>,
    input: SaveLightingInput,
) -> Result<KeyboardLightingState, String> {
    if !AVAILABLE_MODES.contains(&input.mode) || !(1..=100).contains(&input.speed) {
        return Err("灯效模式或速度参数超出有效范围。".to_string());
    }
    let desired_effect = LightingEffect {
        mode: input.mode,
        hue: input.hue,
        saturation: input.saturation,
        value: input.value,
        speed: input.speed,
    };

    let candidate = resolve_keyboard_usb(port.as_deref())?;
    if !is_device_present(&candidate) {
        return Err("目标键盘已断开，请重新扫描设备。".to_string());
    }

    let mut device = UsbDevice::open(&candidate.port)?;
    let timeout = Duration::from_millis(1500);

    let cur_prot_pkt = device.exchange_v2(KIND_LIGHTING, &[1, 0], KIND_LIGHTING_REPLY, timeout)?;
    let mut cur_prot = parse_low_voltage_reply(&cur_prot_pkt.payload, 0)?;

    let cur_eff_pkt = device.exchange_v2(KIND_LIGHTING, &[1, 2], KIND_LIGHTING_REPLY, timeout)?;
    let mut cur_eff = parse_effect_reply(&cur_eff_pkt.payload, 2)?;

    if cur_prot != input.low_voltage_protection {
        if !is_device_present(&candidate) {
            return Err("目标键盘连接已变化，请重新读取。".to_string());
        }
        let set_pkt = device.exchange_v2(
            KIND_LIGHTING,
            &[1, 1, u8::from(input.low_voltage_protection)],
            KIND_LIGHTING_REPLY,
            timeout,
        )?;
        let ack_prot = parse_low_voltage_reply(&set_pkt.payload, 1)?;
        let verify_pkt = device.exchange_v2(KIND_LIGHTING, &[1, 0], KIND_LIGHTING_REPLY, timeout)?;
        cur_prot = parse_low_voltage_reply(&verify_pkt.payload, 0)?;
        if ack_prot != input.low_voltage_protection || cur_prot != input.low_voltage_protection {
            return Err("低电压保护回读校验不一致，请重新读取键盘。".to_string());
        }
    }

    if cur_eff != desired_effect {
        if !is_device_present(&candidate) {
            return Err("目标键盘连接已变化，请重新读取。".to_string());
        }
        let set_pkt = device.exchange_v2(
            KIND_LIGHTING,
            &[
                1,
                3,
                desired_effect.mode,
                desired_effect.hue,
                desired_effect.saturation,
                desired_effect.value,
                desired_effect.speed,
            ],
            KIND_LIGHTING_REPLY,
            timeout,
        )?;
        let ack_eff = parse_effect_reply(&set_pkt.payload, 3)?;
        let verify_pkt = device.exchange_v2(KIND_LIGHTING, &[1, 2], KIND_LIGHTING_REPLY, timeout)?;
        cur_eff = parse_effect_reply(&verify_pkt.payload, 2)?;
        if ack_eff != desired_effect || cur_eff != desired_effect {
            return Err("灯效保存回读校验不一致，请重新读取键盘。".to_string());
        }
    }

    if !is_device_present(&candidate) {
        return Err("键盘已断开，保存结果未确认。".to_string());
    }

    Ok(build_state(candidate.port, candidate.serial, cur_prot, cur_eff))
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_valid_low_voltage_reply() {
        assert_eq!(parse_low_voltage_reply(&[1, 0, 0, 0, 1], 0), Ok(true));
        assert_eq!(parse_low_voltage_reply(&[1, 1, 0, 0, 0], 1), Ok(false));
        assert!(parse_low_voltage_reply(&[1, 0, 1, 0, 1], 0).is_err());
        assert!(parse_low_voltage_reply(&[1, 0, 0, 0, 2], 0).is_err());
    }

    #[test]
    fn parses_valid_effect_reply() {
        let effect = parse_effect_reply(&[1, 2, 0, 0, 6, 128, 255, 200, 60], 2)
            .expect("valid effect payload");
        assert_eq!(
            effect,
            LightingEffect {
                mode: 6,
                hue: 128,
                saturation: 255,
                value: 200,
                speed: 60,
            }
        );
        assert_eq!(MODE_LABELS[effect.mode as usize], "彩虹·流动");
        let reactive = parse_effect_reply(&[1, 2, 0, 0, 16, 40, 255, 200, 60], 2)
            .expect("mode 16 reactive ripple valid");
        assert_eq!(MODE_LABELS[reactive.mode as usize], "按键涟漪");
        assert!(parse_effect_reply(&[1, 2, 0, 0, 19, 0, 0, 0, 60], 2).is_err());
        assert!(parse_effect_reply(&[1, 2, 0, 0, 0, 0, 0, 0, 0], 2).is_err());
        assert!(parse_effect_reply(&[1, 3, 2, 0, 0, 0, 0, 0, 60], 3).is_err());
    }

    #[test]
    fn hsv_hex_matches_expected_primaries() {
        assert_eq!(hsv_to_hex(0, 255), "#FF0000");
        assert_eq!(hsv_to_hex(0, 0), "#FFFFFF");
        assert_eq!(hsv_to_hex(85, 255), "#00FF00");
        assert_eq!(hsv_to_hex(170, 255), "#0000FF");
    }
}
