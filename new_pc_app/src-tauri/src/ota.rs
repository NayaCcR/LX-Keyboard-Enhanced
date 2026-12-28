//! Unified wireless OTA uploader for LX Keyboard (Wi-Fi HTTP streaming + BLE/CDC LX v3 fallback).
//! Validates ESP32-S3 application image header and computes SHA-256 before transmitting.

use std::fs;
use std::io::{self, Read};
use std::time::{Duration, Instant};

use reqwest::blocking::{Body, Client};
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use tauri::{AppHandle, Emitter};

use crate::firmware_repo::{parse_esp32s3_app_at, TargetBoard};
use crate::protocol::{v3_status_message, V3_ACCEPTED_REBOOT, V3_OK, V3_OTA_CTRL, V3_OTA_REPLY};
use crate::v3::{ConnectionTarget, ResolvedSession};

const OTA_MIN_BYTES: usize = 16 * 1024;
const OTA_MAX_BYTES: usize = 6 * 1024 * 1024;
const OTA_V3_CHUNK: usize = 224;

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct OtaStatusInfo {
    pub supported: bool,
    pub running_slot: u8,
    pub next_label: String,
    pub state: u8,
    pub max_chunk: u8,
    pub part_size: u32,
    pub received: u32,
    pub total_size: u32,
    pub transport: String,
    pub last_error: String,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct OtaProgressEvent {
    pub phase: String, /* "preparing" | "uploading" | "verifying" | "rebooting" | "error" */
    pub percent: u8,
    pub sent_bytes: u64,
    pub total_bytes: u64,
    pub speed_kbps: f64,
    pub message: String,
}

#[derive(Debug, Clone, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct WirelessOtaInput {
    /// `"wifi"` (fast LAN HTTP streaming) or `"v3"` (BLE / USB CDC LX v3 fallback)
    pub mode: String,
    pub file_path: String,
    /// Required when `mode == "wifi"`, e.g. `"192.168.1.206"` or `"lx-keyboard.local"`
    pub wifi_host: Option<String>,
    pub wifi_port: Option<u16>,
    /// Used when `mode == "v3"`
    pub target: Option<ConnectionTarget>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct WirelessOtaResult {
    pub mode: String,
    pub bytes_sent: u64,
    pub sha256: String,
    pub elapsed_ms: u64,
    pub app_version: String,
    pub message: String,
}

fn emit_progress(app: &AppHandle, ev: OtaProgressEvent) {
    let _ = app.emit("lx://ota-progress", ev);
}

pub fn parse_ota_v3_reply(p: &[u8], transport: &str) -> Result<OtaStatusInfo, String> {
    if p.len() < 18 {
        return Err("OTA_REPLY 响应长度不完整".to_string());
    }
    let code = p[0];
    if code != V3_OK && code != V3_ACCEPTED_REBOOT {
        return Err(format!("OTA 指令被拒绝：{}", v3_status_message(code)));
    }
    let running_slot = p[2];
    let supported = p[3] != 0;
    let state = p[4];
    let max_chunk = p[5];
    let part_size = u32::from_le_bytes([p[6], p[7], p[8], p[9]]);
    let received = u32::from_le_bytes([p[10], p[11], p[12], p[13]]);
    let total_size = u32::from_le_bytes([p[14], p[15], p[16], p[17]]);
    Ok(OtaStatusInfo {
        supported,
        running_slot,
        next_label: if !supported {
            "none".to_string()
        } else if running_slot == 0 {
            "ota_1".to_string()
        } else {
            "ota_0".to_string()
        },
        state,
        max_chunk,
        part_size,
        received,
        total_size,
        transport: transport.to_string(),
        last_error: String::new(),
    })
}

pub fn probe_wireless_ota(
    mode: &str,
    wifi_host: Option<String>,
    wifi_port: Option<u16>,
    target: Option<ConnectionTarget>,
) -> Result<OtaStatusInfo, String> {
    if mode == "wifi" {
        let host = wifi_host
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .unwrap_or("lx-keyboard.local");
        let port = wifi_port.unwrap_or(80).max(1);
        let url = format!("http://{host}:{port}/api/ota/status");
        let client = Client::builder()
            .timeout(Duration::from_secs(3))
            .build()
            .map_err(|e| format!("初始化 HTTP 客户端失败：{e}"))?;
        let resp = client
            .get(&url)
            .send()
            .map_err(|e| format!("无法连接键盘局域网接口 ({url})：{e}"))?;
        if !resp.status().is_success() {
            return Err(format!("键盘 OTA 状态查询失败：HTTP {}", resp.status()));
        }
        let v: serde_json::Value = resp
            .json()
            .map_err(|e| format!("解析键盘 OTA 状态 JSON 失败：{e}"))?;
        Ok(OtaStatusInfo {
            supported: v.get("supported").and_then(|x| x.as_bool()).unwrap_or(false),
            running_slot: v.get("running_slot").and_then(|x| x.as_u64()).unwrap_or(0) as u8,
            next_label: v
                .get("next_label")
                .and_then(|x| x.as_str())
                .unwrap_or("")
                .to_string(),
            state: v.get("state").and_then(|x| x.as_u64()).unwrap_or(0) as u8,
            max_chunk: OTA_V3_CHUNK as u8,
            part_size: v.get("part_size").and_then(|x| x.as_u64()).unwrap_or(0) as u32,
            received: v.get("received").and_then(|x| x.as_u64()).unwrap_or(0) as u32,
            total_size: v.get("total").and_then(|x| x.as_u64()).unwrap_or(0) as u32,
            transport: format!("Wi-Fi HTTP ({host}:{port})"),
            last_error: v
                .get("last_error")
                .and_then(|x| x.as_str())
                .unwrap_or("")
                .to_string(),
        })
    } else {
        let mut session = ResolvedSession::open(target.as_ref())?;
        let label = match &session {
            ResolvedSession::Usb(u) => format!("USB CDC ({})", u.info.port),
            ResolvedSession::Ble(_, info) => format!("BLE v3 ({})", info.name),
        };
        let pkt = session.exchange_v3(
            V3_OTA_CTRL,
            &[0],
            V3_OTA_REPLY,
            Duration::from_millis(1500),
        )?;
        parse_ota_v3_reply(&pkt.payload, &label)
    }
}

fn validate_ota_image(bytes: &[u8]) -> Result<(String, [u8; 32], String), String> {
    if bytes.len() < OTA_MIN_BYTES || bytes.len() > OTA_MAX_BYTES {
        return Err(format!(
            "固件体积异常（{} B），无线 OTA 仅接受 16 KB ~ 6 MB 的单主程序 .bin 文件。",
            bytes.len()
        ));
    }
    if bytes[0] != 0xE9 {
        return Err("所选文件不是有效的 ESP32 应用程序镜像（缺少 0xE9 头部魔数）。".to_string());
    }
    let meta = parse_esp32s3_app_at(bytes, 0)?.ok_or_else(|| {
        "未在文件开头 0x20 处识别到 ESP-IDF 应用头：请勿选择合并 factory 整机包或分区表，请选择 lx_keyboard_*.bin 主程序！".to_string()
    })?;
    if meta.board != Some(TargetBoard::Keyboard) {
        return Err(format!(
            "防刷错拦截：检测到固件项目名为「{}」，不是蓝星键盘主程序，已拒绝无线 OTA！",
            meta.project_name
        ));
    }
    let mut hasher = Sha256::new();
    hasher.update(bytes);
    let digest: [u8; 32] = hasher.finalize().into();
    let hex = digest.iter().map(|b| format!("{b:02x}")).collect::<String>();
    Ok((meta.version, digest, hex))
}

struct ProgressReader {
    data: Vec<u8>,
    pos: usize,
    started: Instant,
    last_emit: Instant,
    app: AppHandle,
}

impl Read for ProgressReader {
    fn read(&mut self, buf: &mut [u8]) -> io::Result<usize> {
        if self.pos >= self.data.len() {
            return Ok(0);
        }
        let n = buf.len().min(self.data.len() - self.pos).min(16 * 1024);
        buf[..n].copy_from_slice(&self.data[self.pos..self.pos + n]);
        self.pos += n;
        let now = Instant::now();
        if self.pos == self.data.len() || now.duration_since(self.last_emit) >= Duration::from_millis(120) {
            self.last_emit = now;
            let total = self.data.len() as u64;
            let sent = self.pos as u64;
            let pct = ((sent * 98) / total.max(1)).min(98) as u8;
            let secs = self.started.elapsed().as_secs_f64().max(0.05);
            let kbps = (sent as f64 / 1024.0) / secs;
            emit_progress(
                &self.app,
                OtaProgressEvent {
                    phase: "uploading".to_string(),
                    percent: pct,
                    sent_bytes: sent,
                    total_bytes: total,
                    speed_kbps: kbps,
                    message: format!(
                        "Wi-Fi 正在写入备用槽位：{pct}% ({:.0} KB/s)",
                        kbps
                    ),
                },
            );
        }
        Ok(n)
    }
}

pub fn execute_wireless_ota(
    app: &AppHandle,
    input: WirelessOtaInput,
) -> Result<WirelessOtaResult, String> {
    let started = Instant::now();
    emit_progress(
        app,
        OtaProgressEvent {
            phase: "preparing".to_string(),
            percent: 1,
            sent_bytes: 0,
            total_bytes: 0,
            speed_kbps: 0.0,
            message: "正在校验 ESP32-S3 键盘主程序镜像与 SHA-256…".to_string(),
        },
    );

    let bytes = fs::read(&input.file_path)
        .map_err(|e| format!("读取固件文件失败 ({})：{e}", input.file_path))?;
    let (app_version, sha_bytes, sha_hex) = validate_ota_image(&bytes)?;
    let total = bytes.len() as u64;

    if input.mode == "wifi" {
        let host = input
            .wifi_host
            .as_deref()
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .unwrap_or("lx-keyboard.local");
        let port = input.wifi_port.unwrap_or(80).max(1);
        let url = format!("http://{host}:{port}/api/ota");

        let reader = ProgressReader {
            data: bytes,
            pos: 0,
            started: Instant::now(),
            last_emit: Instant::now() - Duration::from_secs(1),
            app: app.clone(),
        };
        let client = Client::builder()
            .timeout(Duration::from_secs(90))
            .build()
            .map_err(|e| format!("创建 HTTP 客户端失败：{e}"))?;
        let resp = client
            .post(&url)
            .header("Content-Type", "application/octet-stream")
            .header("X-LX-SHA256", &sha_hex)
            .body(Body::sized(reader, total))
            .send()
            .map_err(|e| {
                let msg = format!("Wi-Fi OTA 上传中断（已保留原槽位）：{e}");
                emit_progress(
                    app,
                    OtaProgressEvent {
                        phase: "error".to_string(),
                        percent: 0,
                        sent_bytes: 0,
                        total_bytes: total,
                        speed_kbps: 0.0,
                        message: msg.clone(),
                    },
                );
                msg
            })?;
        let status = resp.status();
        let body_text = resp.text().unwrap_or_default();
        if !status.is_success() {
            let msg = format!("键盘拒绝本次 Wi-Fi OTA (HTTP {status})：{body_text}");
            emit_progress(
                app,
                OtaProgressEvent {
                    phase: "error".to_string(),
                    percent: 0,
                    sent_bytes: 0,
                    total_bytes: total,
                    speed_kbps: 0.0,
                    message: msg.clone(),
                },
            );
            return Err(msg);
        }
        let elapsed_ms = started.elapsed().as_millis() as u64;
        let msg = format!(
            "Wi-Fi OTA 刷写与 SHA-256 校验通过（耗时 {:.1} 秒），键盘正在重启切入 {}…",
            elapsed_ms as f64 / 1000.0,
            app_version
        );
        emit_progress(
            app,
            OtaProgressEvent {
                phase: "rebooting".to_string(),
                percent: 100,
                sent_bytes: total,
                total_bytes: total,
                speed_kbps: (total as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0).max(0.05),
                message: msg.clone(),
            },
        );
        return Ok(WirelessOtaResult {
            mode: "wifi".to_string(),
            bytes_sent: total,
            sha256: sha_hex,
            elapsed_ms,
            app_version,
            message: msg,
        });
    }

    // Fallback: LX v3 chunked OTA over BLE GATT or USB CDC product port
    let mut session = ResolvedSession::open(input.target.as_ref())?;
    let is_ble = matches!(session, ResolvedSession::Ble(_, _));
    let mut begin_payload = Vec::with_capacity(37);
    begin_payload.push(1);
    begin_payload.extend_from_slice(&(bytes.len() as u32).to_le_bytes());
    begin_payload.extend_from_slice(&sha_bytes);

    let begin_pkt = session.exchange_v3(
        V3_OTA_CTRL,
        &begin_payload,
        V3_OTA_REPLY,
        Duration::from_millis(5000),
    )?;
    if begin_pkt.payload.first().copied() != Some(V3_OK) {
        let code = begin_pkt.payload.first().copied().unwrap_or(255);
        let hint = if code == 3 {
            "键盘尚未刷写 16MB 双槽分区表 (0x8000)，暂不支持无线 OTA"
        } else {
            v3_status_message(code)
        };
        return Err(format!("启动无线 OTA 会话失败：{hint}"));
    }

    let mut offset = 0usize;
    let mut last_emit = Instant::now() - Duration::from_secs(1);
    while offset < bytes.len() {
        let end = (offset + OTA_V3_CHUNK).min(bytes.len());
        let mut chunk_req = Vec::with_capacity(5 + (end - offset));
        chunk_req.push(2);
        chunk_req.extend_from_slice(&(offset as u32).to_le_bytes());
        chunk_req.extend_from_slice(&bytes[offset..end]);

        let mut ok = false;
        let mut last_err = String::new();
        for _attempt in 0..3 {
            match session.exchange_v3(
                V3_OTA_CTRL,
                &chunk_req,
                V3_OTA_REPLY,
                Duration::from_millis(if is_ble { 4000 } else { 2000 }),
            ) {
                Ok(pkt) if pkt.payload.first().copied() == Some(V3_OK) => {
                    ok = true;
                    break;
                }
                Ok(pkt) => {
                    last_err = format!(
                        "分块偏移 0x{offset:X} 返回错误：{}",
                        v3_status_message(pkt.payload.first().copied().unwrap_or(255))
                    );
                }
                Err(e) => {
                    last_err = e;
                }
            }
        }
        if !ok {
            let _ = session.exchange_v3(V3_OTA_CTRL, &[4], V3_OTA_REPLY, Duration::from_millis(800));
            emit_progress(
                app,
                OtaProgressEvent {
                    phase: "error".to_string(),
                    percent: ((offset as u64 * 100) / total.max(1)) as u8,
                    sent_bytes: offset as u64,
                    total_bytes: total,
                    speed_kbps: 0.0,
                    message: format!("无线分块写入中止：{last_err}"),
                },
            );
            return Err(format!("LX v3 OTA 中止（已保留原槽位）：{last_err}"));
        }
        offset = end;
        if offset == bytes.len() || last_emit.elapsed() >= Duration::from_millis(200) {
            last_emit = Instant::now();
            let pct = ((offset as u64 * 98) / total.max(1)).min(98) as u8;
            let kbps = (offset as f64 / 1024.0) / started.elapsed().as_secs_f64().max(0.05);
            emit_progress(
                app,
                OtaProgressEvent {
                    phase: "uploading".to_string(),
                    percent: pct,
                    sent_bytes: offset as u64,
                    total_bytes: total,
                    speed_kbps: kbps,
                    message: format!(
                        "{} 正在分块写入：{pct}% ({:.1} KB/s)",
                        if is_ble { "蓝牙 BLE" } else { "USB CDC" },
                        kbps
                    ),
                },
            );
        }
    }

    emit_progress(
        app,
        OtaProgressEvent {
            phase: "verifying".to_string(),
            percent: 99,
            sent_bytes: total,
            total_bytes: total,
            speed_kbps: 0.0,
            message: "正在校验 SHA-256 并切换 OTA 启动槽位…".to_string(),
        },
    );

    let fin_pkt = session.exchange_v3(
        V3_OTA_CTRL,
        &[3],
        V3_OTA_REPLY,
        Duration::from_millis(5000),
    )?;
    let fcode = fin_pkt.payload.first().copied().unwrap_or(255);
    if fcode != V3_ACCEPTED_REBOOT && fcode != V3_OK {
        return Err(format!("OTA 最终 SHA-256 校验失败：{}", v3_status_message(fcode)));
    }

    let elapsed_ms = started.elapsed().as_millis() as u64;
    let msg = format!(
        "{} OTA 刷写与校验通过（耗时 {:.1} 秒），键盘正在重启切入 {}…",
        if is_ble { "蓝牙 BLE" } else { "USB CDC" },
        elapsed_ms as f64 / 1000.0,
        app_version
    );
    emit_progress(
        app,
        OtaProgressEvent {
            phase: "rebooting".to_string(),
            percent: 100,
            sent_bytes: total,
            total_bytes: total,
            speed_kbps: (total as f64 / 1024.0) / (elapsed_ms as f64 / 1000.0).max(0.05),
            message: msg.clone(),
        },
    );

    Ok(WirelessOtaResult {
        mode: if is_ble { "ble" } else { "cdc" }.to_string(),
        bytes_sent: total,
        sha256: sha_hex,
        elapsed_ms,
        app_version,
        message: msg,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_v3_ota_status_reply() {
        let mut buf = vec![V3_OK, 0, 0, 1, 0, 224];
        buf.extend_from_slice(&(6u32 * 1024 * 1024).to_le_bytes());
        buf.extend_from_slice(&0u32.to_le_bytes());
        buf.extend_from_slice(&0u32.to_le_bytes());
        let st = parse_ota_v3_reply(&buf, "BLE v3").expect("parse ota reply");
        assert!(st.supported);
        assert_eq!(st.running_slot, 0);
        assert_eq!(st.next_label, "ota_1");
        assert_eq!(st.max_chunk, 224);
        assert_eq!(st.part_size, 6 * 1024 * 1024);
    }

    #[test]
    fn rejects_invalid_ota_image_header() {
        let bad = vec![0u8; 32 * 1024];
        assert!(validate_ota_image(&bad).is_err());
    }
}
