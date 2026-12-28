//! One-click JSON backup & restore for LX Keyboard user configuration.
//!
//! Exports and imports lighting, battery palette, power settings, dual custom keys,
//! input performance settings, touch bar swipe config, 4-layer VIA keymap + 16 macros,
//! and smart knob presets — explicitly NEVER reading or writing Wi-Fi passwords,
//! BLE bonding keys, AI tokens, or motor FOC calibration data.

use std::fs;
use std::time::{SystemTime, UNIX_EPOCH};

use serde::{Deserialize, Serialize};

use crate::knob::{KnobConfig, KnobService};
use crate::lighting::{self, SaveLightingInput};
use crate::settings::{self, BatteryPaletteState, CustomKeysState, PowerSettingsState};
use crate::v3::{self, ConnectionTarget, V3InputCfg, V3KeymapSnapshot, V3TouchBarCfg};

pub const CONFIG_BACKUP_SCHEMA_VERSION: u8 = 1;

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct LightingBackup {
    pub mode: u8,
    pub hue: u8,
    pub saturation: u8,
    pub value: u8,
    pub speed: u8,
    pub low_voltage_protection: bool,
}

#[derive(Debug, Clone, Serialize, Deserialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct LxConfigBackupFile {
    pub schema_version: u8,
    pub app_version: String,
    pub exported_at_ms: u64,
    #[serde(default)]
    pub fw_version: Option<String>,
    #[serde(default)]
    pub hw_label: Option<String>,
    #[serde(default)]
    pub lighting: Option<LightingBackup>,
    #[serde(default)]
    pub battery_palette: Option<BatteryPaletteState>,
    #[serde(default)]
    pub power_settings: Option<PowerSettingsState>,
    #[serde(default)]
    pub custom_keys: Option<CustomKeysState>,
    #[serde(default)]
    pub input_cfg: Option<V3InputCfg>,
    #[serde(default)]
    pub touch_bar: Option<V3TouchBarCfg>,
    #[serde(default)]
    pub knob: Option<KnobConfig>,
    #[serde(default)]
    pub keymap: Option<V3KeymapSnapshot>,
    #[serde(default)]
    pub macros: Option<Vec<String>>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ConfigBackupResult {
    pub path: String,
    pub sections: Vec<String>,
    pub warnings: Vec<String>,
}

fn now_ms() -> u64 {
    SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.as_millis() as u64)
        .unwrap_or(0)
}

fn resolve_usb_port(target: Option<&ConnectionTarget>) -> Option<String> {
    match target {
        Some(t) if t.transport == "usb" => Some(t.id.clone()),
        Some(_) => None,
        None => None,
    }
}

pub fn export_config_json(
    target: Option<ConnectionTarget>,
    knob: &KnobService,
) -> Result<Option<ConfigBackupResult>, String> {
    let usb_port = resolve_usb_port(target.as_ref());
    let try_usb = target
        .as_ref()
        .map(|t| t.transport == "usb")
        .unwrap_or(true);

    let mut sections = Vec::new();
    let mut warnings = Vec::new();

    let overview = v3::probe_overview(target.clone()).ok();
    let fw_version = overview
        .as_ref()
        .and_then(|o| o.info.as_ref().map(|i| i.fw_version.clone()));
    let hw_label = overview
        .as_ref()
        .and_then(|o| o.info.as_ref().map(|i| i.hw_label.clone()));

    let lighting = if try_usb {
        match lighting::read_keyboard_lighting(usb_port.clone()) {
            Ok(l) => {
                sections.push("灯光效果".to_string());
                Some(LightingBackup {
                    mode: l.mode,
                    hue: l.hue,
                    saturation: l.saturation,
                    value: l.value,
                    speed: l.speed,
                    low_voltage_protection: l.low_voltage_protection,
                })
            }
            Err(_) => {
                warnings.push("未读取灯光设置（仅 USB 有线连接支持）".to_string());
                None
            }
        }
    } else {
        warnings.push("蓝牙连接模式已跳过 USB 专属项（灯光/电源策略/双键/电量条）".to_string());
        None
    };

    let battery_palette = if try_usb {
        match settings::read_battery_palette(usb_port.clone()) {
            Ok(p) => {
                sections.push("7色电量条".to_string());
                Some(p)
            }
            Err(_) => None,
        }
    } else {
        None
    };

    let power_settings = if try_usb {
        match settings::read_power_settings(usb_port.clone()) {
            Ok(p) => {
                sections.push("电源策略".to_string());
                Some(p)
            }
            Err(_) => None,
        }
    } else {
        None
    };

    let custom_keys = if try_usb {
        match settings::read_custom_keys(usb_port.clone()) {
            Ok(c) => {
                sections.push("双自定义键".to_string());
                Some(c)
            }
            Err(_) => None,
        }
    } else {
        None
    };

    let input_cfg = match v3::read_input_cfg(target.clone()) {
        Ok(ic) => {
            sections.push("输入性能(Eager/NKRO)".to_string());
            Some(ic)
        }
        Err(_) => None,
    };

    let touch_bar = match v3::read_touch_bar_cfg(target.clone()) {
        Ok(tb) => {
            sections.push("触摸条手势".to_string());
            Some(tb)
        }
        Err(_) => None,
    };

    let knob_cfg = match knob.read_config(target.clone()) {
        Ok(snap) => {
            sections.push("智能旋钮预设".to_string());
            Some(snap.config)
        }
        Err(_) => None,
    };

    let keymap = match v3::read_keymap_all(target.clone()) {
        Ok(km) => {
            sections.push("4层可视化改键".to_string());
            Some(km)
        }
        Err(_) => None,
    };

    let macros = match v3::read_macros_all(target.clone()) {
        Ok(m) => {
            sections.push("16槽文本宏".to_string());
            Some(m.macros)
        }
        Err(_) => None,
    };

    if sections.is_empty() {
        return Err("未能从当前设备读取到任何可导出配置，请确认键盘已连接。".to_string());
    }

    let backup = LxConfigBackupFile {
        schema_version: CONFIG_BACKUP_SCHEMA_VERSION,
        app_version: env!("CARGO_PKG_VERSION").to_string(),
        exported_at_ms: now_ms(),
        fw_version,
        hw_label,
        lighting,
        battery_palette,
        power_settings,
        custom_keys,
        input_cfg,
        touch_bar,
        knob: knob_cfg,
        keymap,
        macros,
    };

    let json = serde_json::to_string_pretty(&backup)
        .map_err(|e| format!("序列化配置 JSON 失败：{e}"))?;

    let picked = rfd::FileDialog::new()
        .set_title("导出 LX 键盘全套配置 (JSON)")
        .add_filter("LX 配置备份 (*.json)", &["json"])
        .set_file_name("lx_keyboard_config.json")
        .save_file();

    let Some(path) = picked else {
        return Ok(None);
    };

    fs::write(&path, json).map_err(|e| format!("写入备份文件失败：{e}"))?;
    Ok(Some(ConfigBackupResult {
        path: path.display().to_string(),
        sections,
        warnings,
    }))
}

pub fn import_config_json(
    target: Option<ConnectionTarget>,
    knob: &KnobService,
) -> Result<Option<ConfigBackupResult>, String> {
    let picked = rfd::FileDialog::new()
        .set_title("选择要导入的 LX 键盘配置备份 (JSON)")
        .add_filter("LX 配置备份 (*.json)", &["json"])
        .pick_file();

    let Some(path) = picked else {
        return Ok(None);
    };

    let raw = fs::read_to_string(&path).map_err(|e| format!("读取备份文件失败：{e}"))?;
    let backup = parse_backup_json(&raw)?;

    let usb_port = resolve_usb_port(target.as_ref());
    let try_usb = target
        .as_ref()
        .map(|t| t.transport == "usb")
        .unwrap_or(true);

    let mut sections = Vec::new();
    let mut warnings = Vec::new();

    if let Some(lt) = backup.lighting {
        if try_usb {
            match lighting::save_keyboard_lighting(
                usb_port.clone(),
                SaveLightingInput {
                    mode: lt.mode,
                    hue: lt.hue,
                    saturation: lt.saturation,
                    value: lt.value,
                    speed: lt.speed,
                    low_voltage_protection: lt.low_voltage_protection,
                },
            ) {
                Ok(_) => sections.push("灯光效果".to_string()),
                Err(e) => warnings.push(format!("灯光导入跳过：{e}")),
            }
        } else {
            warnings.push("灯光效果需 USB 有线连接导入".to_string());
        }
    }

    if let Some(pal) = backup.battery_palette {
        if try_usb {
            match settings::save_battery_palette(usb_port.clone(), pal) {
                Ok(_) => sections.push("7色电量条".to_string()),
                Err(e) => warnings.push(format!("7色电量条导入跳过：{e}")),
            }
        } else {
            warnings.push("7色电量条需 USB 有线连接导入".to_string());
        }
    }

    if let Some(pwr) = backup.power_settings {
        if try_usb {
            match settings::save_power_settings(usb_port.clone(), pwr) {
                Ok(_) => sections.push("电源策略".to_string()),
                Err(e) => warnings.push(format!("电源策略导入跳过：{e}")),
            }
        } else {
            warnings.push("电源策略需 USB 有线连接导入".to_string());
        }
    }

    if let Some(ck) = backup.custom_keys {
        if try_usb {
            match settings::save_custom_keys(usb_port.clone(), ck) {
                Ok(_) => sections.push("双自定义键".to_string()),
                Err(e) => warnings.push(format!("双自定义键导入跳过：{e}")),
            }
        } else {
            warnings.push("双自定义键需 USB 有线连接导入".to_string());
        }
    }

    if let Some(ic) = backup.input_cfg {
        match v3::save_input_cfg(target.clone(), Some(ic.eager_press), Some(ic.nkro_enabled)) {
            Ok(_) => sections.push("输入性能(Eager/NKRO)".to_string()),
            Err(e) => warnings.push(format!("输入性能导入跳过：{e}")),
        }
    }

    if let Some(tb) = backup.touch_bar {
        match v3::save_touch_bar_cfg(
            target.clone(),
            tb.mode,
            tb.invert_dir,
            tb.led_overlay,
            tb.sensitivity,
        ) {
            Ok(_) => sections.push("触摸条手势".to_string()),
            Err(e) => warnings.push(format!("触摸条导入跳过：{e}")),
        }
    }

    if let Some(kc) = backup.knob {
        match knob.save_config(target.clone(), kc) {
            Ok(_) => sections.push("智能旋钮预设".to_string()),
            Err(e) => warnings.push(format!("智能旋钮导入跳过：{e}")),
        }
    }

    if let Some(km) = backup.keymap {
        let mut ok_layers = 0usize;
        for (idx, layer_codes) in km.layers.iter().enumerate().take(4) {
            if layer_codes.len() == 96 {
                match v3::set_keymap_layer_batch(target.clone(), idx as u8, layer_codes) {
                    Ok(_) => ok_layers += 1,
                    Err(e) => warnings.push(format!("第 {idx} 层键位导入失败：{e}")),
                }
            }
        }
        if ok_layers > 0 {
            sections.push(format!("4层键位({ok_layers}层)"));
        }
    }

    if let Some(macs) = backup.macros {
        let mut ok_macros = 0usize;
        for (idx, text) in macs.iter().enumerate().take(16) {
            match v3::set_macro_text(target.clone(), idx as u8, text) {
                Ok(_) => ok_macros += 1,
                Err(e) => {
                    warnings.push(format!("宏 M{idx} 导入失败：{e}"));
                    break;
                }
            }
        }
        if ok_macros > 0 {
            sections.push(format!("文本宏({ok_macros}槽)"));
        }
    }

    if sections.is_empty() {
        return Err("备份文件已解析，但没有任何配置段成功写入设备，请检查连接状态。".to_string());
    }

    Ok(Some(ConfigBackupResult {
        path: path.display().to_string(),
        sections,
        warnings,
    }))
}

pub fn parse_backup_json(raw: &str) -> Result<LxConfigBackupFile, String> {
    let parsed: LxConfigBackupFile =
        serde_json::from_str(raw).map_err(|e| format!("配置 JSON 格式不正确：{e}"))?;
    if parsed.schema_version != CONFIG_BACKUP_SCHEMA_VERSION {
        return Err(format!(
            "不支持的配置备份版本：v{}（当前支持 v{}）",
            parsed.schema_version, CONFIG_BACKUP_SCHEMA_VERSION
        ));
    }
    Ok(parsed)
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn roundtrips_config_backup_json_and_rejects_unknown_schema() {
        let sample = LxConfigBackupFile {
            schema_version: CONFIG_BACKUP_SCHEMA_VERSION,
            app_version: "1.0.6".to_string(),
            exported_at_ms: 1_700_000_000_000,
            fw_version: Some("v1.0.6_Pure".to_string()),
            hw_label: Some("魔改 V1 (SW6224)".to_string()),
            lighting: Some(LightingBackup {
                mode: 16,
                hue: 120,
                saturation: 255,
                value: 180,
                speed: 65,
                low_voltage_protection: true,
            }),
            battery_palette: None,
            power_settings: None,
            custom_keys: Some(CustomKeysState {
                left_action: 0x4C,
                right_action: 0x02,
            }),
            input_cfg: Some(V3InputCfg {
                eager_press: true,
                nkro_enabled: true,
                via_raw_hid: true,
            }),
            touch_bar: Some(V3TouchBarCfg {
                hw_supported: true,
                mode: 1,
                invert_dir: false,
                led_overlay: true,
                sensitivity: 3,
                live_pad_mask: 0,
            }),
            knob: Some(KnobConfig::default()),
            keymap: None,
            macros: Some(vec!["hello".to_string(); 16]),
        };

        let json = serde_json::to_string_pretty(&sample).expect("serialize backup");
        let parsed = parse_backup_json(&json).expect("parse backup");
        assert_eq!(parsed, sample);

        let bad = json.replace("\"schemaVersion\": 1", "\"schemaVersion\": 99");
        assert!(parse_backup_json(&bad).is_err());
    }
}
