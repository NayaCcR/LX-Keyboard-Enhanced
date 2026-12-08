//! Product USB CDC device discovery and LX v2 / v3 framed serial exchange.
//! Only discovers LX product CDC ports (never ESP flashing ports) and keeps DTR/RTS disabled.

use std::io::{ErrorKind, Read, Write};
use std::sync::atomic::{AtomicU32, Ordering};
use std::time::{Duration, Instant, SystemTime, UNIX_EPOCH};

use serde::Serialize;
use serialport::{DataBits, FlowControl, Parity, SerialPort, SerialPortType, StopBits};

use crate::protocol::{
    encode, v3_status_message, Packet, StreamDecoder, KIND_HELLO, PROTOCOL_V2, PROTOCOL_V3,
    V3_ERROR_REPLY,
};

pub const LX_USB_VID: u16 = 0x303A;
pub const LX_KEYBOARD_PID: u16 = 0x4001;
pub const LX_RECEIVER_PID: u16 = 0x4002;

static SEQUENCE_COUNTER: AtomicU32 = AtomicU32::new(0);

#[derive(Debug, Clone, Serialize, PartialEq, Eq)]
#[serde(rename_all = "camelCase")]
pub struct UsbDeviceInfo {
    pub port: String,
    pub role: String,
    pub serial: String,
    pub vid: u16,
    pub pid: u16,
    pub product: Option<String>,
}

pub fn next_sequence_seed() -> u32 {
    let now = SystemTime::now()
        .duration_since(UNIX_EPOCH)
        .map(|d| d.subsec_nanos() ^ (d.as_secs() as u32))
        .unwrap_or(1);
    let bump = SEQUENCE_COUNTER.fetch_add(1, Ordering::Relaxed).wrapping_mul(0x9E37_79B9);
    let seed = now ^ bump ^ std::process::id();
    if seed == 0 { 1 } else { seed }
}

pub fn list_usb_devices() -> Result<Vec<UsbDeviceInfo>, String> {
    let ports = serialport::available_ports()
        .map_err(|err| format!("枚举系统串口失败：{err}"))?;

    let mut found = Vec::new();
    for port in ports {
        let SerialPortType::UsbPort(usb) = port.port_type else {
            continue;
        };
        if usb.vid != LX_USB_VID {
            continue;
        }
        let role = match usb.pid {
            LX_KEYBOARD_PID => "keyboard",
            LX_RECEIVER_PID => "receiver",
            _ => continue,
        };
        let serial = usb.serial_number.unwrap_or_default();
        let upper = serial.to_ascii_uppercase();
        if !(upper.starts_with("LXKBDEV") || upper.starts_with("LXRXDEV")) {
            continue;
        }
        found.push(UsbDeviceInfo {
            port: port.port_name,
            role: role.to_string(),
            serial,
            vid: usb.vid,
            pid: usb.pid,
            product: usb.product,
        });
    }

    found.sort_by(|a, b| {
        let a_rank = if a.role == "keyboard" { 0 } else { 1 };
        let b_rank = if b.role == "keyboard" { 0 } else { 1 };
        (a_rank, a.port.as_str()).cmp(&(b_rank, b.port.as_str()))
    });

    Ok(found)
}

pub fn resolve_keyboard_usb(requested_port: Option<&str>) -> Result<UsbDeviceInfo, String> {
    let keyboards: Vec<_> = list_usb_devices()?
        .into_iter()
        .filter(|d| d.role == "keyboard")
        .collect();
    match requested_port {
        Some(port) if !port.trim().is_empty() => keyboards
            .into_iter()
            .find(|d| d.port.eq_ignore_ascii_case(port))
            .ok_or_else(|| format!("目标键盘串口 {port} 已断开，请重新扫描设备。")),
        _ => match keyboards.len() {
            0 => Err("未检测到键盘产品 USB 接口。请确认键盘已连接数据线且未处于纯 USB Host 模式。".to_string()),
            1 => Ok(keyboards.into_iter().next().expect("checked len == 1")),
            _ => Err("检测到多台键盘 USB，请在顶部设备选择器中指定串口。".to_string()),
        },
    }
}

pub fn resolve_receiver_usb(requested_port: Option<&str>) -> Result<UsbDeviceInfo, String> {
    let receivers: Vec<_> = list_usb_devices()?
        .into_iter()
        .filter(|d| d.role == "receiver")
        .collect();
    match requested_port {
        Some(port) if !port.trim().is_empty() => receivers
            .into_iter()
            .find(|d| d.port.eq_ignore_ascii_case(port))
            .ok_or_else(|| format!("目标接收器串口 {port} 已断开，请重新连接接收器。")),
        _ => match receivers.len() {
            0 => Err("未检测到无线接收器产品 USB 接口。".to_string()),
            1 => Ok(receivers.into_iter().next().expect("checked len == 1")),
            _ => Err("检测到多个无线接收器 USB，请只保留一个连接中的接收器。".to_string()),
        },
    }
}

pub fn is_device_present(target: &UsbDeviceInfo) -> bool {
    list_usb_devices()
        .map(|list| {
            list.iter().any(|item| {
                item.port == target.port
                    && item.role == target.role
                    && item.serial == target.serial
            })
        })
        .unwrap_or(false)
}

pub struct UsbDevice {
    port: Box<dyn SerialPort>,
    decoder: StreamDecoder,
    sequence: u32,
    pub info: UsbDeviceInfo,
}

impl UsbDevice {
    pub fn open(port_name: &str) -> Result<Self, String> {
        let candidate = list_usb_devices()?
            .into_iter()
            .find(|item| item.port.eq_ignore_ascii_case(port_name))
            .ok_or_else(|| {
                "设备产品 USB 已断开。若键盘处于纯无线 USB Host 模式，请连接蓝牙或切回带 CDC 的 USB 策略。"
                    .to_string()
            })?;

        let mut serial = serialport::new(&candidate.port, 115_200)
            .data_bits(DataBits::Eight)
            .parity(Parity::None)
            .stop_bits(StopBits::One)
            .flow_control(FlowControl::None)
            .dtr_on_open(false)
            .timeout(Duration::from_millis(40))
            .open()
            .map_err(|err| format!("无法打开串口 {}（可能被其他程序占用）：{err}", candidate.port))?;

        let _ = serial.write_data_terminal_ready(false);
        let _ = serial.write_request_to_send(false);

        let mut device = Self {
            port: serial,
            decoder: StreamDecoder::new_dual(),
            sequence: next_sequence_seed(),
            info: candidate,
        };

        let reply = device.exchange_v2(KIND_HELLO, &[], KIND_HELLO, Duration::from_millis(1200))?;
        let identity = String::from_utf8_lossy(&reply.payload);
        if identity != device.info.role {
            return Err(format!(
                "设备握手身份不匹配：期望 {}，实际返回 {}",
                device.info.role, identity
            ));
        }

        Ok(device)
    }

    pub fn exchange_v2(
        &mut self,
        kind: u8,
        payload: &[u8],
        reply_kind: u8,
        timeout: Duration,
    ) -> Result<Packet, String> {
        self.exchange_inner(PROTOCOL_V2, kind, payload, reply_kind, timeout)
    }

    pub fn exchange_v3(
        &mut self,
        kind: u8,
        payload: &[u8],
        reply_kind: u8,
        timeout: Duration,
    ) -> Result<Packet, String> {
        self.exchange_inner(PROTOCOL_V3, kind, payload, reply_kind, timeout)
    }

    fn exchange_inner(
        &mut self,
        version: u8,
        kind: u8,
        payload: &[u8],
        reply_kind: u8,
        timeout: Duration,
    ) -> Result<Packet, String> {
        self.sequence = self.sequence.wrapping_add(1);
        let sequence = self.sequence;
        let pkt = if version == PROTOCOL_V3 {
            Packet::new_v3(kind, sequence, 0, payload.to_vec())
        } else {
            Packet::new_v2(kind, sequence, 0, payload.to_vec())
        };
        let frame = encode(&pkt)?;

        self.port
            .write_all(&frame)
            .map_err(|err| format!("向 {} 发送数据失败：{err}", self.info.port))?;
        let _ = self.port.flush();

        let deadline = Instant::now() + timeout;
        let mut buf = [0u8; 256];
        while Instant::now() < deadline {
            match self.port.read(&mut buf) {
                Ok(0) => continue,
                Ok(n) => {
                    for packet in self.decoder.feed(&buf[..n]) {
                        if packet.version != version || packet.sequence != sequence {
                            continue;
                        }
                        if packet.kind == reply_kind {
                            return Ok(packet);
                        }
                        if version == PROTOCOL_V3 && packet.kind == V3_ERROR_REPLY {
                            let code = packet.payload.first().copied().unwrap_or(0xFF);
                            return Err(format!("设备拒绝请求：{}", v3_status_message(code)));
                        }
                    }
                }
                Err(err) if err.kind() == ErrorKind::TimedOut => continue,
                Err(err) => {
                    return Err(format!("从 {} 读取响应失败：{err}", self.info.port));
                }
            }
        }

        Err(format!("{} 无响应（等待固件回复超时）", self.info.port))
    }
}
