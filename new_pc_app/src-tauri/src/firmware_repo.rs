//! Multi-channel Release client (GitHub / Gitee / CNB) and ESP32-S3 firmware package inspector.
//! Supports:
//! 1. Official `scripts/package_firmware.py` ZIP archives (`manifest.json` + `*-factory.bin` + SHA-256)
//! 2. Community `lanxing_download_tool` split-BIN archives or multi-file selections
//! 3. Standalone `.bin` images (App `0x10000` or Merged Factory `0x0`) with ESP32-S3 `esp_app_desc_t` board detection.

use std::collections::HashMap;
use std::fs::{self, File};
use std::io::{Read, Write};
use std::path::{Path, PathBuf};
use std::time::Duration;

use reqwest::blocking::Client;
use serde::{Deserialize, Serialize};
use sha2::{Digest, Sha256};
use tauri::{AppHandle, Emitter};

pub const DEFAULT_GITHUB_REPO: &str = "NayaCcR/LX-Keyboard-Enhanced";
pub const DEFAULT_GITEE_REPO: &str = "liu-xueyang/LX-Keyboard-Enhanced";
pub const DEFAULT_CNB_REPO: &str = "NayaCcR/LX-Keyboard-Enhanced";

const ESP_IMAGE_MAGIC: u8 = 0xE9;
pub const ESP32S3_CHIP_ID: u16 = 0x0009;
pub const ESP32C6_CHIP_ID: u16 = 0x000D;
pub const ESP32P4_CHIP_ID: u16 = 0x0012;
const ESP_APP_DESC_MAGIC: u32 = 0xABCD_5432;

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "lowercase")]
pub enum ReleaseChannel {
    Github,
    Gitee,
    Cnb,
}

impl ReleaseChannel {
    pub fn default_repo(self) -> &'static str {
        match self {
            Self::Github => DEFAULT_GITHUB_REPO,
            Self::Gitee => DEFAULT_GITEE_REPO,
            Self::Cnb => DEFAULT_CNB_REPO,
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Github => "GitHub",
            Self::Gitee => "Gitee",
            Self::Cnb => "CNB",
        }
    }
}

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize)]
#[serde(rename_all = "snake_case")]
pub enum TargetBoard {
    Keyboard,
    Knob,
    Receiver,
    Keypad,
    KeypadC6,
}

impl TargetBoard {
    pub fn as_key(self) -> &'static str {
        match self {
            Self::Keyboard => "keyboard",
            Self::Knob => "knob",
            Self::Receiver => "receiver",
            Self::Keypad => "keypad",
            Self::KeypadC6 => "keypad_c6",
        }
    }

    pub fn label(self) -> &'static str {
        match self {
            Self::Keyboard => "蓝星键盘 (S3 · 16MB)",
            Self::Knob => "多媒体旋钮 (S3 · 16MB)",
            Self::Receiver => "无线接收器 (S3 · 8MB)",
            Self::Keypad => "磁吸小键盘主控 (P4 · 16MB)",
            Self::KeypadC6 => "小键盘无线协处理 (C6 · 4MB)",
        }
    }

    pub fn expected_chip_id(self) -> u16 {
        match self {
            Self::Keyboard | Self::Knob | Self::Receiver => ESP32S3_CHIP_ID,
            Self::Keypad => ESP32P4_CHIP_ID,
            Self::KeypadC6 => ESP32C6_CHIP_ID,
        }
    }

    pub fn chip_label(self) -> &'static str {
        match self {
            Self::Keyboard | Self::Knob | Self::Receiver => "ESP32-S3",
            Self::Keypad => "ESP32-P4",
            Self::KeypadC6 => "ESP32-C6",
        }
    }

    pub fn min_flash_bytes(self) -> u32 {
        match self {
            Self::Keyboard | Self::Knob | Self::Keypad => 16 * 1024 * 1024,
            Self::Receiver => 8 * 1024 * 1024,
            Self::KeypadC6 => 4 * 1024 * 1024,
        }
    }

    pub fn default_app_offset(self) -> u32 {
        match self {
            Self::Keyboard | Self::Receiver | Self::Keypad | Self::KeypadC6 => 0x10000,
            Self::Knob => 0x20000,
        }
    }

    pub fn from_project_name(project_name: &str) -> Option<Self> {
        match project_name {
            "lx_keyboard" | "cursor_keyboard" => Some(Self::Keyboard),
            "lx_knob_idf" => Some(Self::Knob),
            "lx_receiver" => Some(Self::Receiver),
            "lx_keypad" | "hub_keyboard" => Some(Self::Keypad),
            "network_adapter" | "lx_keypad_c6" => Some(Self::KeypadC6),
            _ => None,
        }
    }
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ReleaseAssetInfo {
    pub name: String,
    pub size: u64,
    pub download_url: String,
    pub is_firmware_candidate: bool,
    #[serde(default)]
    pub target_boards: Vec<TargetBoard>,
    pub sha256_hint: Option<String>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ReleaseInfo {
    pub tag_name: String,
    pub name: String,
    pub body: String,
    pub prerelease: bool,
    pub published_at: String,
    pub assets: Vec<ReleaseAssetInfo>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct ReleaseListResponse {
    pub channel: ReleaseChannel,
    pub repo: String,
    pub configured: bool,
    pub releases: Vec<ReleaseInfo>,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct DownloadProgressEvent {
    pub phase: String,
    pub percent: u8,
    pub downloaded_bytes: u64,
    pub total_bytes: Option<u64>,
    pub message: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct FlashSegmentPlan {
    pub offset: u32,
    pub offset_hex: String,
    pub file_name: String,
    pub file_path: String,
    pub size: u64,
    pub sha256: String,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct BoardFirmwarePlan {
    pub board: TargetBoard,
    pub board_label: String,
    pub detected_project: Option<String>,
    pub app_version: Option<String>,
    pub idf_version: Option<String>,
    pub supports_upgrade_only: bool,
    pub supports_full_flash: bool,
    pub full_overwrites_nvs: bool,
    pub upgrade_segments: Vec<FlashSegmentPlan>,
    pub full_segments: Vec<FlashSegmentPlan>,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct ResolvedFirmwareBundle {
    pub source_label: String,
    pub package_kind: String, /* "manifest_zip" | "split_bins" | "single_bin" */
    pub version: Option<String>,
    pub flavor: Option<String>,
    pub keyboard_variant: Option<String>,
    pub git_revision: Option<String>,
    pub boards: Vec<BoardFirmwarePlan>,
    pub warnings: Vec<String>,
}

/// Normalize user input (either `owner/repo` or full `https://.../owner/repo`) into clean repository path.
pub fn parse_repo_slug(channel: ReleaseChannel, raw: Option<&str>) -> Result<Option<String>, String> {
    let candidate = raw
        .map(str::trim)
        .filter(|s| !s.is_empty())
        .unwrap_or_else(|| channel.default_repo());

    if candidate.is_empty() {
        return Ok(None);
    }

    let stripped = if let Some(rest) = candidate
        .strip_prefix("https://")
        .or_else(|| candidate.strip_prefix("http://"))
    {
        let mut parts = rest.splitn(2, '/');
        let host = parts.next().unwrap_or_default().to_ascii_lowercase();
        let path = parts.next().unwrap_or_default();
        let expected_host = match channel {
            ReleaseChannel::Github => "github.com",
            ReleaseChannel::Gitee => "gitee.com",
            ReleaseChannel::Cnb => "cnb.cool",
        };
        if !host.ends_with(expected_host) {
            return Err(format!(
                "{} 渠道地址域名应为 {}（当前输入为 {}）",
                channel.label(),
                expected_host,
                host
            ));
        }
        path
    } else {
        candidate
    };

    let mut cleaned = stripped
        .trim_matches('/')
        .split("/-/")
        .next()
        .unwrap_or_default()
        .trim_end_matches("/releases")
        .trim_end_matches(".git")
        .trim_matches('/')
        .to_string();

    if cleaned.is_empty() || !cleaned.contains('/') {
        return Err(format!(
            "仓库路径格式不正确（应如 owner/repo，当前为 \"{candidate}\"）"
        ));
    }

    // GitHub and Gitee strictly use two segments `owner/repo`; CNB supports nested groups `group/sub/repo`.
    if matches!(channel, ReleaseChannel::Github | ReleaseChannel::Gitee) {
        let segs: Vec<&str> = cleaned.split('/').collect();
        if segs.len() >= 2 {
            cleaned = format!("{}/{}", segs[0], segs[1]);
        }
    }

    Ok(Some(cleaned))
}

fn build_http_client(timeout_secs: u64) -> Result<Client, String> {
    Client::builder()
        .user_agent(concat!("LX-Keyboard-Desktop/", env!("CARGO_PKG_VERSION")))
        .timeout(Duration::from_secs(timeout_secs))
        .connect_timeout(Duration::from_secs(12))
        .build()
        .map_err(|e| format!("初始化 HTTP 客户端失败：{e}"))
}

fn is_firmware_asset_name(name: &str, download_url: &str) -> bool {
    let lower = name.to_ascii_lowercase();
    let url_lower = download_url.to_ascii_lowercase();
    // Exclude auto-generated tag source archives (e.g. Gitee `/archive/refs/tags/v1.0.5_patch1.zip`)
    if url_lower.contains("/archive/refs/tags/") || url_lower.contains("/repository/archive/") {
        return false;
    }
    if lower.ends_with(".bin") {
        // Exclude raw bootloader/partition/ota_data/srmodels fragments from top-level one-click list
        if lower.starts_with("bootloader")
            || lower.starts_with("partition")
            || lower.starts_with("ota_data")
            || lower.starts_with("srmodels")
        {
            return false;
        }
        return true;
    }
    if lower.ends_with(".zip") {
        // Exclude source archives, keep firmware bundles
        return !lower.contains("source");
    }
    false
}

/// Infer which target hardware boards a remote Release firmware asset applies to,
/// so the Firmware page can foolproof-filter assets by the currently selected board.
pub fn infer_asset_target_boards(name: &str) -> Vec<TargetBoard> {
    let lower = name.to_ascii_lowercase();
    let has_tok = |tok: &str| {
        lower.contains(&format!("-{tok}-"))
            || lower.contains(&format!("_{tok}_"))
            || lower.contains(&format!("-{tok}."))
            || lower.contains(&format!("_{tok}."))
            || lower.starts_with(&format!("{tok}-"))
            || lower.starts_with(&format!("{tok}_"))
    };

    // 1. Keypad C6 slave coprocessor (ESP32-C6)
    if lower.contains("keypad_c6")
        || lower.contains("keypad-c6")
        || lower.contains("network_adapter")
        || has_tok("c6")
    {
        return vec![TargetBoard::KeypadC6];
    }

    // 2. Keypad P4 main controller only (ESP32-P4)
    if lower.contains("keypad_p4")
        || lower.contains("keypad-p4")
        || lower.contains("lx_keypad")
        || lower.contains("hub_keyboard")
        || has_tok("p4")
    {
        return vec![TargetBoard::Keypad];
    }

    // 3. Combined Keypad bundle (e.g. `LX-Firmware-keypad-v1.0.5_patch1-9013fb7.zip` -> P4 + C6)
    if lower.contains("keypad") {
        return vec![TargetBoard::Keypad, TargetBoard::KeypadC6];
    }

    // 4. Dedicated Knob package / binary
    if lower.contains("lx_knob") || lower.contains("firmware-knob") || has_tok("knob") {
        return vec![TargetBoard::Knob];
    }

    // 5. Dedicated Receiver package / binary
    if lower.contains("lx_receiver") || lower.contains("firmware-receiver") || has_tok("receiver") {
        return vec![TargetBoard::Receiver];
    }

    // 6. Dedicated Keyboard package / binary
    if lower.contains("lx_keyboard")
        || lower.contains("cursor_keyboard")
        || lower.contains("firmware-keyboard")
        || has_tok("keyboard")
    {
        return vec![TargetBoard::Keyboard];
    }

    // 7. Keyboard-specific `no-voice` / `pure` multi-board bundle:
    //    Only differs from the standard bundle on the main keyboard firmware, so bind it to `keyboard`
    //    to avoid showing duplicate keyboard-variant archives when flashing knob or receiver.
    if lower.contains("no-voice")
        || lower.contains("no_voice")
        || lower.contains("novoice")
        || has_tok("pure")
    {
        return vec![TargetBoard::Keyboard];
    }

    // 8. Standard official ESP32-S3 multi-board bundle (`LX-Firmware-v...-modded-...zip`, `nova`, `origin`)
    if lower.contains("firmware") || lower.contains("modded") || has_tok("nova") || has_tok("origin") {
        return vec![
            TargetBoard::Keyboard,
            TargetBoard::Knob,
            TargetBoard::Receiver,
        ];
    }

    // Unknown custom archive: allow across all S3 boards rather than silently losing it
    vec![
        TargetBoard::Keyboard,
        TargetBoard::Knob,
        TargetBoard::Receiver,
    ]
}

pub fn fetch_channel_releases(
    channel: ReleaseChannel,
    repo_override: Option<String>,
) -> Result<ReleaseListResponse, String> {
    let Some(repo) = parse_repo_slug(channel, repo_override.as_deref())? else {
        return Ok(ReleaseListResponse {
            channel,
            repo: String::new(),
            configured: false,
            releases: Vec::new(),
        });
    };

    let client = build_http_client(20)?;

    let api_url = match channel {
        ReleaseChannel::Github => {
            format!("https://api.github.com/repos/{repo}/releases?per_page=15")
        }
        ReleaseChannel::Gitee => {
            format!("https://gitee.com/api/v5/repos/{repo}/releases?page=1&per_page=15&direction=desc")
        }
        ReleaseChannel::Cnb => {
            format!("https://cnb.cool/{repo}/-/releases?page=1&page_size=15")
        }
    };

    let mut req = client.get(&api_url);
    req = match channel {
        ReleaseChannel::Github => req.header("Accept", "application/vnd.github+json"),
        ReleaseChannel::Cnb => req.header("Accept", "application/vnd.cnb.web+json"),
        ReleaseChannel::Gitee => req.header("Accept", "application/json"),
    };

    let resp = req
        .send()
        .map_err(|e| format!("连接 {} 失败：{e}", channel.label()))?;
    let status = resp.status();
    if !status.is_success() {
        let detail = resp.text().unwrap_or_default();
        let brief: String = detail.chars().take(180).collect();
        return Err(format!(
            "{} 返回 HTTP {}（仓库 {}）：{}",
            channel.label(),
            status.as_u16(),
            repo,
            if brief.is_empty() {
                "请确认仓库存在且已公开，或检查网络连接".to_string()
            } else {
                brief
            }
        ));
    }

    let raw_json: serde_json::Value = resp
        .json()
        .map_err(|e| format!("解析 {} Release 列表 JSON 失败：{e}", channel.label()))?;

    let releases = normalize_releases_json(channel, &repo, &raw_json)?;
    Ok(ReleaseListResponse {
        channel,
        repo,
        configured: true,
        releases,
    })
}

pub fn normalize_releases_json(
    channel: ReleaseChannel,
    repo: &str,
    raw: &serde_json::Value,
) -> Result<Vec<ReleaseInfo>, String> {
    let arr = if let Some(a) = raw.as_array() {
        a
    } else if let Some(a) = raw.get("releases").and_then(|v| v.as_array()) {
        a
    } else {
        return Err(format!("{} 返回的 Release 数据不是列表格式", channel.label()));
    };

    let mut out = Vec::new();
    for item in arr {
        let is_draft = item
            .get("draft")
            .or_else(|| item.get("is_draft"))
            .and_then(|v| v.as_bool())
            .unwrap_or(false);
        if is_draft {
            continue;
        }
        let tag_name = item
            .get("tag_name")
            .and_then(|v| v.as_str())
            .or_else(|| {
                item.get("tag_ref")
                    .and_then(|v| v.as_str())
                    .map(|r| r.strip_prefix("refs/tags/").unwrap_or(r))
            })
            .unwrap_or_default()
            .to_string();
        if tag_name.is_empty() {
            continue;
        }
        let name = item
            .get("name")
            .or_else(|| item.get("title"))
            .and_then(|v| v.as_str())
            .filter(|s| !s.trim().is_empty())
            .unwrap_or(&tag_name)
            .to_string();
        let body = item
            .get("body")
            .and_then(|v| v.as_str())
            .unwrap_or_default()
            .to_string();
        let prerelease = item
            .get("prerelease")
            .or_else(|| item.get("is_prerelease"))
            .and_then(|v| v.as_bool())
            .unwrap_or(false);
        let published_at = item
            .get("published_at")
            .or_else(|| item.get("created_at"))
            .and_then(|v| v.as_str())
            .unwrap_or_default()
            .to_string();

        let mut assets = Vec::new();
        if let Some(raw_assets) = item.get("assets").and_then(|v| v.as_array()) {
            for a in raw_assets {
                let asset_name = a
                    .get("name")
                    .and_then(|v| v.as_str())
                    .unwrap_or_default()
                    .to_string();
                if asset_name.is_empty() {
                    continue;
                }
                let size = a
                    .get("size")
                    .or_else(|| a.get("size_in_byte"))
                    .and_then(|v| v.as_u64())
                    .unwrap_or(0);
                let mut dl = a
                    .get("browser_download_url")
                    .or_else(|| a.get("brower_download_url"))
                    .or_else(|| a.get("path"))
                    .or_else(|| a.get("url"))
                    .and_then(|v| v.as_str())
                    .unwrap_or_default()
                    .to_string();

                if channel == ReleaseChannel::Cnb {
                    if dl.starts_with('/') {
                        dl = format!("https://cnb.cool{dl}");
                    } else if dl.is_empty() {
                        dl = format!(
                            "https://cnb.cool/{repo}/-/releases/download/{tag_name}/{asset_name}"
                        );
                    }
                }
                if dl.is_empty() {
                    continue;
                }

                // GitHub API 2025+ provides `digest: "sha256:..."`, CNB provides `hash_algo` + `hash_value`
                let sha256_hint = a
                    .get("digest")
                    .and_then(|v| v.as_str())
                    .and_then(|d| d.strip_prefix("sha256:"))
                    .map(|s| s.to_ascii_lowercase())
                    .or_else(|| {
                        let algo = a.get("hash_algo").and_then(|v| v.as_str()).unwrap_or_default();
                        if algo.eq_ignore_ascii_case("sha256") {
                            a.get("hash_value")
                                .and_then(|v| v.as_str())
                                .map(|s| s.to_ascii_lowercase())
                        } else {
                            None
                        }
                    });

                let is_fw = is_firmware_asset_name(&asset_name, &dl);
                let target_boards = if is_fw {
                    infer_asset_target_boards(&asset_name)
                } else {
                    Vec::new()
                };

                assets.push(ReleaseAssetInfo {
                    is_firmware_candidate: is_fw,
                    target_boards,
                    name: asset_name,
                    size,
                    download_url: dl,
                    sha256_hint,
                });
            }
        }

        out.push(ReleaseInfo {
            tag_name,
            name,
            body,
            prerelease,
            published_at,
            assets,
        });
    }

    Ok(out)
}

fn cache_root_dir() -> Result<PathBuf, String> {
    let dir = std::env::temp_dir().join("lx_keyboard_desktop_fw_cache");
    fs::create_dir_all(&dir).map_err(|e| format!("创建固件缓存目录失败：{e}"))?;
    Ok(dir)
}

fn sha256_bytes(bytes: &[u8]) -> String {
    let mut hasher = Sha256::new();
    hasher.update(bytes);
    let digest = hasher.finalize();
    digest.iter().map(|b| format!("{b:02x}")).collect()
}

pub fn download_and_inspect_asset(
    app: &AppHandle,
    asset_name: String,
    download_url: String,
    expected_sha256: Option<String>,
) -> Result<ResolvedFirmwareBundle, String> {
    let safe_name: String = asset_name
        .chars()
        .map(|c| {
            if c.is_ascii_alphanumeric() || matches!(c, '.' | '-' | '_') {
                c
            } else {
                '_'
            }
        })
        .collect();
    if !safe_name.to_ascii_lowercase().ends_with(".zip")
        && !safe_name.to_ascii_lowercase().ends_with(".bin")
    {
        return Err("仅支持下载并解析 .zip 固件压缩包或 .bin 固件镜像。".to_string());
    }

    let dest_dir = cache_root_dir()?.join("downloads");
    fs::create_dir_all(&dest_dir).map_err(|e| format!("创建下载目录失败：{e}"))?;
    let dest_path = dest_dir.join(&safe_name);

    let _ = app.emit(
        "lx://firmware-download-progress",
        DownloadProgressEvent {
            phase: "connecting".to_string(),
            percent: 0,
            downloaded_bytes: 0,
            total_bytes: None,
            message: format!("正在连接下载源：{asset_name}"),
        },
    );

    let client = build_http_client(300)?;
    let mut resp = client
        .get(&download_url)
        .header("Accept", "application/octet-stream")
        .send()
        .map_err(|e| format!("下载固件失败：{e}"))?;

    if !resp.status().is_success() {
        return Err(format!(
            "下载固件返回 HTTP {}：请检查网络或切换下载渠道",
            resp.status().as_u16()
        ));
    }

    let total_bytes = resp.content_length();
    let part_path = dest_dir.join(format!("{safe_name}.part"));
    let mut out_file =
        File::create(&part_path).map_err(|e| format!("写入本地缓存文件失败：{e}"))?;
    let mut hasher = Sha256::new();
    let mut downloaded: u64 = 0;
    let mut buf = [0u8; 32 * 1024];
    let mut last_percent: u8 = 0;

    loop {
        let n = resp
            .read(&mut buf)
            .map_err(|e| format!("读取下载数据流中断：{e}"))?;
        if n == 0 {
            break;
        }
        out_file
            .write_all(&buf[..n])
            .map_err(|e| format!("写入固件文件失败：{e}"))?;
        hasher.update(&buf[..n]);
        downloaded += n as u64;

        let pct = total_bytes
            .filter(|&t| t > 0)
            .map(|t| ((downloaded * 100) / t).min(100) as u8)
            .unwrap_or(50);

        if pct != last_percent || downloaded == total_bytes.unwrap_or(0) {
            last_percent = pct;
            let _ = app.emit(
                "lx://firmware-download-progress",
                DownloadProgressEvent {
                    phase: "downloading".to_string(),
                    percent: pct,
                    downloaded_bytes: downloaded,
                    total_bytes,
                    message: format!("正在下载 {asset_name} ({pct}%)"),
                },
            );
        }
    }
    out_file.flush().ok();
    drop(out_file);

    let actual_sha256: String = hasher
        .finalize()
        .iter()
        .map(|b| format!("{b:02x}"))
        .collect();

    if let Some(expected) = expected_sha256.as_deref().filter(|s| !s.trim().is_empty()) {
        if !actual_sha256.eq_ignore_ascii_case(expected.trim()) {
            let _ = fs::remove_file(&part_path);
            return Err(format!(
                "下载文件 SHA-256 校验不一致（期望 {}，实际 {}），已中止以保护设备。",
                expected, actual_sha256
            ));
        }
    }

    if dest_path.exists() {
        let _ = fs::remove_file(&dest_path);
    }
    fs::rename(&part_path, &dest_path).map_err(|e| format!("保存固件缓存失败：{e}"))?;

    let _ = app.emit(
        "lx://firmware-download-progress",
        DownloadProgressEvent {
            phase: "inspecting".to_string(),
            percent: 100,
            downloaded_bytes: downloaded,
            total_bytes: Some(downloaded),
            message: "下载完成，正在校验固件包与分区结构…".to_string(),
        },
    );

    inspect_local_firmware(vec![dest_path.to_string_lossy().to_string()])
}

pub fn pick_local_firmware_files() -> Result<Option<ResolvedFirmwareBundle>, String> {
    let picked = rfd::FileDialog::new()
        .set_title("选择蓝星固件包 (.zip) 或固件镜像 (.bin，支持多选)")
        .add_filter("ESP32-S3 固件 (*.zip, *.bin)", &["zip", "bin"])
        .pick_files();

    let Some(paths) = picked else {
        return Ok(None);
    };
    if paths.is_empty() {
        return Ok(None);
    }

    let str_paths = paths
        .into_iter()
        .map(|p| p.to_string_lossy().to_string())
        .collect();
    let bundle = inspect_local_firmware(str_paths)?;
    Ok(Some(bundle))
}

#[derive(Debug, Clone)]
pub struct ParsedEspAppMeta {
    pub chip_id: u16,
    pub project_name: String,
    pub version: String,
    pub idf_version: String,
    pub board: Option<TargetBoard>,
}

fn read_cstr(slice: &[u8]) -> String {
    let end = slice.iter().position(|&b| b == 0).unwrap_or(slice.len());
    String::from_utf8_lossy(&slice[..end]).trim().to_string()
}

pub fn supported_chip_label(chip_id: u16) -> Option<&'static str> {
    match chip_id {
        ESP32S3_CHIP_ID => Some("ESP32-S3"),
        ESP32P4_CHIP_ID => Some("ESP32-P4"),
        ESP32C6_CHIP_ID => Some("ESP32-C6"),
        _ => None,
    }
}

/// Inspect an ESP-IDF image buffer at `base_offset` (0 for standalone app `.bin`, `0x10000` inside merged factory `.bin`).
pub fn parse_esp32s3_app_at(bytes: &[u8], base_offset: usize) -> Result<Option<ParsedEspAppMeta>, String> {
    if bytes.len() < base_offset + 0x20 + 144 {
        return Ok(None);
    }
    let slice = &bytes[base_offset..];
    if slice[0] != ESP_IMAGE_MAGIC {
        return Ok(None);
    }
    let chip_id = u16::from_le_bytes([slice[12], slice[13]]);
    let app_magic = u32::from_le_bytes([slice[0x20], slice[0x21], slice[0x22], slice[0x23]]);
    if app_magic != ESP_APP_DESC_MAGIC {
        return Ok(None);
    }
    if supported_chip_label(chip_id).is_none() {
        return Err(format!(
            "固件目标芯片不支持（Chip ID 0x{chip_id:04x}，仅支持 ESP32-S3 0x0009 / ESP32-P4 0x0012 / ESP32-C6 0x000D）。"
        ));
    }
    let version = read_cstr(&slice[0x30..0x50]);
    let project_name = read_cstr(&slice[0x50..0x70]);
    let idf_version = read_cstr(&slice[0x90..0xB0]);
    let board = TargetBoard::from_project_name(&project_name).or(match chip_id {
        ESP32P4_CHIP_ID => Some(TargetBoard::Keypad),
        ESP32C6_CHIP_ID => Some(TargetBoard::KeypadC6),
        _ => None,
    });

    Ok(Some(ParsedEspAppMeta {
        chip_id,
        project_name,
        version,
        idf_version,
        board,
    }))
}

/// Probe candidate factory app offsets (`0x10000` for keyboard/receiver/keypad, `0x20000` for knob) inside a `0x0` merged image.
pub fn parse_merged_esp32s3_app(bytes: &[u8]) -> Result<Option<(u32, ParsedEspAppMeta)>, String> {
    for &offset in &[0x10000usize, 0x20000usize] {
        if let Some(meta) = parse_esp32s3_app_at(bytes, offset)? {
            return Ok(Some((offset as u32, meta)));
        }
    }
    Ok(None)
}

fn detect_bootloader_chip_id(bytes: &[u8]) -> Result<Option<u16>, String> {
    // ESP32-S3 / ESP32-C6 bootloaders start at 0x0; ESP32-P4 merged factory images pad 0x0..0x2000 with 0xFF and place bootloader at 0x2000
    for &off in &[0usize, 0x2000usize] {
        if bytes.len() < off + 24 {
            continue;
        }
        if bytes[off] == ESP_IMAGE_MAGIC {
            let chip_id = u16::from_le_bytes([bytes[off + 12], bytes[off + 13]]);
            if supported_chip_label(chip_id).is_none() {
                return Err(format!(
                    "引导程序芯片类型不支持（Chip ID 0x{chip_id:04x}，仅支持 ESP32-S3 / ESP32-P4 / ESP32-C6）。"
                ));
            }
            return Ok(Some(chip_id));
        }
    }
    Ok(None)
}

fn verify_esp32s3_bootloader_header(bytes: &[u8]) -> Result<bool, String> {
    Ok(detect_bootloader_chip_id(bytes)?.is_some())
}

#[derive(Debug, Deserialize)]
struct PackageManifest {
    version: Option<String>,
    flavor: Option<String>,
    keyboard_variant: Option<String>,
    git_revision: Option<String>,
    boards: HashMap<String, ManifestBoardEntry>,
}

#[derive(Debug, Deserialize)]
struct ManifestBoardEntry {
    file: String,
    address: String,
    sha256: String,
    #[serde(default)]
    segments: Vec<ManifestSegmentEntry>,
}

#[derive(Debug, Deserialize)]
struct ManifestSegmentEntry {
    offset: String,
    file: String,
    size: usize,
    sha256: String,
}

fn parse_hex_or_dec_u32(s: &str) -> Result<u32, String> {
    let trimmed = s.trim();
    if let Some(hex) = trimmed.strip_prefix("0x").or_else(|| trimmed.strip_prefix("0X")) {
        u32::from_str_radix(hex, 16).map_err(|e| format!("无效的十六进制烧录偏移 {s}：{e}"))
    } else {
        trimmed
            .parse::<u32>()
            .map_err(|e| format!("无效的烧录偏移 {s}：{e}"))
    }
}

pub fn inspect_local_firmware(paths: Vec<String>) -> Result<ResolvedFirmwareBundle, String> {
    if paths.is_empty() {
        return Err("未选择任何固件文件。".to_string());
    }

    if paths.len() == 1 && paths[0].to_ascii_lowercase().ends_with(".zip") {
        return inspect_zip_package(Path::new(&paths[0]));
    }

    for p in &paths {
        if p.to_ascii_lowercase().ends_with(".zip") {
            return Err("选择 .zip 固件包时请一次只选择一个压缩包，或选择多个独立的 .bin 分区文件。".to_string());
        }
    }

    let file_paths: Vec<PathBuf> = paths.iter().map(PathBuf::from).collect();
    inspect_bin_files(&file_paths, None)
}

fn inspect_zip_package(zip_path: &Path) -> Result<ResolvedFirmwareBundle, String> {
    let file = File::open(zip_path).map_err(|e| format!("打开固件压缩包失败：{e}"))?;
    let mut archive =
        zip::ZipArchive::new(file).map_err(|e| format!("解析 ZIP 压缩包失败：{e}"))?;

    let zip_stem = zip_path
        .file_stem()
        .and_then(|s| s.to_str())
        .unwrap_or("pkg");
    let extract_dir = cache_root_dir()?
        .join("extracted")
        .join(format!("{zip_stem}_{}", archive.len()));
    if extract_dir.exists() {
        let _ = fs::remove_dir_all(&extract_dir);
    }
    fs::create_dir_all(&extract_dir).map_err(|e| format!("创建解压目录失败：{e}"))?;

    let mut manifest_path: Option<PathBuf> = None;
    let mut extracted_bins: Vec<PathBuf> = Vec::new();

    for idx in 0..archive.len() {
        let mut entry = archive
            .by_index(idx)
            .map_err(|e| format!("读取压缩包条目失败：{e}"))?;
        if entry.is_dir() {
            continue;
        }
        let Some(rel_path) = entry.enclosed_name().map(|p| p.to_path_buf()) else {
            continue;
        };
        let file_name = rel_path
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or_default()
            .to_ascii_lowercase();

        if file_name == "manifest.json" || file_name.ends_with(".bin") {
            let out_path = extract_dir.join(&rel_path);
            if let Some(parent) = out_path.parent() {
                fs::create_dir_all(parent).map_err(|e| format!("创建解压子目录失败：{e}"))?;
            }
            let mut out =
                File::create(&out_path).map_err(|e| format!("解压文件失败：{e}"))?;
            std::io::copy(&mut entry, &mut out)
                .map_err(|e| format!("写入解压文件失败：{e}"))?;

            if file_name == "manifest.json" {
                manifest_path = Some(out_path);
            } else if file_name.ends_with(".bin") {
                extracted_bins.push(out_path);
            }
        }
    }

    let source_label = zip_path
        .file_name()
        .and_then(|s| s.to_str())
        .unwrap_or("firmware.zip")
        .to_string();

    if let Some(m_path) = manifest_path {
        let m_root = m_path.parent().unwrap_or(&extract_dir);
        let text =
            fs::read_to_string(&m_path).map_err(|e| format!("读取 manifest.json 失败：{e}"))?;
        let manifest: PackageManifest = serde_json::from_str(&text)
            .map_err(|e| format!("解析 manifest.json 格式失败：{e}"))?;
        return build_bundle_from_manifest(source_label, m_root, manifest);
    }

    if extracted_bins.is_empty() {
        return Err("该 ZIP 压缩包内未找到任何 .bin 固件文件。".to_string());
    }

    inspect_bin_files(&extracted_bins, Some(source_label))
}

fn build_bundle_from_manifest(
    source_label: String,
    root_dir: &Path,
    manifest: PackageManifest,
) -> Result<ResolvedFirmwareBundle, String> {
    let ordered_boards = [
        TargetBoard::Keyboard,
        TargetBoard::Knob,
        TargetBoard::Receiver,
        TargetBoard::Keypad,
        TargetBoard::KeypadC6,
    ];
    let mut boards_out = Vec::new();
    let mut warnings = Vec::new();

    for board in ordered_boards {
        let Some(entry) = manifest.boards.get(board.as_key()) else {
            continue;
        };
        let bin_path = root_dir.join(&entry.file);
        let bytes = fs::read(&bin_path)
            .map_err(|e| format!("固件包缺少 {} ({e})", entry.file))?;
        let actual_sha = sha256_bytes(&bytes);
        if !actual_sha.eq_ignore_ascii_case(&entry.sha256) {
            return Err(format!(
                "{} SHA-256 校验失败（清单 {} != 实际 {}）",
                entry.file, entry.sha256, actual_sha
            ));
        }
        let base_addr = parse_hex_or_dec_u32(&entry.address)?;
        let mut app_meta = if base_addr == 0 {
            parse_merged_esp32s3_app(&bytes)?.map(|(_, m)| m)
        } else {
            parse_esp32s3_app_at(&bytes, 0)?
        };

        let full_seg = FlashSegmentPlan {
            offset: base_addr,
            offset_hex: format!("0x{base_addr:X}"),
            file_name: entry.file.clone(),
            file_path: bin_path.to_string_lossy().to_string(),
            size: bytes.len() as u64,
            sha256: actual_sha,
        };

        // 如果 manifest 提供了主程序段（键盘/接收器 0x10000，旋钮 0x20000）的精确偏移、长度和 SHA-256，切出纯 App 镜像用于「仅升级主程序（保留配置）」
        let mut upgrade_segments = Vec::new();
        for seg in &entry.segments {
            let seg_off = parse_hex_or_dec_u32(&seg.offset)?;
            let seg_off_usize = seg_off as usize;
            if seg_off >= 0x10000 && base_addr == 0 && bytes.len() >= seg_off_usize + seg.size {
                let slice = &bytes[seg_off_usize..seg_off_usize + seg.size];
                if let Some(seg_app_meta) = parse_esp32s3_app_at(slice, 0)? {
                    let slice_sha = sha256_bytes(slice);
                    if slice_sha.eq_ignore_ascii_case(&seg.sha256) {
                        app_meta = Some(seg_app_meta);
                        let sliced_name = format!(
                            "{}-app-0x{seg_off:x}.bin",
                            board.as_key()
                        );
                        let sliced_path = root_dir.join(&sliced_name);
                        fs::write(&sliced_path, slice)
                            .map_err(|e| format!("提取主程序分区镜像失败：{e}"))?;
                        upgrade_segments.push(FlashSegmentPlan {
                            offset: seg_off,
                            offset_hex: format!("0x{seg_off:X}"),
                            file_name: seg.file.clone(),
                            file_path: sliced_path.to_string_lossy().to_string(),
                            size: seg.size as u64,
                            sha256: slice_sha,
                        });
                    } else {
                        warnings.push(format!(
                            "{} 的 0x{seg_off:X} 应用段哈希不匹配，已禁用仅升级模式",
                            entry.file
                        ));
                    }
                }
            }
        }

        boards_out.push(BoardFirmwarePlan {
            board,
            board_label: board.label().to_string(),
            detected_project: app_meta.as_ref().map(|m| m.project_name.clone()),
            app_version: app_meta
                .as_ref()
                .map(|m| m.version.clone())
                .or_else(|| manifest.version.clone()),
            idf_version: app_meta.as_ref().map(|m| m.idf_version.clone()),
            supports_upgrade_only: !upgrade_segments.is_empty(),
            supports_full_flash: true,
            full_overwrites_nvs: true,
            upgrade_segments,
            full_segments: vec![full_seg],
        });
    }

    if boards_out.is_empty() {
        return Err("manifest.json 中未包含任何可识别的设备固件（keyboard / knob / receiver）。".to_string());
    }

    Ok(ResolvedFirmwareBundle {
        source_label,
        package_kind: "manifest_zip".to_string(),
        version: manifest.version,
        flavor: manifest.flavor,
        keyboard_variant: manifest.keyboard_variant,
        git_revision: manifest.git_revision,
        boards: boards_out,
        warnings,
    })
}

fn known_split_filename_offset(lower_name: &str) -> Option<u32> {
    match lower_name {
        "bootloader.bin" => Some(0x0),
        "partition-table.bin" | "partitions.bin" => Some(0x8000),
        "ota_data_initial.bin" => Some(0xD000),
        "cursor_keyboard.bin"
        | "lx_keyboard.bin"
        | "lx_receiver.bin"
        | "lx_keypad.bin"
        | "hub_keyboard.bin"
        | "network_adapter.bin" => Some(0x10000),
        "lx_knob_idf.bin" => Some(0x20000),
        "storage.bin" => Some(0x700000),
        "srmodels.bin" => Some(0x900000),
        _ => None,
    }
}

fn infer_board_from_filename(lower_name: &str) -> Option<TargetBoard> {
    if lower_name.contains("keypad_c6") || lower_name.contains("c6_slave") || lower_name.contains("network_adapter") {
        Some(TargetBoard::KeypadC6)
    } else if lower_name.contains("keypad") || lower_name.contains("hub_keyboard") {
        Some(TargetBoard::Keypad)
    } else if lower_name.contains("keyboard") {
        Some(TargetBoard::Keyboard)
    } else if lower_name.contains("knob") {
        Some(TargetBoard::Knob)
    } else if lower_name.contains("receiver") {
        Some(TargetBoard::Receiver)
    } else {
        None
    }
}

fn infer_keyboard_variant(version: Option<&str>, lower_name: &str) -> Option<String> {
    let ver_low = version.unwrap_or_default().to_ascii_lowercase();
    if ver_low.contains("pure") || lower_name.contains("pure") {
        Some("pure".to_string())
    } else if ver_low.contains("no-voice")
        || ver_low.contains("novoice")
        || lower_name.contains("no-voice")
        || lower_name.contains("novoice")
    {
        Some("no-voice".to_string())
    } else if ver_low.contains("nova") || lower_name.contains("nova") {
        Some("nova".to_string())
    } else {
        None
    }
}

fn inspect_bin_files(
    bin_paths: &[PathBuf],
    source_override: Option<String>,
) -> Result<ResolvedFirmwareBundle, String> {
    let mut warnings = Vec::new();

    // Case 1: Single `.bin` file (either merged factory `0x0` or standalone app `0x10000`)
    if bin_paths.len() == 1 {
        let p = &bin_paths[0];
        let file_name = p
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or("firmware.bin")
            .to_string();
        let lower_name = file_name.to_ascii_lowercase();
        let bytes = fs::read(p).map_err(|e| format!("读取固件文件 {file_name} 失败：{e}"))?;
        if bytes.is_empty() {
            return Err("所选固件文件为空。".to_string());
        }
        let sha = sha256_bytes(&bytes);

        // 1A: Standalone app image (`0xABCD5432` at `+0x20`)
        if let Some(app_meta) = parse_esp32s3_app_at(&bytes, 0)? {
            let board = app_meta
                .board
                .or_else(|| infer_board_from_filename(&lower_name))
                .unwrap_or(TargetBoard::Keyboard);
            if app_meta.board.is_none() {
                warnings.push(format!(
                    "未能从应用头识别工程名 ({})，请确认目标设备选择无误。",
                    app_meta.project_name
                ));
            }
            let app_offset = board.default_app_offset();
            let seg = FlashSegmentPlan {
                offset: app_offset,
                offset_hex: format!("0x{app_offset:X}"),
                file_name: file_name.clone(),
                file_path: p.to_string_lossy().to_string(),
                size: bytes.len() as u64,
                sha256: sha,
            };
            let kb_variant = if board == TargetBoard::Keyboard {
                infer_keyboard_variant(Some(&app_meta.version), &lower_name)
            } else {
                None
            };
            return Ok(ResolvedFirmwareBundle {
                source_label: source_override.unwrap_or(file_name),
                package_kind: "single_bin".to_string(),
                version: Some(app_meta.version.clone()),
                flavor: None,
                keyboard_variant: kb_variant,
                git_revision: None,
                boards: vec![BoardFirmwarePlan {
                    board,
                    board_label: board.label().to_string(),
                    detected_project: Some(app_meta.project_name),
                    app_version: Some(app_meta.version),
                    idf_version: Some(app_meta.idf_version),
                    supports_upgrade_only: true,
                    supports_full_flash: false,
                    full_overwrites_nvs: false,
                    upgrade_segments: vec![seg],
                    full_segments: Vec::new(),
                }],
                warnings,
            });
        }

        // 1B: Merged factory image (`0xE9` bootloader at `0x0` + `0xABCD5432` app at `0x10000` or `0x20000`)
        if verify_esp32s3_bootloader_header(&bytes)? {
            if let Some((_, app_meta)) = parse_merged_esp32s3_app(&bytes)? {
                let board = app_meta
                    .board
                    .or_else(|| infer_board_from_filename(&lower_name))
                    .unwrap_or(TargetBoard::Keyboard);
                let full_seg = FlashSegmentPlan {
                    offset: 0x0,
                    offset_hex: "0x0".to_string(),
                    file_name: file_name.clone(),
                    file_path: p.to_string_lossy().to_string(),
                    size: bytes.len() as u64,
                    sha256: sha,
                };
                let kb_variant = if board == TargetBoard::Keyboard {
                    infer_keyboard_variant(Some(&app_meta.version), &lower_name)
                } else {
                    None
                };
                return Ok(ResolvedFirmwareBundle {
                    source_label: source_override.unwrap_or(file_name),
                    package_kind: "single_bin".to_string(),
                    version: Some(app_meta.version.clone()),
                    flavor: None,
                    keyboard_variant: kb_variant,
                    git_revision: None,
                    boards: vec![BoardFirmwarePlan {
                        board,
                        board_label: board.label().to_string(),
                        detected_project: Some(app_meta.project_name),
                        app_version: Some(app_meta.version),
                        idf_version: Some(app_meta.idf_version),
                        supports_upgrade_only: false,
                        supports_full_flash: true,
                        full_overwrites_nvs: true,
                        upgrade_segments: Vec::new(),
                        full_segments: vec![full_seg],
                    }],
                    warnings,
                });
            }
        }
    }

    // Case 2: Multiple split `.bin` files (or ZIP containing multiple `.bin` files without `manifest.json`)
    // First check if the directory actually holds multiple `*-factory.bin` merged files (one per board)!
    let mut factory_plans: Vec<BoardFirmwarePlan> = Vec::new();
    let mut split_segments: Vec<FlashSegmentPlan> = Vec::new();
    let mut detected_app: Option<ParsedEspAppMeta> = None;
    let mut detected_app_offset: Option<u32> = None;

    for p in bin_paths {
        let file_name = p
            .file_name()
            .and_then(|s| s.to_str())
            .unwrap_or("part.bin")
            .to_string();
        let lower_name = file_name.to_ascii_lowercase();
        if lower_name == "cursor_keyboard_full_16mb.bin" && bin_paths.len() > 1 {
            // 社区包若同时附带分立文件与 16MB 合并包，优先使用分立文件以同时支持仅升级与全量写入
            continue;
        }

        let bytes = fs::read(p).map_err(|e| format!("读取 {file_name} 失败：{e}"))?;
        let sha = sha256_bytes(&bytes);

        // Check if this is a merged `0x0` factory binary
        if bytes.len() > 0x10100 && verify_esp32s3_bootloader_header(&bytes)? {
            if let Some((_, app_meta)) = parse_merged_esp32s3_app(&bytes)? {
                if let Some(board) = app_meta
                    .board
                    .or_else(|| infer_board_from_filename(&lower_name))
                {
                    factory_plans.push(BoardFirmwarePlan {
                        board,
                        board_label: board.label().to_string(),
                        detected_project: Some(app_meta.project_name),
                        app_version: Some(app_meta.version),
                        idf_version: Some(app_meta.idf_version),
                        supports_upgrade_only: false,
                        supports_full_flash: true,
                        full_overwrites_nvs: true,
                        upgrade_segments: Vec::new(),
                        full_segments: vec![FlashSegmentPlan {
                            offset: 0x0,
                            offset_hex: "0x0".to_string(),
                            file_name,
                            file_path: p.to_string_lossy().to_string(),
                            size: bytes.len() as u64,
                            sha256: sha,
                        }],
                    });
                    continue;
                }
            }
        }

        // Otherwise map as split partition file
        let offset = if let Some(app_meta) = parse_esp32s3_app_at(&bytes, 0)? {
            let app_off = app_meta
                .board
                .or_else(|| infer_board_from_filename(&lower_name))
                .map(|b| b.default_app_offset())
                .unwrap_or(0x10000);
            detected_app = Some(app_meta);
            detected_app_offset = Some(app_off);
            app_off
        } else if let Some(known_off) = known_split_filename_offset(&lower_name) {
            if known_off == 0x0 {
                match detect_bootloader_chip_id(&bytes)? {
                    Some(ESP32P4_CHIP_ID) => 0x2000,
                    Some(_) => 0x0,
                    None => return Err(format!("{file_name} 不是有效的 ESP 引导程序镜像。")),
                }
            } else {
                known_off
            }
        } else {
            warnings.push(format!("已跳过未识别偏移量的文件：{file_name}"));
            continue;
        };

        split_segments.push(FlashSegmentPlan {
            offset,
            offset_hex: format!("0x{offset:X}"),
            file_name,
            file_path: p.to_string_lossy().to_string(),
            size: bytes.len() as u64,
            sha256: sha,
        });
    }

    if !factory_plans.is_empty() && split_segments.is_empty() {
        let ver = factory_plans.first().and_then(|b| b.app_version.clone());
        return Ok(ResolvedFirmwareBundle {
            source_label: source_override
                .unwrap_or_else(|| format!("已选择 {} 个合并固件镜像", factory_plans.len())),
            package_kind: "manifest_zip".to_string(),
            version: ver,
            flavor: None,
            keyboard_variant: None,
            git_revision: None,
            boards: factory_plans,
            warnings,
        });
    }

    split_segments.sort_by_key(|s| s.offset);
    split_segments.dedup_by_key(|s| s.offset);

    let target_app_off = detected_app_offset.unwrap_or(0x10000);
    let upgrade_segments: Vec<FlashSegmentPlan> = split_segments
        .iter()
        .filter(|s| s.offset == target_app_off)
        .cloned()
        .collect();

    if upgrade_segments.is_empty() && split_segments.is_empty() {
        return Err("未能识别出有效的 ESP32-S3 固件镜像（需要包含主程序 .bin、合并 *-factory.bin 或标准分区文件）。".to_string());
    }

    let board = detected_app
        .as_ref()
        .and_then(|m| m.board)
        .unwrap_or(TargetBoard::Keyboard);
    let has_bootloader_and_part = split_segments
        .iter()
        .any(|s| s.offset == 0x0 || s.offset == 0x2000)
        && split_segments.iter().any(|s| s.offset == 0x8000)
        && !upgrade_segments.is_empty();

    let version = detected_app.as_ref().map(|m| m.version.clone());
    let kb_variant = if board == TargetBoard::Keyboard {
        infer_keyboard_variant(version.as_deref(), source_override.as_deref().unwrap_or_default().to_ascii_lowercase().as_str())
    } else {
        None
    };
    let plan = BoardFirmwarePlan {
        board,
        board_label: board.label().to_string(),
        detected_project: detected_app.as_ref().map(|m| m.project_name.clone()),
        app_version: version.clone(),
        idf_version: detected_app.as_ref().map(|m| m.idf_version.clone()),
        supports_upgrade_only: !upgrade_segments.is_empty(),
        supports_full_flash: has_bootloader_and_part || split_segments.len() > 1,
        full_overwrites_nvs: false,
        upgrade_segments,
        full_segments: split_segments,
    };

    Ok(ResolvedFirmwareBundle {
        source_label: source_override
            .unwrap_or_else(|| format!("已选择 {} 个固件分区文件", bin_paths.len())),
        package_kind: "split_bins".to_string(),
        version,
        flavor: None,
        keyboard_variant: kb_variant,
        git_revision: None,
        boards: vec![plan],
        warnings,
    })
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn parses_repo_slugs_across_three_channels() {
        assert_eq!(
            parse_repo_slug(ReleaseChannel::Github, None).unwrap(),
            Some("NayaCcR/LX-Keyboard-Enhanced".to_string())
        );
        assert_eq!(
            parse_repo_slug(
                ReleaseChannel::Github,
                Some("https://github.com/NayaCcR/LX-Keyboard-Enhanced/releases")
            )
            .unwrap(),
            Some("NayaCcR/LX-Keyboard-Enhanced".to_string())
        );
        assert_eq!(
            parse_repo_slug(ReleaseChannel::Gitee, None).unwrap(),
            Some("liu-xueyang/LX-Keyboard-Enhanced".to_string())
        );
        assert_eq!(
            parse_repo_slug(ReleaseChannel::Cnb, None).unwrap(),
            Some("NayaCcR/LX-Keyboard-Enhanced".to_string())
        );
        assert_eq!(
            parse_repo_slug(
                ReleaseChannel::Gitee,
                Some("https://gitee.com/qingxnn/lanxing-keyboard-mg-g.git")
            )
            .unwrap(),
            Some("qingxnn/lanxing-keyboard-mg-g".to_string())
        );
        assert_eq!(
            parse_repo_slug(
                ReleaseChannel::Cnb,
                Some("https://cnb.cool/nayaccr/lx/lx-keyboard/-/releases")
            )
            .unwrap(),
            Some("nayaccr/lx/lx-keyboard".to_string())
        );
        assert!(parse_repo_slug(
            ReleaseChannel::Gitee,
            Some("https://github.com/NayaCcR/LX-Keyboard-Enhanced")
        )
        .is_err());
    }

    #[test]
    fn normalizes_cnb_and_github_release_payloads() {
        // Real CNB public web+json payload (`Accept: application/vnd.cnb.web+json`)
        let cnb_web_sample = serde_json::json!({
            "releases": [
                {
                    "tag_ref": "refs/tags/v1.1.0",
                    "title": "LX v1.1.0 Phase B",
                    "body": "Changelog",
                    "is_draft": false,
                    "is_prerelease": true,
                    "published_at": "2026-12-28T00:00:00Z",
                    "assets": [
                        {
                            "name": "LX-Firmware-modded.zip",
                            "size_in_byte": 2048000,
                            "path": "/NayaCcR/LX-Keyboard-Enhanced/-/releases/download/v1.1.0/LX-Firmware-modded.zip",
                            "hash_algo": "sha256",
                            "hash_value": "ABCDEF1234"
                        }
                    ]
                },
                {
                    "tag_ref": "refs/tags/v1.1.0-draft",
                    "title": "Draft",
                    "is_draft": true,
                    "is_prerelease": false,
                    "assets": []
                }
            ],
            "release_count": 1,
            "tag_count": 4
        });

        let list = normalize_releases_json(
            ReleaseChannel::Cnb,
            "NayaCcR/LX-Keyboard-Enhanced",
            &cnb_web_sample,
        )
        .unwrap();
        assert_eq!(list.len(), 1);
        assert_eq!(list[0].tag_name, "v1.1.0");
        assert_eq!(list[0].name, "LX v1.1.0 Phase B");
        assert!(list[0].prerelease);
        assert_eq!(list[0].assets[0].size, 2048000);
        assert_eq!(
            list[0].assets[0].download_url,
            "https://cnb.cool/NayaCcR/LX-Keyboard-Enhanced/-/releases/download/v1.1.0/LX-Firmware-modded.zip"
        );
        assert_eq!(list[0].assets[0].sha256_hint.as_deref(), Some("abcdef1234"));
        assert!(list[0].assets[0].is_firmware_candidate);
    }

    #[test]
    fn parses_esp32s3_app_descriptor_and_rejects_wrong_chip() {
        let mut fake = vec![0u8; 0x120];
        fake[0] = 0xE9;
        fake[12..14].copy_from_slice(&0x0009u16.to_le_bytes()); // ESP32-S3
        fake[0x20..0x24].copy_from_slice(&0xABCD_5432u32.to_le_bytes());
        fake[0x30..0x36].copy_from_slice(b"0.3.0\0");
        fake[0x50..0x5C].copy_from_slice(b"lx_keyboard\0");
        fake[0x90..0x97].copy_from_slice(b"v5.5.6\0");

        let meta = parse_esp32s3_app_at(&fake, 0)
            .expect("valid header")
            .expect("has app desc");
        assert_eq!(meta.board, Some(TargetBoard::Keyboard));
        assert_eq!(meta.version, "0.3.0");
        assert_eq!(meta.idf_version, "v5.5.6");

        // Wrong chip ID (e.g. ESP32 = 0x0000) must fail
        fake[12..14].copy_from_slice(&0x0000u16.to_le_bytes());
        assert!(parse_esp32s3_app_at(&fake, 0).is_err());

        // ESP32-P4 keypad image (`0x0012`) must resolve to TargetBoard::Keypad
        fake[12..14].copy_from_slice(&0x0012u16.to_le_bytes());
        fake[0x50..0x5C].fill(0);
        fake[0x50..0x5A].copy_from_slice(b"lx_keypad\0");
        let p4 = parse_esp32s3_app_at(&fake, 0).unwrap().unwrap();
        assert_eq!(p4.board, Some(TargetBoard::Keypad));
        assert_eq!(p4.chip_id, ESP32P4_CHIP_ID);

        // ESP32-C6 slave image (`0x000D`) must resolve to TargetBoard::KeypadC6
        fake[12..14].copy_from_slice(&0x000Du16.to_le_bytes());
        fake[0x50..0x60].copy_from_slice(b"network_adapter\0");
        let c6 = parse_esp32s3_app_at(&fake, 0).unwrap().unwrap();
        assert_eq!(c6.board, Some(TargetBoard::KeypadC6));
        assert_eq!(c6.chip_id, ESP32C6_CHIP_ID);

        // ESP32-P4 bootloader header detection at 0x0 (split) and 0x2000 (merged)
        let mut p4_boot = vec![0u8; 64];
        p4_boot[0] = 0xE9;
        p4_boot[12..14].copy_from_slice(&ESP32P4_CHIP_ID.to_le_bytes());
        assert_eq!(detect_bootloader_chip_id(&p4_boot).unwrap(), Some(ESP32P4_CHIP_ID));
    }

    #[test]
    fn detects_knob_app_at_0x20000_in_merged_factory_image() {
        let mut merged = vec![0xFFu8; 0x20200];
        // Bootloader header at 0x0
        merged[0] = 0xE9;
        merged[12..14].copy_from_slice(&0x0009u16.to_le_bytes());
        // Knob app header at 0x20000
        let app = &mut merged[0x20000..0x20120];
        app[0] = 0xE9;
        app[12..14].copy_from_slice(&0x0009u16.to_le_bytes());
        app[0x20..0x24].copy_from_slice(&0xABCD_5432u32.to_le_bytes());
        app[0x30..0x36].copy_from_slice(b"1.0.2\0");
        app[0x50..0x5C].copy_from_slice(b"lx_knob_idf\0");
        app[0x90..0x97].copy_from_slice(b"v5.5.6\0");

        let (offset, meta) = parse_merged_esp32s3_app(&merged)
            .expect("valid merged image")
            .expect("knob app found");
        assert_eq!(offset, 0x20000);
        assert_eq!(meta.board, Some(TargetBoard::Knob));
        assert_eq!(meta.version, "1.0.2");
        assert_eq!(TargetBoard::Knob.default_app_offset(), 0x20000);
        assert_eq!(TargetBoard::Keyboard.default_app_offset(), 0x10000);
    }

    #[test]
    fn filters_and_classifies_remote_assets_by_target_board() {
        // Gitee auto-generated tag source archive must NOT be treated as firmware
        assert!(!is_firmware_asset_name(
            "v1.0.5_patch1.zip",
            "https://gitee.com/liu-xueyang/LX-Keyboard-Enhanced/archive/refs/tags/v1.0.5_patch1.zip"
        ));
        assert!(!is_firmware_asset_name(
            "LX-Keyboard-source-v1.0.5_patch1-9013fb7.zip",
            "https://github.com/NayaCcR/LX-Keyboard-Enhanced/releases/download/v1.0.5_patch1/LX-Keyboard-source-v1.0.5_patch1-9013fb7.zip"
        ));
        assert!(!is_firmware_asset_name(
            "bootloader_16mb_rollback_v1.1.0_0x0.bin",
            "https://example.com/bootloader.bin"
        ));

        // Official bundles & per-board binaries map cleanly
        assert_eq!(
            infer_asset_target_boards("LX-Firmware-v1.0.5_patch1-modded-9013fb7.zip"),
            vec![TargetBoard::Keyboard, TargetBoard::Knob, TargetBoard::Receiver]
        );
        assert_eq!(
            infer_asset_target_boards("LX-Firmware-v1.0.5_patch1-modded-no-voice-9013fb7.zip"),
            vec![TargetBoard::Keyboard]
        );
        assert_eq!(
            infer_asset_target_boards("LX-Firmware-keypad-v1.0.5_patch1-9013fb7.zip"),
            vec![TargetBoard::Keypad, TargetBoard::KeypadC6]
        );
        assert_eq!(
            infer_asset_target_boards("lx_knob_v1.1.0_PhaseB_NayaCcR_261228_0x20000.bin"),
            vec![TargetBoard::Knob]
        );
        assert_eq!(
            infer_asset_target_boards("lx_keyboard_pure_v1.1.0_PhaseB_NayaCcR_261228_0x10000.bin"),
            vec![TargetBoard::Keyboard]
        );
        assert_eq!(
            infer_asset_target_boards("lx_receiver_v1.1.0_NayaCcR_261228_0x10000.bin"),
            vec![TargetBoard::Receiver]
        );
        assert_eq!(
            infer_asset_target_boards("network_adapter.bin"),
            vec![TargetBoard::KeypadC6]
        );
        assert_eq!(
            infer_asset_target_boards("lx_keypad.bin"),
            vec![TargetBoard::Keypad]
        );
    }

    #[test]
    fn infers_pure_and_nova_keyboard_variants() {
        assert_eq!(
            infer_keyboard_variant(Some("v1.0.6_Pure_xiaoy_261225"), "lx_keyboard.bin").as_deref(),
            Some("pure")
        );
        assert_eq!(
            infer_keyboard_variant(Some("v1.0.6_Nova_xiaoy_261225"), "lx_keyboard.bin").as_deref(),
            Some("nova")
        );
        assert_eq!(
            infer_keyboard_variant(None, "lx-keyboard-no-voice-factory.bin").as_deref(),
            Some("no-voice")
        );
    }
}
