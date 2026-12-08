//! Windows paired & connected BLE GATT transport for LX v3 (`7db8c003-...`).
//! Never triggers a BLE radio scan; inspects only Windows local connected BLE devices.

use std::sync::{Arc, Condvar, Mutex};
use std::time::{Duration, Instant};

use serde::Serialize;
use windows::core::GUID;
use windows::Devices::Bluetooth::GenericAttributeProfile::{
    GattCharacteristic, GattCharacteristicProperties,
    GattClientCharacteristicConfigurationDescriptorValue, GattCommunicationStatus,
    GattSharingMode, GattValueChangedEventArgs, GattWriteOption,
};
use windows::Devices::Bluetooth::{
    BluetoothCacheMode, BluetoothConnectionStatus, BluetoothLEDevice,
};
use windows::Devices::Enumeration::DeviceInformation;
use windows::Foundation::TypedEventHandler;
use windows::Storage::Streams::{DataReader, DataWriter};

use crate::device::next_sequence_seed;
use crate::protocol::{
    encode, v3_status_message, Packet, StreamDecoder, PROTOCOL_V3, V3_ERROR_REPLY,
};

const CONTROL_SERVICE_UUID: GUID = GUID::from_u128(0x7db8c001_4863_4e45_a612_7c8b2aa10001);
const CONTROL_V2_CHARACTERISTIC_UUID: GUID =
    GUID::from_u128(0x7db8c002_4863_4e45_a612_7c8b2aa10001);
const V3_CHARACTERISTIC_UUID: GUID = GUID::from_u128(0x7db8c003_4863_4e45_a612_7c8b2aa10001);

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct BleDeviceInfo {
    pub id: String,
    pub name: String,
    pub v3_supported: bool,
}

pub fn list_connected_ble_devices() -> Result<Vec<BleDeviceInfo>, String> {
    let selector = BluetoothLEDevice::GetDeviceSelectorFromConnectionStatus(
        BluetoothConnectionStatus::Connected,
    )
    .map_err(|e| format!("读取 Windows 蓝牙连接选择器失败：{e}"))?;

    let infos = DeviceInformation::FindAllAsyncAqsFilter(&selector)
        .map_err(|e| format!("枚举已连接蓝牙设备失败：{e}"))?
        .join()
        .map_err(|e| format!("等待已连接蓝牙设备列表失败：{e}"))?;

    let mut out = Vec::new();
    let count = infos.Size().unwrap_or(0);
    for idx in 0..count {
        let Ok(info) = infos.GetAt(idx) else { continue };
        let id = info.Id().map(|s| s.to_string_lossy()).unwrap_or_default();
        if id.is_empty() {
            continue;
        }
        let name = info.Name().map(|s| s.to_string_lossy()).unwrap_or_default();
        let Ok(ble_op) = BluetoothLEDevice::FromIdAsync(&info.Id().unwrap_or_default()) else {
            continue;
        };
        let Ok(ble_dev) = ble_op.join() else { continue };
        let is_paired = ble_dev
            .DeviceInformation()
            .and_then(|di| di.Pairing())
            .and_then(|p| p.IsPaired())
            .unwrap_or(false);
        if !is_paired {
            let _ = ble_dev.Close();
            continue;
        }
        let svc_res = ble_dev
            .GetGattServicesForUuidWithCacheModeAsync(CONTROL_SERVICE_UUID, BluetoothCacheMode::Cached)
            .and_then(|op| op.join());
        let mut has_lx_service = false;
        let mut has_v3_char = false;
        if let Ok(res) = svc_res {
            if res.Status().ok() == Some(GattCommunicationStatus::Success) {
                if let Ok(services) = res.Services() {
                    if services.Size().unwrap_or(0) == 1 {
                        has_lx_service = true;
                        if let Ok(svc) = services.GetAt(0) {
                            if let Ok(ch_res) = svc
                                .GetCharacteristicsForUuidWithCacheModeAsync(
                                    V3_CHARACTERISTIC_UUID,
                                    BluetoothCacheMode::Cached,
                                )
                                .and_then(|op| op.join())
                            {
                                if ch_res.Status().ok() == Some(GattCommunicationStatus::Success) {
                                    if let Ok(chars) = ch_res.Characteristics() {
                                        has_v3_char = chars.Size().unwrap_or(0) == 1;
                                    }
                                }
                            }
                            let _ = svc.Close();
                        }
                    } else if let Ok(services) = res.Services() {
                        for s_i in 0..services.Size().unwrap_or(0) {
                            if let Ok(s) = services.GetAt(s_i) {
                                let _ = s.Close();
                            }
                        }
                    }
                }
            }
        }
        let _ = ble_dev.Close();
        if has_lx_service || name == "LX Keyboard Dev" {
            out.push(BleDeviceInfo {
                id,
                name: if name.is_empty() { "LX Keyboard".to_string() } else { name },
                v3_supported: has_v3_char,
            });
        }
    }

    Ok(out)
}

pub fn resolve_ble_device(requested_id: Option<&str>) -> Result<BleDeviceInfo, String> {
    let list = list_connected_ble_devices()?;
    match requested_id {
        Some(id) if !id.trim().is_empty() => list
            .into_iter()
            .find(|d| d.id.eq_ignore_ascii_case(id))
            .ok_or_else(|| "蓝牙键盘连接已断开，请确认 Windows 蓝牙已连接。".to_string()),
        _ => match list.len() {
            0 => Err("未检测到已连接的蓝牙键盘。".to_string()),
            1 => Ok(list.into_iter().next().expect("len == 1")),
            _ => Err("检测到多台已连接的蓝牙键盘，请在顶部指定目标设备。".to_string()),
        },
    }
}

struct NotifyInbox {
    decoder: StreamDecoder,
    packets: Vec<Packet>,
}

#[derive(Debug)]
pub enum BleOpenError {
    MissingV3Characteristic,
    Other(String),
}

impl BleOpenError {
    pub fn into_message(self) -> String {
        match self {
            Self::MissingV3Characteristic => {
                "当前蓝牙键盘未暴露 LX v3 管理特征（7db8c003）：可能是尚未刷入 LX v3 固件，或升级固件后需在 Windows 蓝牙设置中删除键盘并重新配对以刷新 GATT 缓存。".to_string()
            }
            Self::Other(msg) => msg,
        }
    }
}

pub struct BleV3Session {
    device: BluetoothLEDevice,
    service: windows::Devices::Bluetooth::GenericAttributeProfile::GattDeviceService,
    characteristic: GattCharacteristic,
    chunk_len: usize,
    sequence: u32,
}

impl BleV3Session {
    pub fn open(device_id: &str) -> Result<Self, BleOpenError> {
        let h_id = windows::core::HSTRING::from(device_id);
        let device = BluetoothLEDevice::FromIdAsync(&h_id)
            .map_err(|e| BleOpenError::Other(format!("打开蓝牙键盘失败：{e}")))?
            .join()
            .map_err(|e| BleOpenError::Other(format!("连接蓝牙键盘超时或不可访问：{e}")))?;

        let paired = device
            .DeviceInformation()
            .and_then(|di| di.Pairing())
            .and_then(|p| p.IsPaired())
            .unwrap_or(false);
        if !paired {
            let _ = device.Close();
            return Err(BleOpenError::Other(
                "请先在 Windows 蓝牙设置中完成键盘配对。".to_string(),
            ));
        }

        let find_v3_char = |cache_mode: BluetoothCacheMode| -> Option<(
            windows::Devices::Bluetooth::GenericAttributeProfile::GattDeviceService,
            GattCharacteristic,
        )> {
            let svc_res = device
                .GetGattServicesForUuidWithCacheModeAsync(CONTROL_SERVICE_UUID, cache_mode)
                .and_then(|op| op.join())
                .ok()?;
            if svc_res.Status().ok() != Some(GattCommunicationStatus::Success) {
                return None;
            }
            let services = svc_res.Services().ok()?;
            if services.Size().unwrap_or(0) != 1 {
                for i in 0..services.Size().unwrap_or(0) {
                    if let Ok(s) = services.GetAt(i) {
                        let _ = s.Close();
                    }
                }
                return None;
            }
            let svc = services.GetAt(0).ok()?;
            let _ = svc
                .OpenAsync(GattSharingMode::SharedReadAndWrite)
                .and_then(|op| op.join());

            let ch_res = svc
                .GetCharacteristicsForUuidWithCacheModeAsync(V3_CHARACTERISTIC_UUID, cache_mode)
                .and_then(|op| op.join());

            if let Ok(res) = ch_res {
                if res.Status().ok() == Some(GattCommunicationStatus::Success) {
                    if let Ok(chars) = res.Characteristics() {
                        if chars.Size().unwrap_or(0) == 1 {
                            if let Ok(ch) = chars.GetAt(0) {
                                return Some((svc, ch));
                            }
                        }
                    }
                }
            }
            let _ = svc.Close();
            None
        };

        // 1. 先查系统 GATT 缓存；2. 若固件刚升级（新增了 0x180F 电量服务导致 7db8c001 ATT 句柄偏移），缓存中的旧 service 句柄范围已失效，必须在 device 层对服务+特征整体执行 Uncached 重新发现！
        let (service, characteristic) = match find_v3_char(BluetoothCacheMode::Cached)
            .or_else(|| {
                // 触发整机主服务重发现以刷新 Windows 蓝牙 GATT 句柄区间缓存
                let _ = device
                    .GetGattServicesWithCacheModeAsync(BluetoothCacheMode::Uncached)
                    .and_then(|op| op.join());
                find_v3_char(BluetoothCacheMode::Uncached)
            }) {
            Some(pair) => pair,
            None => {
                let _ = device.Close();
                return Err(BleOpenError::MissingV3Characteristic);
            }
        };

        let max_pdu = service
            .Session()
            .and_then(|s| s.MaxPduSize())
            .unwrap_or(23) as usize;
        let chunk_len = max_pdu.saturating_sub(3).clamp(20, 244);

        Ok(Self {
            device,
            service,
            characteristic,
            chunk_len,
            sequence: next_sequence_seed(),
        })
    }

    pub fn exchange_v3(
        &mut self,
        kind: u8,
        payload: &[u8],
        reply_kind: u8,
        timeout: Duration,
    ) -> Result<Packet, String> {
        self.sequence = self.sequence.wrapping_add(1);
        let sequence = self.sequence;
        let frame = encode(&Packet::new_v3(kind, sequence, 0, payload.to_vec()))?;

        let inbox = Arc::new((
            Mutex::new(NotifyInbox {
                decoder: StreamDecoder::new_v3(),
                packets: Vec::new(),
            }),
            Condvar::new(),
        ));

        let inbox_cb = Arc::clone(&inbox);
        let handler = TypedEventHandler::<GattCharacteristic, GattValueChangedEventArgs>::new(
            move |_, args| {
                if let Some(args) = args.as_ref() {
                    if let Ok(buf) = args.CharacteristicValue() {
                        if let Ok(reader) = DataReader::FromBuffer(&buf) {
                            let len = reader.UnconsumedBufferLength().unwrap_or(0) as usize;
                            let mut bytes = vec![0u8; len];
                            if reader.ReadBytes(&mut bytes).is_ok() {
                                let (lock, cvar) = &*inbox_cb;
                                if let Ok(mut guard) = lock.lock() {
                                    let decoded = guard.decoder.feed(&bytes);
                                    if !decoded.is_empty() {
                                        guard.packets.extend(decoded);
                                        cvar.notify_all();
                                    }
                                }
                            }
                        }
                    }
                }
                Ok(())
            },
        );

        let token = self
            .characteristic
            .ValueChanged(&handler)
            .map_err(|e| format!("注册蓝牙通知监听失败：{e}"))?;

        let cccd_status = self
            .characteristic
            .WriteClientCharacteristicConfigurationDescriptorAsync(
                GattClientCharacteristicConfigurationDescriptorValue::Notify,
            )
            .and_then(|op| op.join());

        if cccd_status.ok() != Some(GattCommunicationStatus::Success) {
            let _ = self.characteristic.RemoveValueChanged(token);
            return Err("启用蓝牙 LX v3 通知失败，请确认键盘处于已加密连接状态。".to_string());
        }

        let write_res = (|| -> Result<(), String> {
            for slice in frame.chunks(self.chunk_len) {
                let writer = DataWriter::new().map_err(|e| format!("创建蓝牙写入缓冲失败：{e}"))?;
                writer
                    .WriteBytes(slice)
                    .map_err(|e| format!("填充蓝牙写入缓冲失败：{e}"))?;
                let buffer = writer
                    .DetachBuffer()
                    .map_err(|e| format!("提取蓝牙缓冲失败：{e}"))?;
                let res = self
                    .characteristic
                    .WriteValueWithResultAndOptionAsync(&buffer, GattWriteOption::WriteWithResponse)
                    .and_then(|op| op.join())
                    .map_err(|e| format!("蓝牙写入 LX v3 指令失败：{e}"))?;
                if res.Status().ok() != Some(GattCommunicationStatus::Success) {
                    return Err("蓝牙键盘未确认写入指令，请检查连接距离或重试。".to_string());
                }
            }
            Ok(())
        })();

        if let Err(err) = write_res {
            let _ = self.characteristic.RemoveValueChanged(token);
            return Err(err);
        }

        let deadline = Instant::now() + timeout;
        let (lock, cvar) = &*inbox;
        let mut guard = lock.lock().map_err(|_| "蓝牙接收锁异常".to_string())?;
        let outcome = loop {
            if let Some(pos) = guard.packets.iter().position(|p| {
                p.version == PROTOCOL_V3
                    && p.sequence == sequence
                    && (p.kind == reply_kind || p.kind == V3_ERROR_REPLY)
            }) {
                let pkt = guard.packets.remove(pos);
                if pkt.kind == V3_ERROR_REPLY {
                    let code = pkt.payload.first().copied().unwrap_or(0xFF);
                    break Err(format!("设备拒绝请求：{}", v3_status_message(code)));
                }
                break Ok(pkt);
            }
            let now = Instant::now();
            if now >= deadline {
                break Err("等待蓝牙 LX v3 响应超时".to_string());
            }
            let (next_guard, _) = cvar
                .wait_timeout(guard, deadline - now)
                .map_err(|_| "等待蓝牙通知锁异常".to_string())?;
            guard = next_guard;
        };
        drop(guard);
        let _ = self.characteristic.RemoveValueChanged(token);
        outcome
    }
}

impl Drop for BleV3Session {
    fn drop(&mut self) {
        let _ = self.service.Close();
        let _ = self.device.Close();
    }
}

/// Windows BLE GATT session for legacy/streaming `link_control` characteristic (`7db8c002-...`),
/// used by `CONTROL op 34/35` PC music reactive RGB streaming (来自清秋).
pub struct BleControlV2Session {
    device: BluetoothLEDevice,
    service: windows::Devices::Bluetooth::GenericAttributeProfile::GattDeviceService,
    characteristic: GattCharacteristic,
    write_option: GattWriteOption,
}

impl BleControlV2Session {
    pub fn open(device_id: &str) -> Result<Self, String> {
        let h_id = windows::core::HSTRING::from(device_id);
        let device = BluetoothLEDevice::FromIdAsync(&h_id)
            .map_err(|e| format!("打开蓝牙键盘失败：{e}"))?
            .join()
            .map_err(|e| format!("连接蓝牙键盘超时或不可访问：{e}"))?;

        let find_ctrl_char = |cache_mode: BluetoothCacheMode| -> Option<(
            windows::Devices::Bluetooth::GenericAttributeProfile::GattDeviceService,
            GattCharacteristic,
        )> {
            let svc_res = device
                .GetGattServicesForUuidWithCacheModeAsync(CONTROL_SERVICE_UUID, cache_mode)
                .and_then(|op| op.join())
                .ok()?;
            if svc_res.Status().ok() != Some(GattCommunicationStatus::Success) {
                return None;
            }
            let services = svc_res.Services().ok()?;
            if services.Size().unwrap_or(0) != 1 {
                for i in 0..services.Size().unwrap_or(0) {
                    if let Ok(s) = services.GetAt(i) {
                        let _ = s.Close();
                    }
                }
                return None;
            }
            let svc = services.GetAt(0).ok()?;
            let _ = svc
                .OpenAsync(GattSharingMode::SharedReadAndWrite)
                .and_then(|op| op.join());

            if let Ok(res) = svc
                .GetCharacteristicsForUuidWithCacheModeAsync(
                    CONTROL_V2_CHARACTERISTIC_UUID,
                    cache_mode,
                )
                .and_then(|op| op.join())
            {
                if res.Status().ok() == Some(GattCommunicationStatus::Success) {
                    if let Ok(chars) = res.Characteristics() {
                        for idx in 0..chars.Size().unwrap_or(0) {
                            if let Ok(ch) = chars.GetAt(idx) {
                                let props = ch
                                    .CharacteristicProperties()
                                    .unwrap_or(GattCharacteristicProperties::None);
                                if props.contains(GattCharacteristicProperties::Write)
                                    || props
                                        .contains(GattCharacteristicProperties::WriteWithoutResponse)
                                {
                                    return Some((svc, ch));
                                }
                            }
                        }
                    }
                }
            }
            let _ = svc.Close();
            None
        };

        let (service, characteristic) = match find_ctrl_char(BluetoothCacheMode::Cached).or_else(|| {
            let _ = device
                .GetGattServicesWithCacheModeAsync(BluetoothCacheMode::Uncached)
                .and_then(|op| op.join());
            find_ctrl_char(BluetoothCacheMode::Uncached)
        }) {
            Some(pair) => pair,
            None => {
                let _ = device.Close();
                return Err(
                    "未找到蓝牙键盘控制特征（7db8c002），请确认键盘已连接且蓝牙处于激活状态。"
                        .to_string(),
                );
            }
        };

        let props = characteristic
            .CharacteristicProperties()
            .unwrap_or(GattCharacteristicProperties::None);
        let write_option = if props.contains(GattCharacteristicProperties::WriteWithoutResponse) {
            GattWriteOption::WriteWithoutResponse
        } else {
            GattWriteOption::WriteWithResponse
        };

        let session = Self {
            device,
            service,
            characteristic,
            write_option,
        };
        let mode = session.probe_active_mode()?;
        if mode != 1 {
            return Err("蓝牙键盘当前不在蓝牙输入模式（Mode 1）。".to_string());
        }
        Ok(session)
    }

    pub fn probe_active_mode(&self) -> Result<u8, String> {
        let res = self
            .characteristic
            .ReadValueWithCacheModeAsync(BluetoothCacheMode::Uncached)
            .and_then(|op| op.join())
            .map_err(|e| format!("读取蓝牙键盘状态特征失败：{e}"))?;
        if res.Status().ok() != Some(GattCommunicationStatus::Success) {
            return Err(
                "蓝牙控制特征读取被拒绝（若刚刷写新固件，请在 Windows 蓝牙设置中重新配对一次以清除加密权限缓存）。"
                    .to_string(),
            );
        }
        let buf = res.Value().map_err(|e| format!("解析蓝牙状态特征失败：{e}"))?;
        let len = buf.Length().unwrap_or(0) as usize;
        if len < 4 {
            return Err("蓝牙控制特征返回长度异常。".to_string());
        }
        let reader = DataReader::FromBuffer(&buf).map_err(|e| format!("蓝牙流读取失败：{e}"))?;
        let mut raw = vec![0u8; len];
        reader
            .ReadBytes(&mut raw)
            .map_err(|e| format!("蓝牙字节读取失败：{e}"))?;
        let rc = u16::from_le_bytes([raw[0], raw[1]]);
        if rc != 0 {
            return Err(format!("蓝牙控制特征握手返回错误（0x{rc:04x}）。"));
        }
        Ok(raw[2])
    }

    pub fn write_raw(&self, payload: &[u8]) -> Result<(), String> {
        let writer = DataWriter::new().map_err(|e| format!("创建蓝牙写入缓冲失败：{e}"))?;
        writer
            .WriteBytes(payload)
            .map_err(|e| format!("填充蓝牙控制包失败：{e}"))?;
        let buffer = writer
            .DetachBuffer()
            .map_err(|e| format!("提取蓝牙控制缓冲失败：{e}"))?;
        let res = self
            .characteristic
            .WriteValueWithResultAndOptionAsync(&buffer, self.write_option)
            .and_then(|op| op.join())
            .map_err(|e| format!("蓝牙推送音乐律动包失败：{e}"))?;
        if res.Status().ok() != Some(GattCommunicationStatus::Success) {
            return Err("蓝牙音乐律动包写入失败（设备可能已断开或超出范围）。".to_string());
        }
        Ok(())
    }
}

impl Drop for BleControlV2Session {
    fn drop(&mut self) {
        let _ = self.service.Close();
        let _ = self.device.Close();
    }
}
