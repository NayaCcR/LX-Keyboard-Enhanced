//! Pure-Rust ESP32-S3 serial port scanner, chip prober, and multi-segment firmware flasher
//! powered by `espflash`. Requires zero Python or external `esptool` installation on Windows.

use std::borrow::Cow;
use std::fs;
use std::time::{Duration, Instant};

use espflash::connection::{Connection, ResetAfterOperation, ResetBeforeOperation};
use espflash::flasher::Flasher;
use espflash::image_format::Segment;
use espflash::target::{Chip, ProgressCallbacks};
use serde::{Deserialize, Serialize};
use serialport::{SerialPortType, UsbPortInfo};
use sha2::{Digest, Sha256};
use tauri::{AppHandle, Emitter};

use crate::device::{LX_KEYBOARD_PID, LX_RECEIVER_PID, LX_USB_VID};
use crate::firmware_repo::{
    parse_esp32s3_app_at, parse_merged_esp32s3_app, supported_chip_label, TargetBoard,
};

const LX_KEYPAD_HID_PID: u16 = 0x8A01;

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashSerialPortInfo {
    pub port: String,
    pub vid: Option<u16>,
    pub pid: Option<u16>,
    pub bridge_label: String,
    pub product: Option<String>,
    pub serial_number: Option<String>,
    pub is_likely_flash_port: bool,
    pub is_product_cdc: bool,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ProbedChipInfo {
    pub port: String,
    pub chip: String,
    pub revision: String,
    pub flash_size_label: String,
    pub flash_size_bytes: u32,
    pub mac_address: Option<String>,
    pub crystal: String,
    pub features: Vec<String>,
    pub secure_boot_enabled: bool,
    pub flash_encryption_enabled: bool,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashSegmentInput {
    pub offset: u32,
    pub file_name: String,
    pub file_path: String,
    pub expected_sha256: Option<String>,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashJobInput {
    pub port: String,
    pub baud: u32,
    pub target_board: TargetBoard,
    pub manual_boot_mode: bool,
    pub erase_all_first: bool,
    pub segments: Vec<FlashSegmentInput>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashProgressEvent {
    pub phase: String, /* "connecting" | "erasing" | "writing" | "verifying" | "done" | "error" */
    pub overall_percent: u8,
    pub segment_index: usize,
    pub segment_count: usize,
    pub current_addr_hex: String,
    pub message: String,
    pub log_line: Option<String>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashJobResult {
    pub chip: String,
    pub mac_address: Option<String>,
    pub flash_size_label: String,
    pub segments_written: usize,
    pub total_bytes: u64,
    pub erased_all: bool,
}

fn classify_usb_bridge(vid: u16, pid: u16, product: Option<&str>) -> (String, bool, bool) {
    // 1. Product TinyUSB runtime CDC/HID ports (NOT ROM download ports!)
    if vid == LX_USB_VID
        && (pid == LX_KEYBOARD_PID || pid == LX_RECEIVER_PID || pid == LX_KEYPAD_HID_PID)
    {
        let role = if pid == LX_KEYBOARD_PID {
            "键盘产品运行口 (非烧录口)"
        } else if pid == LX_RECEIVER_PID {
            "接收器产品运行口 (非烧录口)"
        } else {
            "小键盘 HID 运行口 (非烧录口)"
        };
        return (role.to_string(), false, true);
    }

    // 2. Espressif Native USB-Serial/JTAG or ROM Download Mode (ESP32-S3 / ESP32-P4 / ESP32-C6)
    if vid == 0x303A && (pid == 0x1001 || pid == 0x0001 || pid == 0x1002) {
        return ("ESP 原生 USB-JTAG / ROM 下载口".to_string(), true, false);
    }

    // 3. WCH CH340 / CH342 / CH343 (standard UART download bridge on LX Keyboard!)
    if vid == 0x1A86 {
        let upper = product.unwrap_or_default().to_ascii_uppercase();
        if upper.contains("SERIAL-A") || upper.contains("SERIAL A") {
            return (
                "CH342 SERIAL-A（一般用于烧录键盘）".to_string(),
                true,
                false,
            );
        }
        if upper.contains("SERIAL-B") || upper.contains("SERIAL B") {
            return (
                "CH342 SERIAL-B（一般用于烧录旋钮）".to_string(),
                true,
                false,
            );
        }
        let label = match pid {
            0x55D2 => "CH342 USB 双串口下载器",
            0x55D3 => "CH343 高速 UART 下载器",
            0x7523 | 0x7522 => "CH340 UART 下载器",
            _ => "沁恒 WCH UART 下载器",
        };
        return (label.to_string(), true, false);
    }

    // 4. Silicon Labs CP210x
    if vid == 0x10C4 {
        return ("CP210x UART 下载器".to_string(), true, false);
    }

    // 5. FTDI FT232 / FT2232
    if vid == 0x0403 {
        return ("FTDI UART 下载器".to_string(), true, false);
    }

    let desc = product.unwrap_or_default();
    let upper = desc.to_ascii_uppercase();
    let likely = ["CH34", "CP210", "ESP32", "FT232", "UART", "USB SERIAL"]
        .iter()
        .any(|kw| upper.contains(kw));
    let label = if desc.is_empty() {
        format!("USB 串口 ({vid:04X}:{pid:04X})")
    } else {
        desc.to_string()
    };
    (label, likely, false)
}

pub fn list_flash_ports() -> Result<Vec<FlashSerialPortInfo>, String> {
    let ports = serialport::available_ports().map_err(|e| format!("枚举系统串口失败：{e}"))?;
    let mut out = Vec::new();

    for p in ports {
        match p.port_type {
            SerialPortType::UsbPort(usb) => {
                let (bridge_label, is_likely_flash_port, is_product_cdc) =
                    classify_usb_bridge(usb.vid, usb.pid, usb.product.as_deref());
                out.push(FlashSerialPortInfo {
                    port: p.port_name,
                    vid: Some(usb.vid),
                    pid: Some(usb.pid),
                    bridge_label,
                    product: usb.product,
                    serial_number: usb.serial_number,
                    is_likely_flash_port,
                    is_product_cdc,
                });
            }
            _ => {
                out.push(FlashSerialPortInfo {
                    port: p.port_name,
                    vid: None,
                    pid: None,
                    bridge_label: "标准系统串口".to_string(),
                    product: None,
                    serial_number: None,
                    is_likely_flash_port: false,
                    is_product_cdc: false,
                });
            }
        }
    }

    // Sort: dedicated UART bridges (CH342/CH343/CH340/CP210x/FTDI) first, then native USB download, then normal ports, product runtime CDC last
    let is_dedicated_uart = |vid: Option<u16>| matches!(vid, Some(0x1A86 | 0x10C4 | 0x0403));
    out.sort_by(|a, b| {
        a.is_product_cdc
            .cmp(&b.is_product_cdc)
            .then_with(|| is_dedicated_uart(b.vid).cmp(&is_dedicated_uart(a.vid)))
            .then_with(|| b.is_likely_flash_port.cmp(&a.is_likely_flash_port))
            .then_with(|| a.port.cmp(&b.port))
    });

    Ok(out)
}

fn resolve_port_usb_info(requested_port: &str) -> Result<UsbPortInfo, String> {
    let ports = serialport::available_ports().map_err(|e| format!("枚举系统串口失败：{e}"))?;
    let found = ports
        .into_iter()
        .find(|p| p.port_name.eq_ignore_ascii_case(requested_port))
        .ok_or_else(|| format!("未找到串口 {requested_port}，请确认下载线已连接并重新刷新串口。"))?;

    if let SerialPortType::UsbPort(usb) = found.port_type {
        if usb.vid == LX_USB_VID
            && (usb.pid == LX_KEYBOARD_PID
                || usb.pid == LX_RECEIVER_PID
                || usb.pid == LX_KEYPAD_HID_PID)
        {
            return Err(format!(
                "{requested_port} 是蓝星设备的产品 USB 运行口（TinyUSB CDC/HID），不是硬件烧录口！请连接独立烧录口（CH342/CH343/UART），或按住 BOOT 进入下载模式后再选择对应端口。"
            ));
        }
        Ok(usb)
    } else {
        Ok(UsbPortInfo {
            vid: 0,
            pid: 0,
            serial_number: None,
            manufacturer: None,
            product: None,
        })
    }
}

fn target_espflash_chip(board: TargetBoard) -> Chip {
    match board {
        TargetBoard::Keyboard | TargetBoard::Knob | TargetBoard::Receiver => Chip::Esp32s3,
        TargetBoard::Keypad => Chip::Esp32p4,
        TargetBoard::KeypadC6 => Chip::Esp32c6,
    }
}

fn format_chip_name(chip: Chip) -> &'static str {
    match chip {
        Chip::Esp32s3 => "ESP32-S3",
        Chip::Esp32p4 => "ESP32-P4",
        Chip::Esp32c6 => "ESP32-C6",
        Chip::Esp32 => "ESP32",
        Chip::Esp32c2 => "ESP32-C2",
        Chip::Esp32c3 => "ESP32-C3",
        Chip::Esp32c5 => "ESP32-C5",
        Chip::Esp32h2 => "ESP32-H2",
        Chip::Esp32s2 => "ESP32-S2",
        _ => "ESP32",
    }
}

fn open_esp_flasher(
    port_name: &str,
    manual_boot_mode: bool,
    verify: bool,
    skip: bool,
    expected_chip: Option<Chip>,
    target_baud: Option<u32>,
) -> Result<Flasher, String> {
    let usb_info = resolve_port_usb_info(port_name)?;
    let serial = serialport::new(port_name, 115_200)
        .timeout(Duration::from_millis(3000))
        .open_native()
        .map_err(|e| {
            format!("无法打开烧录串口 {port_name}（请检查是否被其他串口助手占用）：{e}")
        })?;

    let (before, after) = if manual_boot_mode {
        (ResetBeforeOperation::NoReset, ResetAfterOperation::NoReset)
    } else {
        (
            ResetBeforeOperation::DefaultReset,
            ResetAfterOperation::HardReset,
        )
    };

    let connection = Connection::new(serial, usb_info, after, before, 115_200);
    let chip_hint = expected_chip
        .map(format_chip_name)
        .unwrap_or("ESP32-S3 / P4 / C6");
    Flasher::connect(
        connection,
        true,
        verify,
        skip,
        expected_chip,
        target_baud,
    )
    .map_err(|e| {
        format!(
            "连接 {chip_hint} 引导加载器失败：{e}。请确认：(1) 选对了下载口（CH342/UART 或已进 BOOT 模式的原生口）；(2) 设备电源已开启；(3) 若无自动下载电路请勾选「手动 BOOT 模式」后按住 BOOT 复位再试。"
        )
    })
}

fn inspect_security_flags(flasher: &mut Flasher) -> (bool, bool) {
    if let Ok(sec) = flasher.security_info() {
        let secure_boot = (sec.flags & 1) != 0;
        let flash_enc = !sec.flash_crypt_cnt.count_ones().is_multiple_of(2);
        (secure_boot, flash_enc)
    } else {
        (false, false)
    }
}

pub fn probe_flash_chip(port: String, manual_boot_mode: bool) -> Result<ProbedChipInfo, String> {
    let mut flasher = open_esp_flasher(&port, manual_boot_mode, false, false, None, None)?;
    let chip_name = format_chip_name(flasher.chip()).to_string();
    let (secure_boot_enabled, flash_encryption_enabled) = inspect_security_flags(&mut flasher);
    let info = flasher
        .device_info()
        .map_err(|e| format!("读取 {chip_name} 芯片信息失败：{e}"))?;

    let revision = info
        .revision
        .map(|(maj, min)| format!("v{maj}.{min}"))
        .unwrap_or_else(|| "未知".to_string());

    Ok(ProbedChipInfo {
        port,
        chip: chip_name,
        revision,
        flash_size_label: info.flash_size.to_string(),
        flash_size_bytes: info.flash_size.size(),
        mac_address: info.mac_address,
        crystal: info.crystal_frequency.to_string(),
        features: info.features,
        secure_boot_enabled,
        flash_encryption_enabled,
    })
}

fn sha256_hex(bytes: &[u8]) -> String {
    let mut hasher = Sha256::new();
    hasher.update(bytes);
    hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect()
}

pub fn validate_segments_before_flash(
    target_board: TargetBoard,
    erase_all_first: bool,
    segments: &[FlashSegmentInput],
) -> Result<Vec<(u32, String, Vec<u8>)>, String> {
    if segments.is_empty() {
        return Err("待烧录分区列表为空。".to_string());
    }

    let mut loaded: Vec<(u32, String, Vec<u8>)> = Vec::with_capacity(segments.len());
    for seg in segments {
        if !seg.offset.is_multiple_of(4096) {
            return Err(format!(
                "分区 {} 的烧录地址 0x{:X} 未按 4KB 扇区对齐。",
                seg.file_name, seg.offset
            ));
        }
        let data = fs::read(&seg.file_path)
            .map_err(|e| format!("读取固件文件 {} 失败：{e}", seg.file_name))?;
        if data.is_empty() {
            return Err(format!("固件文件 {} 内容为空。", seg.file_name));
        }
        if let Some(expected) = seg.expected_sha256.as_deref().filter(|s| !s.is_empty()) {
            let actual = sha256_hex(&data);
            if !actual.eq_ignore_ascii_case(expected) {
                return Err(format!(
                    "{} 哈希校验未通过（期望 {} != 实际 {}），已阻止烧录。",
                    seg.file_name, expected, actual
                ));
            }
        }

        // Cross-board protection: check ESP32-S3 app descriptor if present (`0x10000` keyboard/receiver, `0x20000` knob, or `0x0` merged)
        let app_meta = if seg.offset >= 0x10000 {
            parse_esp32s3_app_at(&data, 0)?
        } else if seg.offset == 0x0 && data.len() > 0x10100 {
            parse_merged_esp32s3_app(&data)?.map(|(_, m)| m)
        } else {
            None
        };

        if let Some(meta) = app_meta {
            if meta.chip_id != target_board.expected_chip_id() {
                return Err(format!(
                    "安全拦截：固件 {} 的目标芯片为 {} (0x{:04X})，与当前选择的【{}】所需芯片 {} 不匹配！严禁跨芯片互刷。",
                    seg.file_name,
                    supported_chip_label(meta.chip_id).unwrap_or("未知"),
                    meta.chip_id,
                    target_board.label(),
                    target_board.chip_label()
                ));
            }
            if let Some(detected_board) = meta.board {
                if detected_board != target_board {
                    return Err(format!(
                        "安全拦截：固件 {} 属于【{}】（工程 {}），与您当前选择的目标设备【{}】不匹配！硬件引脚不同，不可互刷。",
                        seg.file_name,
                        detected_board.label(),
                        meta.project_name,
                        target_board.label()
                    ));
                }
            }
        }

        loaded.push((seg.offset, seg.file_name.clone(), data));
    }

    loaded.sort_by_key(|(offset, _, _)| *offset);

    // Check non-overlapping intervals
    let mut prev_end: u64 = 0;
    for (idx, (offset, name, data)) in loaded.iter().enumerate() {
        let start = *offset as u64;
        if idx > 0 && start < prev_end {
            return Err(format!(
                "分区 {} (0x{:X}) 与前一分区地址范围重叠（前一分区结束于 0x{:X}）。",
                name, offset, prev_end
            ));
        }
        prev_end = start + (data.len() as u64);
    }

    // Never allow `erase_all_first` when only upgrading app at 0x10000 without bootloader (0x0 on S3/C6, 0x2000 or 0x0 on P4)!
    let has_bootloader = loaded.iter().any(|(off, _, _)| {
        *off == 0 || (target_board == TargetBoard::Keypad && *off == 0x2000)
    });
    if erase_all_first && !has_bootloader {
        return Err(
            "安全拦截：当前仅包含主程序升级分区（不包含引导程序 bootloader），禁止执行整片擦除，否则设备将无法启动！"
                .to_string(),
        );
    }

    Ok(loaded)
}

struct TauriFlashProgress<'a> {
    app: &'a AppHandle,
    segment_index: usize,
    segment_count: usize,
    segment_names: Vec<String>,
    addr: u32,
    segment_total: usize,
    bytes_before_segment: u64,
    grand_total_bytes: u64,
    last_emitted_pct: u8,
    last_logged_bucket: usize,
    seg_started_at: Instant,
}

impl ProgressCallbacks for TauriFlashProgress<'_> {
    fn init(&mut self, addr: u32, total: usize) {
        self.addr = addr;
        self.segment_total = total.max(1);
        self.last_emitted_pct = 255;
        self.last_logged_bucket = 0;
        self.seg_started_at = Instant::now();
        let seg_name = self
            .segment_names
            .get(self.segment_index)
            .cloned()
            .unwrap_or_else(|| format!("segment_{}.bin", self.segment_index + 1));
        let pct = ((self.bytes_before_segment * 100) / self.grand_total_bytes.max(1)).min(99) as u8;
        let _ = self.app.emit(
            "lx://firmware-flash-progress",
            FlashProgressEvent {
                phase: "writing".to_string(),
                overall_percent: pct,
                segment_index: self.segment_index + 1,
                segment_count: self.segment_count,
                current_addr_hex: format!("0x{addr:08x}"),
                message: format!(
                    "Writing {seg_name} ({}/{}) @ 0x{addr:08x} ({:.1} KB)…",
                    self.segment_index + 1,
                    self.segment_count,
                    total as f64 / 1024.0
                ),
                log_line: Some(format!(
                    "Flashing [{}/{}] {} -> 0x{addr:08x} ({total} bytes)\nWriting at 0x{addr:08x}... (0 %)",
                    self.segment_index + 1,
                    self.segment_count,
                    seg_name
                )),
            },
        );
    }

    fn update(&mut self, current: usize) {
        let done = self.bytes_before_segment + (current as u64);
        let pct = ((done * 100) / self.grand_total_bytes.max(1)).min(99) as u8;
        let seg_pct = ((current * 100) / self.segment_total).min(100);
        // Emit an esptool-style `Writing at 0x... (XX %)` line every 5% (or on 100% of segment)
        let bucket = if current >= self.segment_total {
            20
        } else {
            seg_pct / 5
        };
        let should_log = bucket > self.last_logged_bucket;
        if should_log {
            self.last_logged_bucket = bucket;
        }

        if pct != self.last_emitted_pct || should_log {
            self.last_emitted_pct = pct;
            let cur_addr = self.addr.saturating_add(current as u32);
            let log_line = if should_log {
                Some(format!(
                    "Writing at 0x{cur_addr:08x}... ({seg_pct:3} %)  [{:.1} / {:.1} KB]",
                    current as f64 / 1024.0,
                    self.segment_total as f64 / 1024.0
                ))
            } else {
                None
            };
            let _ = self.app.emit(
                "lx://firmware-flash-progress",
                FlashProgressEvent {
                    phase: "writing".to_string(),
                    overall_percent: pct,
                    segment_index: self.segment_index + 1,
                    segment_count: self.segment_count,
                    current_addr_hex: format!("0x{cur_addr:08x}"),
                    message: format!(
                        "Writing at 0x{cur_addr:08x}... ({seg_pct}%) [分区 {}/{}]",
                        self.segment_index + 1,
                        self.segment_count
                    ),
                    log_line,
                },
            );
        }
    }

    fn verifying(&mut self) {
        let done = self.bytes_before_segment + (self.segment_total as u64);
        let pct = ((done * 100) / self.grand_total_bytes.max(1)).min(99) as u8;
        let _ = self.app.emit(
            "lx://firmware-flash-progress",
            FlashProgressEvent {
                phase: "verifying".to_string(),
                overall_percent: pct,
                segment_index: self.segment_index + 1,
                segment_count: self.segment_count,
                current_addr_hex: format!("0x{:08x}", self.addr),
                message: format!("Verifying MD5 hash @ 0x{:08x}…", self.addr),
                log_line: Some(format!(
                    "Verifying flash MD5 at 0x{:08x} ({} bytes)...",
                    self.addr, self.segment_total
                )),
            },
        );
    }

    fn finish(&mut self, skipped: bool) {
        self.bytes_before_segment += self.segment_total as u64;
        let pct = ((self.bytes_before_segment * 100) / self.grand_total_bytes.max(1)).min(99) as u8;
        let elapsed = self.seg_started_at.elapsed().as_secs_f64().max(0.01);
        let kbps = (self.segment_total as f64 * 8.0) / 1000.0 / elapsed;
        let note = if skipped {
            format!(
                "Skipped {} bytes at 0x{:08x} (Flash MD5 already matches target image).",
                self.segment_total, self.addr
            )
        } else {
            format!(
                "Wrote {} bytes at 0x{:08x} in {:.1} seconds (effective {:.1} kbit/s)...\nHash of data verified (MD5 OK).",
                self.segment_total, self.addr, elapsed, kbps
            )
        };
        let _ = self.app.emit(
            "lx://firmware-flash-progress",
            FlashProgressEvent {
                phase: "writing".to_string(),
                overall_percent: pct,
                segment_index: (self.segment_index + 1).min(self.segment_count),
                segment_count: self.segment_count,
                current_addr_hex: format!("0x{:08x}", self.addr),
                message: if skipped {
                    format!("0x{:08x} MD5 一致，已跳过擦写", self.addr)
                } else {
                    format!("0x{:08x} 写入与 MD5 校验完成 ({:.1} kbit/s)", self.addr, kbps)
                },
                log_line: Some(note),
            },
        );
        self.segment_index += 1;
    }
}

pub fn execute_firmware_flash(
    app: &AppHandle,
    input: FlashJobInput,
) -> Result<FlashJobResult, String> {
    if !matches!(input.baud, 115_200 | 230_400 | 460_800 | 921_600) {
        return Err(format!("不支持的烧录波特率：{}", input.baud));
    }

    let prepared = validate_segments_before_flash(
        input.target_board,
        input.erase_all_first,
        &input.segments,
    )?;

    let grand_total_bytes: u64 = prepared.iter().map(|(_, _, d)| d.len() as u64).sum();
    let max_end_addr: u64 = prepared
        .iter()
        .map(|(off, _, d)| (*off as u64) + (d.len() as u64))
        .max()
        .unwrap_or(0);

    let job_started_at = Instant::now();
    let expected_chip = target_espflash_chip(input.target_board);
    let chip_label = input.target_board.chip_label();

    let _ = app.emit(
        "lx://firmware-flash-progress",
        FlashProgressEvent {
            phase: "connecting".to_string(),
            overall_percent: 2,
            segment_index: 0,
            segment_count: prepared.len(),
            current_addr_hex: "0x0".to_string(),
            message: format!(
                "Connecting to {} ({chip_label} @ {} bps)…",
                input.port, input.baud
            ),
            log_line: Some(format!(
                "Serial port {}\nConnecting... (Uploading {chip_label} flasher stub & switching baud to {})",
                input.port, input.baud
            )),
        },
    );

    let mut flasher = open_esp_flasher(
        &input.port,
        input.manual_boot_mode,
        true,
        !input.erase_all_first,
        Some(expected_chip),
        Some(input.baud),
    )?;

    if flasher.secure_download_mode() {
        return Err("检测到芯片处于安全下载模式 (Secure Download Mode)，通用固件烧录流程已中止以防变砖。".to_string());
    }
    let (secure_boot, flash_enc) = inspect_security_flags(&mut flasher);
    if secure_boot || flash_enc {
        return Err("检测到设备已启用 Secure Boot 或 Flash 加密，通用镜像烧录已中止以保护设备。".to_string());
    }

    let dev_info = flasher
        .device_info()
        .map_err(|e| format!("读取设备 Flash 容量失败：{e}"))?;
    let detected_bytes = dev_info.flash_size.size();
    let required_board_bytes = input.target_board.min_flash_bytes();

    if detected_bytes < required_board_bytes || (detected_bytes as u64) < max_end_addr {
        return Err(format!(
            "安全拦截：当前连接芯片的物理 Flash 容量为 {}，小于【{}】所需的 {} MB（您可能接错了接收器与键盘/旋钮的下载线）！",
            dev_info.flash_size,
            input.target_board.label(),
            required_board_bytes / (1024 * 1024)
        ));
    }

    let rev_label = dev_info
        .revision
        .map(|(maj, min)| format!("revision v{maj}.{min}"))
        .unwrap_or_else(|| "revision unknown".to_string());
    let features_line = if dev_info.features.is_empty() {
        "Standard".to_string()
    } else {
        dev_info.features.join(", ")
    };

    let _ = app.emit(
        "lx://firmware-flash-progress",
        FlashProgressEvent {
            phase: "connecting".to_string(),
            overall_percent: 5,
            segment_index: 0,
            segment_count: prepared.len(),
            current_addr_hex: "0x0".to_string(),
            message: format!(
                "Chip is {chip_label} ({rev_label}, {} Flash)",
                dev_info.flash_size
            ),
            log_line: Some(format!(
                "Chip is {chip_label} ({rev_label})\nFeatures: {features_line}\nCrystal is {}\nMAC: {}\nStub running... Baud rate changed to {} bps\nAuto-detected Flash size: {}",
                dev_info.crystal_frequency,
                dev_info.mac_address.as_deref().unwrap_or("unknown"),
                input.baud,
                dev_info.flash_size
            )),
        },
    );

    if input.erase_all_first {
        let erase_started = Instant::now();
        let _ = app.emit(
            "lx://firmware-flash-progress",
            FlashProgressEvent {
                phase: "erasing".to_string(),
                overall_percent: 8,
                segment_index: 0,
                segment_count: prepared.len(),
                current_addr_hex: "0x0".to_string(),
                message: "Erasing entire flash (约需 5～15 秒，请勿断电)…".to_string(),
                log_line: Some("Erasing flash (this may take a while)...".to_string()),
            },
        );
        flasher
            .erase_flash()
            .map_err(|e| format!("整片擦除 Flash 失败：{e}"))?;
        let _ = app.emit(
            "lx://firmware-flash-progress",
            FlashProgressEvent {
                phase: "erasing".to_string(),
                overall_percent: 10,
                segment_index: 0,
                segment_count: prepared.len(),
                current_addr_hex: "0x0".to_string(),
                message: "Chip erase completed.".to_string(),
                log_line: Some(format!(
                    "Chip erase completed successfully in {:.1}s",
                    erase_started.elapsed().as_secs_f64()
                )),
            },
        );
    }

    // Pad any segment whose byte length isn't a multiple of 4 with 0xFF (same as `write_bin_to_flash`)
    let mut segment_names: Vec<String> = Vec::with_capacity(prepared.len());
    let mut padded_buffers: Vec<(u32, Vec<u8>)> = Vec::with_capacity(prepared.len());
    for (offset, name, mut bytes) in prepared {
        if !bytes.len().is_multiple_of(4) {
            let pad = 4 - (bytes.len() % 4);
            bytes.resize(bytes.len() + pad, 0xFF);
        }
        segment_names.push(name);
        padded_buffers.push((offset, bytes));
    }

    let segments: Vec<Segment<'_>> = padded_buffers
        .iter()
        .map(|(offset, bytes)| Segment {
            addr: *offset,
            data: Cow::Borrowed(bytes.as_slice()),
        })
        .collect();

    let mut progress_tracker = TauriFlashProgress {
        app,
        segment_index: 0,
        segment_count: segments.len(),
        segment_names,
        addr: 0,
        segment_total: 1,
        bytes_before_segment: 0,
        grand_total_bytes,
        last_emitted_pct: 0,
        last_logged_bucket: 0,
        seg_started_at: Instant::now(),
    };

    flasher
        .write_bins_to_flash(&segments, &mut progress_tracker)
        .map_err(|e| format!("写入或校验 Flash 失败：{e}"))?;

    let total_elapsed = job_started_at.elapsed().as_secs_f64();
    let (reset_hint, reset_log) = if input.manual_boot_mode {
        (
            "烧录与 MD5 校验全部完成！请释放 BOOT/GPIO0 并手动复位启动新固件。",
            format!(
                "Leaving...\nStaying in bootloader (manual BOOT mode — release BOOT & reset device).\nDone! Flashed {} bytes across {} segment(s) in {:.1}s.",
                grand_total_bytes,
                segments.len(),
                total_elapsed
            ),
        )
    } else {
        (
            "烧录与 MD5 读回校验全部完成，已通过 RTS 硬复位启动新固件！",
            format!(
                "Leaving...\nHard resetting via RTS pin...\nDone! Flashed {} bytes across {} segment(s) in {:.1}s.",
                grand_total_bytes,
                segments.len(),
                total_elapsed
            ),
        )
    };

    let _ = app.emit(
        "lx://firmware-flash-progress",
        FlashProgressEvent {
            phase: "done".to_string(),
            overall_percent: 100,
            segment_index: segments.len(),
            segment_count: segments.len(),
            current_addr_hex: "0x0".to_string(),
            message: reset_hint.to_string(),
            log_line: Some(reset_log),
        },
    );

    Ok(FlashJobResult {
        chip: chip_label.to_string(),
        mac_address: dev_info.mac_address,
        flash_size_label: dev_info.flash_size.to_string(),
        segments_written: segments.len(),
        total_bytes: grand_total_bytes,
        erased_all: input.erase_all_first,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn classifies_product_cdc_vs_ch342_download_ports() {
        let (_, likely_kb, is_cdc_kb) = classify_usb_bridge(0x303A, 0x4001, Some("LX Keyboard"));
        assert!(!likely_kb);
        assert!(is_cdc_kb);

        let (label_ch342_a, likely_ch342_a, is_cdc_ch342_a) =
            classify_usb_bridge(0x1A86, 0x55D2, Some("USB-Enhanced-SERIAL-A CH342"));
        assert!(likely_ch342_a);
        assert!(!is_cdc_ch342_a);
        assert!(label_ch342_a.contains("CH342"));
        assert!(label_ch342_a.contains("SERIAL-A"));
        assert!(label_ch342_a.contains("键盘"));

        let (label_ch342_b, likely_ch342_b, is_cdc_ch342_b) =
            classify_usb_bridge(0x1A86, 0x55D2, Some("USB-Enhanced-SERIAL-B CH342"));
        assert!(likely_ch342_b);
        assert!(!is_cdc_ch342_b);
        assert!(label_ch342_b.contains("CH342"));
        assert!(label_ch342_b.contains("SERIAL-B"));
        assert!(label_ch342_b.contains("旋钮"));

        let (_, likely_jtag, is_cdc_jtag) =
            classify_usb_bridge(0x303A, 0x1001, Some("USB JTAG/serial debug unit"));
        assert!(likely_jtag);
        assert!(!is_cdc_jtag);
    }

    #[test]
    fn blocks_erase_all_without_zero_offset_and_blocks_board_mismatch() {
        let tmp = std::env::temp_dir().join("lx_flasher_unit_test_app.bin");
        let mut fake_knob_app = vec![0u8; 0x120];
        fake_knob_app[0] = 0xE9;
        fake_knob_app[12..14].copy_from_slice(&0x0009u16.to_le_bytes());
        fake_knob_app[0x20..0x24].copy_from_slice(&0xABCD_5432u32.to_le_bytes());
        fake_knob_app[0x30..0x36].copy_from_slice(b"0.3.0\0");
        fake_knob_app[0x50..0x5C].copy_from_slice(b"lx_knob_idf\0");
        fake_knob_app[0x90..0x97].copy_from_slice(b"v5.5.6\0");
        fs::write(&tmp, &fake_knob_app).unwrap();

        let seg = FlashSegmentInput {
            offset: 0x10000,
            file_name: "lx_knob_idf.bin".to_string(),
            file_path: tmp.to_string_lossy().to_string(),
            expected_sha256: None,
        };

        // 1. Knob firmware selected while target_board == Keyboard -> blocked!
        let mismatch = validate_segments_before_flash(
            TargetBoard::Keyboard,
            false,
            std::slice::from_ref(&seg),
        );
        assert!(mismatch.is_err());

        // 2. Knob firmware with target_board == Knob, but erase_all_first == true on 0x10000 only -> blocked!
        let bad_erase = validate_segments_before_flash(
            TargetBoard::Knob,
            true,
            std::slice::from_ref(&seg),
        );
        assert!(bad_erase.is_err());

        // 3. Knob firmware with target_board == Knob and erase_all_first == false -> allowed!
        let ok = validate_segments_before_flash(
            TargetBoard::Knob,
            false,
            std::slice::from_ref(&seg),
        );
        assert!(ok.is_ok());

        let _ = fs::remove_file(&tmp);
    }
}
