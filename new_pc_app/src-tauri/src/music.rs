//! Pure-Rust Windows WASAPI loopback audio capture, 1024-point Hann FFT + 8-band adaptive AGC,
//! and multi-channel (`Auto / USB / BLE / Receiver Wi-Fi / Receiver ESP-NOW`) `CONTROL op 34 & 35`
//! 25 Hz music reactive RGB engine (protocol & AGC model contributed by 清秋 / 来自清秋).

use std::f32::consts::PI;
use std::net::{SocketAddr, ToSocketAddrs, UdpSocket};
use std::sync::{Arc, Condvar, Mutex};
use std::thread::{self, JoinHandle};
use std::time::{Duration, Instant};

use serde::{Deserialize, Serialize};
use tauri::{AppHandle, Emitter};
use windows::core::{PCWSTR, PWSTR};
use windows::Win32::Devices::FunctionDiscovery::PKEY_Device_FriendlyName;
use windows::Win32::Media::Audio::{
    eConsole, eRender, AUDCLNT_BUFFERFLAGS_SILENT, AUDCLNT_SHAREMODE_SHARED,
    AUDCLNT_STREAMFLAGS_LOOPBACK, IAudioCaptureClient, IAudioClient, IMMDevice,
    IMMDeviceEnumerator, MMDeviceEnumerator, DEVICE_STATE_ACTIVE,
};
use windows::Win32::System::Com::{
    CoCreateInstance, CoInitializeEx, CoTaskMemFree, CoUninitialize, CLSCTX_ALL,
    COINIT_MULTITHREADED, STGM_READ,
};
use windows::Win32::System::SystemInformation::{GlobalMemoryStatusEx, MEMORYSTATUSEX};
use windows::Win32::System::Threading::GetSystemTimes;
use windows::Win32::Foundation::FILETIME;

use crate::ble_v3::{resolve_ble_device, BleControlV2Session};
use crate::device::{resolve_keyboard_usb, resolve_receiver_usb, UsbDevice};
use crate::protocol::{KIND_CONTROL, KIND_CONTROL_REPLY};

const FFT_SIZE: usize = 1024;
const SEND_INTERVAL: Duration = Duration::from_millis(40); // 25 Hz
const FLOOR_DB: f32 = -60.0;
const BAND_FLOOR_DB: f32 = -70.0;
const BAND_TOP_DB: f32 = -10.0;
const BAND_EDGES_HZ: [f32; 9] = [
    40.0, 100.0, 200.0, 400.0, 800.0, 1600.0, 3200.0, 6400.0, 12000.0,
];

#[derive(Debug, Clone, Copy, PartialEq, Eq, Serialize, Deserialize, Default)]
#[serde(rename_all = "lowercase")]
pub enum MusicRouteChoice {
    #[default]
    Auto,
    Usb,
    Ble,
    Wifi,
    Espnow,
    Lan,
}

#[derive(Debug, Clone, Serialize, Deserialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicReactiveParams {
    /// Empty string or `None` means track Windows default speaker output.
    pub device_id: Option<String>,
    pub route: MusicRouteChoice,
    /// Optional keyboard LAN IP or mDNS hostname (defaults to `"lx-keyboard.local"`) for `Lan` route.
    #[serde(default)]
    pub lan_host: Option<String>,
    /// `0.25 ..= 4.0`
    pub gain: f32,
    /// `0 ..= 40` (%)
    pub base_pct: u8,
    /// `4 ..= 20` (half-key units, i.e. 2..10 keys)
    pub radius_half_key: u8,
    /// `0 ..= 180` (degrees)
    pub hue_shift_deg: u8,
    /// `0` = normal, `1` = reversed
    pub spectrum_dir: u8,
    /// Per-band adaptive dynamic range normalization (AGC)
    pub adaptive_agc: bool,
}

impl Default for MusicReactiveParams {
    fn default() -> Self {
        Self {
            device_id: None,
            route: MusicRouteChoice::Auto,
            lan_host: None,
            gain: 1.0,
            base_pct: 12,
            radius_half_key: 10,
            hue_shift_deg: 30,
            spectrum_dir: 0,
            adaptive_agc: true,
        }
    }
}

impl MusicReactiveParams {
    pub fn sanitized(mut self) -> Self {
        self.device_id = self
            .device_id
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty());
        self.lan_host = self
            .lan_host
            .map(|s| s.trim().to_string())
            .filter(|s| !s.is_empty());
        self.gain = if self.gain.is_finite() {
            self.gain.clamp(0.25, 4.0)
        } else {
            1.0
        };
        self.base_pct = self.base_pct.min(40);
        self.radius_half_key = self.radius_half_key.clamp(4, 20);
        self.hue_shift_deg = self.hue_shift_deg.min(180);
        self.spectrum_dir = u8::from(self.spectrum_dir != 0);
        self
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct AudioLoopbackDevice {
    pub id: String,
    pub name: String,
    pub is_default: bool,
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicTelemetryEvent {
    pub running: bool,
    pub phase: String, /* "stopped" | "connecting" | "streaming" | "paused" | "error" */
    pub active_route_label: Option<String>,
    pub audio_device_name: Option<String>,
    pub level: u8,
    pub bands: [u8; 8],
    pub message: String,
}

impl Default for MusicTelemetryEvent {
    fn default() -> Self {
        Self {
            running: false,
            phase: "stopped".to_string(),
            active_route_label: None,
            audio_device_name: None,
            level: 0,
            bands: [0; 8],
            message: "电脑音乐律动未启动".to_string(),
        }
    }
}

#[derive(Debug, Clone, Serialize)]
#[serde(rename_all = "camelCase")]
pub struct MusicReactiveSnapshot {
    pub params: MusicReactiveParams,
    pub telemetry: MusicTelemetryEvent,
}

struct ComGuard(bool);

impl ComGuard {
    fn init() -> Self {
        let hr = unsafe { CoInitializeEx(None, COINIT_MULTITHREADED) };
        Self(hr.is_ok())
    }
}

impl Drop for ComGuard {
    fn drop(&mut self) {
        if self.0 {
            unsafe { CoUninitialize() };
        }
    }
}

unsafe fn pwstr_to_owned_and_free(ptr: PWSTR) -> String {
    if ptr.is_null() {
        return String::new();
    }
    let text = ptr.to_string().unwrap_or_default();
    CoTaskMemFree(Some(ptr.0 as _));
    text
}

fn read_endpoint_id_and_name(dev: &IMMDevice) -> Result<(String, String), String> {
    unsafe {
        let raw_id = dev
            .GetId()
            .map_err(|e| format!("读取音频设备 ID 失败：{e}"))?;
        let id = pwstr_to_owned_and_free(raw_id);
        let name = dev
            .OpenPropertyStore(STGM_READ)
            .and_then(|store| store.GetValue(&PKEY_Device_FriendlyName))
            .map(|prop| prop.to_string())
            .unwrap_or_default();
        let clean_name = if name.trim().is_empty() {
            "扬声器输出设备".to_string()
        } else {
            name.trim().to_string()
        };
        Ok((id, clean_name))
    }
}

pub fn list_loopback_devices() -> Result<Vec<AudioLoopbackDevice>, String> {
    let _com = ComGuard::init();
    unsafe {
        let enumerator: IMMDeviceEnumerator =
            CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)
                .map_err(|e| format!("初始化 Windows WASAPI 音频枚举器失败：{e}"))?;

        let default_info = enumerator
            .GetDefaultAudioEndpoint(eRender, eConsole)
            .ok()
            .and_then(|d| read_endpoint_id_and_name(&d).ok());

        let default_label = match &default_info {
            Some((_, name)) => format!("系统默认输出（当前：{name}）"),
            None => "系统默认输出（自动跟随切换）".to_string(),
        };

        let mut out = vec![AudioLoopbackDevice {
            id: String::new(),
            name: default_label,
            is_default: true,
        }];

        let collection = enumerator
            .EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE)
            .map_err(|e| format!("枚举活动扬声器设备失败：{e}"))?;
        let count = collection.GetCount().unwrap_or(0);
        for idx in 0..count {
            let Ok(dev) = collection.Item(idx) else {
                continue;
            };
            if let Ok((id, name)) = read_endpoint_id_and_name(&dev) {
                if !id.is_empty() {
                    out.push(AudioLoopbackDevice {
                        is_default: default_info.as_ref().map(|(did, _)| did == &id).unwrap_or(false),
                        id,
                        name,
                    });
                }
            }
        }

        Ok(out)
    }
}

// --- Pure-Rust 1024-Point Radix-2 FFT + 8-Band Spectrum & Adaptive AGC ---

pub fn fft_in_place(re: &mut [f32], im: &mut [f32]) {
    let n = re.len();
    debug_assert_eq!(n, im.len());
    debug_assert!(n.is_power_of_two());

    let mut j = 0usize;
    for i in 1..n {
        let mut bit = n >> 1;
        while (j & bit) != 0 {
            j ^= bit;
            bit >>= 1;
        }
        j ^= bit;
        if i < j {
            re.swap(i, j);
            im.swap(i, j);
        }
    }

    let mut len = 2usize;
    while len <= n {
        let half = len / 2;
        let ang = -2.0 * PI / (len as f32);
        let wlen_re = ang.cos();
        let wlen_im = ang.sin();
        for start in (0..n).step_by(len) {
            let mut w_re = 1.0f32;
            let mut w_im = 0.0f32;
            for k in 0..half {
                let u_re = re[start + k];
                let u_im = im[start + k];
                let v_re = re[start + k + half] * w_re - im[start + k + half] * w_im;
                let v_im = re[start + k + half] * w_im + im[start + k + half] * w_re;
                re[start + k] = u_re + v_re;
                im[start + k] = u_im + v_im;
                re[start + k + half] = u_re - v_re;
                im[start + k + half] = u_im - v_im;
                let next_w_re = w_re * wlen_re - w_im * wlen_im;
                let next_w_im = w_re * wlen_im + w_im * wlen_re;
                w_re = next_w_re;
                w_im = next_w_im;
            }
        }
        len <<= 1;
    }
}

pub struct AudioAnalyzer {
    ring: Vec<f32>,
    hann: Vec<f32>,
    level_env: f32,
    bands_env: [f32; 8],
    band_floor: [f32; 8],
    band_peak: [f32; 8],
    band_noise: [f32; 8],
    latest_rms_sq_sum: f64,
    latest_rms_count: usize,
}

impl AudioAnalyzer {
    pub fn new() -> Self {
        let hann: Vec<f32> = (0..FFT_SIZE)
            .map(|i| 0.5 * (1.0 - (2.0 * PI * (i as f32) / ((FFT_SIZE - 1) as f32)).cos()))
            .collect();
        Self {
            ring: Vec::with_capacity(FFT_SIZE * 2),
            hann,
            level_env: 0.0,
            bands_env: [0.0; 8],
            band_floor: [-90.0; 8],
            band_peak: [-30.0; 8],
            band_noise: [-88.0; 8],
            latest_rms_sq_sum: 0.0,
            latest_rms_count: 0,
        }
    }

    pub fn push_mono_samples(&mut self, samples: &[f32]) {
        for &s in samples {
            let v = if s.is_finite() { s.clamp(-2.0, 2.0) } else { 0.0 };
            self.latest_rms_sq_sum += (v as f64) * (v as f64);
            self.latest_rms_count += 1;
        }
        self.ring.extend_from_slice(samples);
        if self.ring.len() > FFT_SIZE {
            let drop_n = self.ring.len() - FFT_SIZE;
            self.ring.drain(0..drop_n);
        }
    }

    pub fn step_frame(&mut self, sample_rate: u32, gain: f32, adaptive_agc: bool) -> (u8, [u8; 8]) {
        let rms = if self.latest_rms_count > 0 {
            ((self.latest_rms_sq_sum / (self.latest_rms_count as f64)).sqrt() as f32) * gain
        } else {
            0.0
        };
        self.latest_rms_sq_sum = 0.0;
        self.latest_rms_count = 0;

        let level_norm = if rms > 1e-6 {
            let db = 20.0 * rms.max(1e-6).log10();
            ((db - FLOOR_DB) / (-FLOOR_DB)).clamp(0.0, 1.0)
        } else {
            0.0
        };
        if level_norm > self.level_env {
            self.level_env = level_norm;
        } else {
            self.level_env = level_norm.max(self.level_env - 0.10);
        }
        let level_u8 = (self.level_env * 255.0).round().clamp(0.0, 255.0) as u8;

        // If silent / insufficient samples, smoothly decay spectrum bands
        if rms <= 1e-5 || self.ring.len() < FFT_SIZE || sample_rate == 0 {
            let mut out = [0u8; 8];
            for idx in 0..8 {
                self.bands_env[idx] = (self.bands_env[idx] - 0.15).max(0.0);
                out[idx] = (self.bands_env[idx] * 255.0).round().clamp(0.0, 255.0) as u8;
            }
            return (level_u8, out);
        }

        let mut re = vec![0.0f32; FFT_SIZE];
        let mut im = vec![0.0f32; FFT_SIZE];
        for i in 0..FFT_SIZE {
            let s = self.ring[i];
            re[i] = (if s.is_finite() { s } else { 0.0 }) * self.hann[i];
        }
        fft_in_place(&mut re, &mut im);

        let half_bins = FFT_SIZE / 2;
        let norm_div = (FFT_SIZE as f32) / 2.0;
        let bin_hz = (sample_rate as f32) / (FFT_SIZE as f32);
        let blend = if adaptive_agc { 0.62f32 } else { 0.0f32 };

        let mut out = [0u8; 8];
        for band in 0..8 {
            let low_hz = BAND_EDGES_HZ[band];
            let high_hz = BAND_EDGES_HZ[band + 1];
            let mut sum = 0.0f32;
            let mut count = 0usize;
            for bin in 1..=half_bins {
                let freq = (bin as f32) * bin_hz;
                if freq >= low_hz && freq < high_hz {
                    let mag = (re[bin] * re[bin] + im[bin] * im[bin]).sqrt() / norm_div;
                    sum += mag;
                    count += 1;
                }
            }
            let magnitude = if count > 0 { sum / (count as f32) } else { 0.0 };
            let db = 20.0 * magnitude.max(1e-7).log10();
            let fixed = ((db - BAND_FLOOR_DB) / (BAND_TOP_DB - BAND_FLOOR_DB)).clamp(0.0, 1.0);

            let mut floor = self.band_floor[band];
            let mut peak = self.band_peak[band];
            if db < floor {
                floor = db;
            } else {
                floor = (peak - 8.0).min(floor + 0.12);
            }
            if db > peak {
                peak = db;
            } else {
                peak = (floor + 8.0).max(peak - 0.12);
            }
            self.band_floor[band] = floor;
            self.band_peak[band] = peak;

            let span = (peak - floor).max(14.0);
            let adaptive = (db - floor) / span;
            let mut norm = fixed * (1.0 - blend) + adaptive * blend;
            if db < self.band_noise[band] {
                norm = norm.min(0.02);
            } else {
                self.band_noise[band] = (self.band_noise[band] + 0.05).min(-52.0);
            }
            norm = (norm * gain).clamp(0.0, 1.0);

            let prev = self.bands_env[band];
            self.bands_env[band] = if norm > prev {
                norm
            } else {
                norm.max(prev - 0.15)
            };
            out[band] = (self.bands_env[band] * 255.0).round().clamp(0.0, 255.0) as u8;
        }

        (level_u8, out)
    }
}

// --- WASAPI Loopback Stream Reader ---

struct WasapiCaptureStream {
    endpoint_id: String,
    endpoint_name: String,
    tracks_default: bool,
    client: IAudioClient,
    capture: IAudioCaptureClient,
    sample_rate: u32,
    channels: usize,
    bits_per_sample: u16,
    block_align: usize,
    is_float: bool,
}

impl WasapiCaptureStream {
    fn open(requested_id: Option<&str>) -> Result<Self, String> {
        unsafe {
            let enumerator: IMMDeviceEnumerator =
                CoCreateInstance(&MMDeviceEnumerator, None, CLSCTX_ALL)
                    .map_err(|e| format!("创建 WASAPI 枚举器失败：{e}"))?;

            let (dev, tracks_default) = match requested_id.filter(|s| !s.trim().is_empty()) {
                Some(id) => {
                    let wide: Vec<u16> = id.encode_utf16().chain(std::iter::once(0)).collect();
                    let d = enumerator
                        .GetDevice(PCWSTR(wide.as_ptr()))
                        .map_err(|e| format!("未找到指定的扬声器设备：{e}"))?;
                    (d, false)
                }
                None => {
                    let d = enumerator
                        .GetDefaultAudioEndpoint(eRender, eConsole)
                        .map_err(|e| format!("未检测到系统默认播放设备：{e}"))?;
                    (d, true)
                }
            };

            let (endpoint_id, endpoint_name) = read_endpoint_id_and_name(&dev)?;
            let client: IAudioClient = dev
                .Activate(CLSCTX_ALL, None)
                .map_err(|e| format!("激活音频回环客户端失败：{e}"))?;

            let pwfx = client
                .GetMixFormat()
                .map_err(|e| format!("读取音频混音格式失败：{e}"))?;
            if pwfx.is_null() {
                return Err("系统返回的音频混音格式为空。".to_string());
            }

            let base_bytes = std::slice::from_raw_parts(pwfx as *const u8, 18);
            let format_tag = u16::from_le_bytes([base_bytes[0], base_bytes[1]]);
            let channels = u16::from_le_bytes([base_bytes[2], base_bytes[3]]) as usize;
            let sample_rate = u32::from_le_bytes([
                base_bytes[4],
                base_bytes[5],
                base_bytes[6],
                base_bytes[7],
            ]);
            let block_align = u16::from_le_bytes([base_bytes[12], base_bytes[13]]) as usize;
            let bits_per_sample = u16::from_le_bytes([base_bytes[14], base_bytes[15]]);
            let cb_size = u16::from_le_bytes([base_bytes[16], base_bytes[17]]) as usize;

            let is_float = if format_tag == 3 {
                true
            } else if format_tag == 0xFFFE && cb_size >= 22 {
                let ext = std::slice::from_raw_parts(pwfx as *const u8, 18 + cb_size);
                let sub_tag = u32::from_le_bytes([ext[24], ext[25], ext[26], ext[27]]);
                sub_tag == 3
            } else {
                false
            };

            let init_res = client.Initialize(
                AUDCLNT_SHAREMODE_SHARED,
                AUDCLNT_STREAMFLAGS_LOOPBACK,
                400_000, // 40 ms buffer
                0,
                pwfx,
                None,
            );
            CoTaskMemFree(Some(pwfx as _));
            init_res.map_err(|e| format!("初始化 WASAPI 回环流失败：{e}"))?;

            let capture: IAudioCaptureClient = client
                .GetService()
                .map_err(|e| format!("获取 WASAPI 采集服务失败：{e}"))?;
            client
                .Start()
                .map_err(|e| format!("启动 WASAPI 音频回环采集失败：{e}"))?;

            Ok(Self {
                endpoint_id,
                endpoint_name,
                tracks_default,
                client,
                capture,
                sample_rate,
                channels: channels.max(1),
                bits_per_sample,
                block_align: block_align.max(1),
                is_float,
            })
        }
    }

    fn default_device_changed(&self) -> bool {
        if !self.tracks_default {
            return false;
        }
        unsafe {
            let Ok(enumerator) =
                CoCreateInstance::<_, IMMDeviceEnumerator>(&MMDeviceEnumerator, None, CLSCTX_ALL)
            else {
                return false;
            };
            let Ok(dev) = enumerator.GetDefaultAudioEndpoint(eRender, eConsole) else {
                return false;
            };
            let Ok((cur_id, _)) = read_endpoint_id_and_name(&dev) else {
                return false;
            };
            !cur_id.is_empty() && cur_id != self.endpoint_id
        }
    }

    fn drain_into(&self, analyzer: &mut AudioAnalyzer) -> Result<(), String> {
        unsafe {
            let mut mono_chunk = Vec::with_capacity(1024);
            loop {
                let packet_frames = self
                    .capture
                    .GetNextPacketSize()
                    .map_err(|e| format!("音频输出设备已断开或切换：{e}"))?;
                if packet_frames == 0 {
                    break;
                }
                let mut data_ptr: *mut u8 = std::ptr::null_mut();
                let mut frames_to_read: u32 = 0;
                let mut flags: u32 = 0;
                self.capture
                    .GetBuffer(&mut data_ptr, &mut frames_to_read, &mut flags, None, None)
                    .map_err(|e| format!("读取音频回环缓冲区失败：{e}"))?;

                let frame_count = frames_to_read as usize;
                let silent = (flags & (AUDCLNT_BUFFERFLAGS_SILENT.0 as u32)) != 0 || data_ptr.is_null();

                if silent {
                    mono_chunk.resize(mono_chunk.len() + frame_count, 0.0);
                } else {
                    let byte_len = frame_count * self.block_align;
                    let raw = std::slice::from_raw_parts(data_ptr as *const u8, byte_len);
                    let ch_step = self.block_align / self.channels;
                    for f in 0..frame_count {
                        let frame_base = f * self.block_align;
                        let mut acc = 0.0f32;
                        for ch in 0..self.channels {
                            let off = frame_base + ch * ch_step;
                            let sample = if self.is_float && ch_step >= 4 {
                                f32::from_le_bytes([raw[off], raw[off + 1], raw[off + 2], raw[off + 3]])
                            } else if self.bits_per_sample == 16 && ch_step >= 2 {
                                (i16::from_le_bytes([raw[off], raw[off + 1]]) as f32) / 32768.0
                            } else if self.bits_per_sample == 24 && ch_step >= 3 {
                                let v = ((raw[off + 2] as i32) << 24
                                    | (raw[off + 1] as i32) << 16
                                    | (raw[off] as i32) << 8)
                                    >> 8;
                                (v as f32) / 8_388_608.0
                            } else if self.bits_per_sample == 32 && ch_step >= 4 {
                                (i32::from_le_bytes([
                                    raw[off],
                                    raw[off + 1],
                                    raw[off + 2],
                                    raw[off + 3],
                                ]) as f32)
                                    / 2_147_483_648.0
                            } else {
                                0.0
                            };
                            acc += sample;
                        }
                        mono_chunk.push(acc / (self.channels as f32));
                    }
                }

                let _ = self.capture.ReleaseBuffer(frames_to_read);
            }

            if !mono_chunk.is_empty() {
                analyzer.push_mono_samples(&mono_chunk);
            }
            Ok(())
        }
    }
}

impl Drop for WasapiCaptureStream {
    fn drop(&mut self) {
        unsafe {
            let _ = self.client.Stop();
        }
    }
}

// --- Multi-Route Hardware Streamer ---

const LAN_STREAM_PORT: u16 = 39572;

fn filetime_to_u64(ft: FILETIME) -> u64 {
    ((ft.dwHighDateTime as u64) << 32) | (ft.dwLowDateTime as u64)
}

struct LanCpuSampler {
    prev_idle: u64,
    prev_total: u64,
}

impl LanCpuSampler {
    fn new() -> Self {
        let (idle, total) = Self::read_raw();
        Self {
            prev_idle: idle,
            prev_total: total,
        }
    }

    fn read_raw() -> (u64, u64) {
        unsafe {
            let mut idle = FILETIME::default();
            let mut kernel = FILETIME::default();
            let mut user = FILETIME::default();
            if GetSystemTimes(Some(&mut idle), Some(&mut kernel), Some(&mut user)).is_ok() {
                let i = filetime_to_u64(idle);
                let total = filetime_to_u64(kernel).saturating_add(filetime_to_u64(user));
                return (i, total);
            }
        }
        (0, 0)
    }

    fn sample_cpu_ram(&mut self) -> (u8, u8) {
        let (idle, total) = Self::read_raw();
        let d_idle = idle.saturating_sub(self.prev_idle);
        let d_total = total.saturating_sub(self.prev_total);
        self.prev_idle = idle;
        self.prev_total = total;
        let cpu = if d_total > 0 {
            (((d_total.saturating_sub(d_idle)) * 100) / d_total).min(100) as u8
        } else {
            0
        };
        let mut ram = 0u8;
        unsafe {
            let mut mem = MEMORYSTATUSEX {
                dwLength: std::mem::size_of::<MEMORYSTATUSEX>() as u32,
                ..Default::default()
            };
            if GlobalMemoryStatusEx(&mut mem).is_ok() {
                ram = (mem.dwMemoryLoad.min(100)) as u8;
            }
        }
        (cpu, ram)
    }
}

enum ActiveMusicTransport {
    KeyboardUsb(UsbDevice),
    ReceiverUsb(UsbDevice),
    Ble(BleControlV2Session, String),
    Lan {
        sock: UdpSocket,
        addr: SocketAddr,
        host_label: String,
        last_stats: Instant,
        cpu: LanCpuSampler,
    },
}

impl ActiveMusicTransport {
    fn label(&self) -> String {
        match self {
            Self::KeyboardUsb(dev) => format!("USB 直连 ({})", dev.info.port),
            Self::ReceiverUsb(dev) => format!("无线接收器 ({})", dev.info.port),
            Self::Ble(_, name) => format!("蓝牙 BLE ({name})"),
            Self::Lan { host_label, .. } => format!("局域网 Wi-Fi ({host_label})"),
        }
    }

    fn open(choice: MusicRouteChoice, lan_host: Option<&str>) -> Result<Self, String> {
        match choice {
            MusicRouteChoice::Usb => Self::open_keyboard_usb(),
            MusicRouteChoice::Ble => Self::open_ble(),
            MusicRouteChoice::Wifi => Self::open_receiver(Some(2)),
            MusicRouteChoice::Espnow => Self::open_receiver(Some(3)),
            MusicRouteChoice::Lan => Self::open_lan(lan_host),
            MusicRouteChoice::Auto => {
                let mut errs = Vec::new();
                if let Ok(t) = Self::open_keyboard_usb() {
                    return Ok(t);
                } else {
                    errs.push("USB 未连接".to_string());
                }
                if let Ok(t) = Self::open_ble() {
                    return Ok(t);
                } else {
                    errs.push("BLE 未连接".to_string());
                }
                if let Ok(t) = Self::open_receiver(None) {
                    return Ok(t);
                } else {
                    errs.push("接收器未连接".to_string());
                }
                match Self::open_lan(lan_host) {
                    Ok(t) => Ok(t),
                    Err(e) => {
                        errs.push(e);
                        Err(format!("未找到可用的音乐推送通道：{}", errs.join(" / ")))
                    }
                }
            }
        }
    }

    fn open_lan(lan_host: Option<&str>) -> Result<Self, String> {
        let host = lan_host
            .map(str::trim)
            .filter(|s| !s.is_empty())
            .unwrap_or("lx-keyboard.local");
        let addr = format!("{host}:{LAN_STREAM_PORT}")
            .to_socket_addrs()
            .map_err(|e| format!("无法解析局域网键盘地址 ({host})：{e}"))?
            .find(|a| a.is_ipv4())
            .ok_or_else(|| format!("未解析到 {host} 的 IPv4 地址"))?;
        let sock = UdpSocket::bind("0.0.0.0:0")
            .map_err(|e| format!("创建局域网 UDP 发送套接字失败：{e}"))?;
        let _ = sock.set_nonblocking(true);
        Ok(Self::Lan {
            sock,
            addr,
            host_label: format!("{}", addr.ip()),
            last_stats: Instant::now() - Duration::from_secs(2),
            cpu: LanCpuSampler::new(),
        })
    }

    fn open_keyboard_usb() -> Result<Self, String> {
        let info = resolve_keyboard_usb(None)?;
        let mut dev = UsbDevice::open(&info.port)?;
        let reply = dev.exchange_v2(
            KIND_CONTROL,
            &[],
            KIND_CONTROL_REPLY,
            Duration::from_millis(800),
        )?;
        if reply.payload.len() < 4 {
            return Err("键盘控制接口握手响应异常。".to_string());
        }
        Ok(Self::KeyboardUsb(dev))
    }

    fn open_receiver(required_mode: Option<u8>) -> Result<Self, String> {
        let info = resolve_receiver_usb(None)?;
        let mut dev = UsbDevice::open(&info.port)?;
        let reply = dev.exchange_v2(
            KIND_CONTROL,
            &[],
            KIND_CONTROL_REPLY,
            Duration::from_millis(900),
        )?;
        if reply.payload.len() < 4 {
            return Err("接收器未返回键盘在线状态（请确认键盘处于接收器模式并已连通）。".to_string());
        }
        let rc = u16::from_le_bytes([reply.payload[0], reply.payload[1]]);
        if rc != 0 {
            return Err("接收器尚未连上无线键盘。".to_string());
        }
        let kb_mode = reply.payload[2];
        if let Some(req) = required_mode {
            if kb_mode != req {
                let expected_name = if req == 2 {
                    "接收器 Wi-Fi"
                } else {
                    "接收器 ESP-NOW"
                };
                return Err(format!("键盘当前不在 {expected_name} 模式。"));
            }
        } else if kb_mode != 2 && kb_mode != 3 {
            return Err("键盘当前未通过接收器连接。".to_string());
        }
        Ok(Self::ReceiverUsb(dev))
    }

    fn open_ble() -> Result<Self, String> {
        let info = resolve_ble_device(None)?;
        let session = BleControlV2Session::open(&info.id)?;
        Ok(Self::Ble(session, info.name))
    }

    fn send_frame(
        &mut self,
        level: u8,
        bands: &[u8; 8],
        params: &MusicReactiveParams,
    ) -> Result<(), String> {
        let op34 = [
            34u8,
            level,
            params.base_pct.min(40),
            params.radius_half_key.clamp(4, 20),
            params.hue_shift_deg.min(180),
            u8::from(params.spectrum_dir != 0),
        ];
        let op35 = [
            35u8, bands[0], bands[1], bands[2], bands[3], bands[4], bands[5], bands[6], bands[7],
        ];

        match self {
            Self::KeyboardUsb(dev) => {
                let timeout = Duration::from_millis(120);
                dev.exchange_v2(KIND_CONTROL, &op34, KIND_CONTROL_REPLY, timeout)?;
                dev.exchange_v2(KIND_CONTROL, &op35, KIND_CONTROL_REPLY, timeout)?;
                Ok(())
            }
            Self::ReceiverUsb(dev) => {
                // Receiver has a single pending forwarding slot; wait sequentially for each reply.
                let timeout = Duration::from_millis(260);
                dev.exchange_v2(KIND_CONTROL, &op34, KIND_CONTROL_REPLY, timeout)?;
                dev.exchange_v2(KIND_CONTROL, &op35, KIND_CONTROL_REPLY, timeout)?;
                Ok(())
            }
            Self::Ble(ble, _) => {
                ble.write_raw(&op34)?;
                ble.write_raw(&op35)?;
                Ok(())
            }
            Self::Lan {
                sock,
                addr,
                last_stats,
                cpu,
                ..
            } => {
                let mut p34 = [0u8; 4 + 6];
                p34[0..4].copy_from_slice(b"LXS1");
                p34[4..10].copy_from_slice(&op34);
                let mut p35 = [0u8; 4 + 9];
                p35[0..4].copy_from_slice(b"LXS1");
                p35[4..13].copy_from_slice(&op35);
                sock.send_to(&p34, *addr)
                    .map_err(|e| format!("局域网 UDP 音频电平发送失败：{e}"))?;
                sock.send_to(&p35, *addr)
                    .map_err(|e| format!("局域网 UDP 频谱发送失败：{e}"))?;
                if last_stats.elapsed() >= Duration::from_secs(1) {
                    *last_stats = Instant::now();
                    let (cpu_pct, ram_pct) = cpu.sample_cpu_ram();
                    let stats = [b'L', b'X', b'S', b'1', 33, cpu_pct, 0xFF, ram_pct];
                    let _ = sock.send_to(&stats, *addr);
                }
                Ok(())
            }
        }
    }
}

// --- Engine Coordinator with Cooperative Pause for Exclusive Config Commands ---

struct SharedEngineState {
    desired_running: bool,
    generation: u64,
    params: MusicReactiveParams,
    pause_requests: usize,
    worker_holds_transport: bool,
    telemetry: MusicTelemetryEvent,
}

pub struct MusicReactiveEngine {
    inner: Arc<(Mutex<SharedEngineState>, Condvar)>,
    worker: Mutex<Option<JoinHandle<()>>>,
}

impl Default for MusicReactiveEngine {
    fn default() -> Self {
        Self {
            inner: Arc::new((
                Mutex::new(SharedEngineState {
                    desired_running: false,
                    generation: 0,
                    params: MusicReactiveParams::default(),
                    pause_requests: 0,
                    worker_holds_transport: false,
                    telemetry: MusicTelemetryEvent::default(),
                }),
                Condvar::new(),
            )),
            worker: Mutex::new(None),
        }
    }
}

pub struct MusicPauseGuard {
    inner: Arc<(Mutex<SharedEngineState>, Condvar)>,
}

impl Drop for MusicPauseGuard {
    fn drop(&mut self) {
        let (lock, cvar) = &*self.inner;
        if let Ok(mut st) = lock.lock() {
            st.pause_requests = st.pause_requests.saturating_sub(1);
            cvar.notify_all();
        }
    }
}

impl MusicReactiveEngine {
    /// Temporarily yield any open serial/BLE music transport so an exclusive config command
    /// (e.g. Save Lighting, Read Battery Palette, Probe Overview) never collides on COM/BLE.
    pub fn pause_for_config(&self) -> MusicPauseGuard {
        let (lock, cvar) = &*self.inner;
        if let Ok(mut st) = lock.lock() {
            st.pause_requests += 1;
            cvar.notify_all();
            let deadline = Instant::now() + Duration::from_millis(300);
            while st.worker_holds_transport && Instant::now() < deadline {
                let rem = deadline.saturating_duration_since(Instant::now());
                let Ok((next_st, _)) = cvar.wait_timeout(st, rem) else {
                    break;
                };
                st = next_st;
            }
        }
        MusicPauseGuard {
            inner: Arc::clone(&self.inner),
        }
    }

    pub fn snapshot(&self) -> MusicReactiveSnapshot {
        let (lock, _) = &*self.inner;
        let st = lock.lock().expect("music state lock");
        MusicReactiveSnapshot {
            params: st.params.clone(),
            telemetry: st.telemetry.clone(),
        }
    }

    pub fn update_params(&self, next: MusicReactiveParams) -> MusicReactiveSnapshot {
        let clean = next.sanitized();
        let (lock, cvar) = &*self.inner;
        let mut st = lock.lock().expect("music state lock");
        st.params = clean;
        cvar.notify_all();
        MusicReactiveSnapshot {
            params: st.params.clone(),
            telemetry: st.telemetry.clone(),
        }
    }

    pub fn start(&self, app: AppHandle, params: MusicReactiveParams) -> MusicReactiveSnapshot {
        self.stop_internal();
        let clean = params.sanitized();
        let gen = {
            let (lock, cvar) = &*self.inner;
            let mut st = lock.lock().expect("music state lock");
            st.generation = st.generation.wrapping_add(1);
            st.desired_running = true;
            st.params = clean;
            st.telemetry = MusicTelemetryEvent {
                running: true,
                phase: "connecting".to_string(),
                active_route_label: None,
                audio_device_name: None,
                level: 0,
                bands: [0; 8],
                message: "正在连接音频输出回环与键盘通道…".to_string(),
            };
            cvar.notify_all();
            let _ = app.emit("lx://music-reactive-telemetry", &st.telemetry);
            st.generation
        };

        let shared = Arc::clone(&self.inner);
        let handle = thread::spawn(move || run_music_worker(app, shared, gen));
        if let Ok(mut w) = self.worker.lock() {
            *w = Some(handle);
        }
        self.snapshot()
    }

    pub fn stop(&self, app: Option<&AppHandle>) -> MusicReactiveSnapshot {
        self.stop_internal();
        let snap = {
            let (lock, _) = &*self.inner;
            let mut st = lock.lock().expect("music state lock");
            st.telemetry = MusicTelemetryEvent::default();
            if let Some(a) = app {
                let _ = a.emit("lx://music-reactive-telemetry", &st.telemetry);
            }
            MusicReactiveSnapshot {
                params: st.params.clone(),
                telemetry: st.telemetry.clone(),
            }
        };
        snap
    }

    fn stop_internal(&self) {
        {
            let (lock, cvar) = &*self.inner;
            let mut st = lock.lock().expect("music state lock");
            st.desired_running = false;
            cvar.notify_all();
        }
        if let Ok(mut w) = self.worker.lock() {
            if let Some(handle) = w.take() {
                let _ = handle.join();
            }
        }
    }
}

fn publish_telemetry(
    app: &AppHandle,
    shared: &(Mutex<SharedEngineState>, Condvar),
    gen: u64,
    ev: MusicTelemetryEvent,
) {
    let (lock, _) = shared;
    if let Ok(mut st) = lock.lock() {
        if !st.desired_running || st.generation != gen {
            return;
        }
        st.telemetry = ev.clone();
    }
    let _ = app.emit("lx://music-reactive-telemetry", &ev);
}

fn run_music_worker(
    app: AppHandle,
    shared: Arc<(Mutex<SharedEngineState>, Condvar)>,
    gen: u64,
) {
    let _com = ComGuard::init();
    let mut analyzer = AudioAnalyzer::new();
    let mut audio: Option<WasapiCaptureStream> = None;
    let mut transport: Option<ActiveMusicTransport> = None;
    let mut active_route_choice: Option<MusicRouteChoice> = None;
    let mut active_device_req: Option<Option<String>> = None;
    let mut last_default_check = Instant::now();
    let mut next_tick = Instant::now();

    loop {
        let (running, paused, params) = {
            let (lock, cvar) = &*shared;
            let mut st = lock.lock().expect("music worker lock");
            if !st.desired_running || st.generation != gen {
                st.worker_holds_transport = false;
                cvar.notify_all();
                break;
            }
            (st.desired_running, st.pause_requests > 0, st.params.clone())
        };
        if !running {
            break;
        }

        // Yield hardware transport immediately whenever a config/probe command needs the bus
        if paused {
            if transport.take().is_some() {
                let (lock, cvar) = &*shared;
                if let Ok(mut st) = lock.lock() {
                    st.worker_holds_transport = false;
                    cvar.notify_all();
                }
            }
            let (lock, cvar) = &*shared;
            let st = lock.lock().expect("music pause wait");
            if st.desired_running && st.generation == gen && st.pause_requests > 0 {
                let _ = cvar.wait_timeout(st, Duration::from_millis(60));
            }
            continue;
        }

        // Reopen WASAPI capture if requested device changed or Windows default output switched
        let need_reopen_audio = audio.is_none()
            || active_device_req.as_ref() != Some(&params.device_id)
            || (last_default_check.elapsed() >= Duration::from_secs(2) && {
                last_default_check = Instant::now();
                audio
                    .as_ref()
                    .map(|a| a.default_device_changed())
                    .unwrap_or(false)
            });

        if need_reopen_audio {
            audio = None;
            match WasapiCaptureStream::open(params.device_id.as_deref()) {
                Ok(stream) => {
                    active_device_req = Some(params.device_id.clone());
                    audio = Some(stream);
                }
                Err(err) => {
                    publish_telemetry(
                        &app,
                        &shared,
                        gen,
                        MusicTelemetryEvent {
                            running: true,
                            phase: "error".to_string(),
                            active_route_label: transport.as_ref().map(|t| t.label()),
                            audio_device_name: None,
                            level: 0,
                            bands: [0; 8],
                            message: err,
                        },
                    );
                    sleep_interruptible(&shared, gen, Duration::from_millis(1200));
                    continue;
                }
            }
        }

        // Reopen hardware transport if route selection changed or not yet connected
        if transport.is_none() || active_route_choice != Some(params.route) {
            transport = None;
            {
                let (lock, cvar) = &*shared;
                if let Ok(mut st) = lock.lock() {
                    st.worker_holds_transport = false;
                    cvar.notify_all();
                }
            }
            match ActiveMusicTransport::open(params.route, params.lan_host.as_deref()) {
                Ok(t) => {
                    active_route_choice = Some(params.route);
                    let (lock, _) = &*shared;
                    if let Ok(mut st) = lock.lock() {
                        st.worker_holds_transport = true;
                    }
                    transport = Some(t);
                }
                Err(err) => {
                    publish_telemetry(
                        &app,
                        &shared,
                        gen,
                        MusicTelemetryEvent {
                            running: true,
                            phase: "error".to_string(),
                            active_route_label: None,
                            audio_device_name: audio.as_ref().map(|a| a.endpoint_name.clone()),
                            level: 0,
                            bands: [0; 8],
                            message: err,
                        },
                    );
                    sleep_interruptible(&shared, gen, Duration::from_millis(1200));
                    continue;
                }
            }
        }

        // Drain captured WASAPI audio frames
        let mut sample_rate = 48_000u32;
        if let Some(a) = audio.as_ref() {
            sample_rate = a.sample_rate;
            if let Err(err) = a.drain_into(&mut analyzer) {
                audio = None;
                publish_telemetry(
                    &app,
                    &shared,
                    gen,
                    MusicTelemetryEvent {
                        running: true,
                        phase: "connecting".to_string(),
                        active_route_label: transport.as_ref().map(|t| t.label()),
                        audio_device_name: None,
                        level: 0,
                        bands: [0; 8],
                        message: format!("{err}，正在重连音频输出…"),
                    },
                );
                sleep_interruptible(&shared, gen, Duration::from_millis(500));
                continue;
            }
        }

        let now = Instant::now();
        if now >= next_tick {
            next_tick = now + SEND_INTERVAL;
            let (level, bands) =
                analyzer.step_frame(sample_rate, params.gain, params.adaptive_agc);
            let audio_name = audio.as_ref().map(|a| a.endpoint_name.clone());

            if let Some(t) = transport.as_mut() {
                let route_lbl = t.label();
                if let Err(err) = t.send_frame(level, &bands, &params) {
                    transport = None;
                    {
                        let (lock, cvar) = &*shared;
                        if let Ok(mut st) = lock.lock() {
                            st.worker_holds_transport = false;
                            cvar.notify_all();
                        }
                    }
                    publish_telemetry(
                        &app,
                        &shared,
                        gen,
                        MusicTelemetryEvent {
                            running: true,
                            phase: "error".to_string(),
                            active_route_label: None,
                            audio_device_name: audio_name,
                            level,
                            bands,
                            message: format!("{err}，正在自动重连…"),
                        },
                    );
                    sleep_interruptible(&shared, gen, Duration::from_millis(900));
                    continue;
                }

                let msg = if level <= 3 && bands.iter().all(|&b| b <= 5) {
                    format!("已通过 {route_lbl} 连通（当前系统无音频播放，等待声音信号）")
                } else {
                    format!("正在通过 {route_lbl} 实时推送 25Hz 电平与 8 段频谱")
                };

                publish_telemetry(
                    &app,
                    &shared,
                    gen,
                    MusicTelemetryEvent {
                        running: true,
                        phase: "streaming".to_string(),
                        active_route_label: Some(route_lbl),
                        audio_device_name: audio_name,
                        level,
                        bands,
                        message: msg,
                    },
                );
            }
        }

        sleep_interruptible(&shared, gen, Duration::from_millis(12));
    }

    drop(transport);
    let (lock, cvar) = &*shared;
    if let Ok(mut st) = lock.lock() {
        st.worker_holds_transport = false;
        cvar.notify_all();
    }
}

fn sleep_interruptible(
    shared: &(Mutex<SharedEngineState>, Condvar),
    gen: u64,
    dur: Duration,
) {
    let (lock, cvar) = shared;
    if let Ok(st) = lock.lock() {
        if st.desired_running && st.generation == gen && st.pause_requests == 0 {
            let _ = cvar.wait_timeout(st, dur);
        }
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn fft_and_8_band_analyzer_detect_sine_frequency_band() {
        let mut analyzer = AudioAnalyzer::new();
        let sample_rate = 48_000u32;
        // Generate a 1000 Hz sine wave (falls cleanly in band 4: 800..1600 Hz)
        let samples: Vec<f32> = (0..FFT_SIZE)
            .map(|i| 0.5 * (2.0 * PI * 1000.0 * (i as f32) / (sample_rate as f32)).sin())
            .collect();
        analyzer.push_mono_samples(&samples);
        let (level, bands) = analyzer.step_frame(sample_rate, 1.0, true);
        assert!(level > 120, "expected audible RMS level, got {level}");
        // Band 4 (800..1600 Hz) must dominate distant bands like Band 0 (40..100 Hz) and Band 7 (6400..12000 Hz)
        assert!(
            bands[4] > bands[0] && bands[4] > bands[7] && bands[4] > 100,
            "expected band 4 (800..1600Hz) peak, got bands={bands:?}"
        );

        // Feeding silence decays level & bands smoothly
        analyzer.push_mono_samples(&vec![0.0; FFT_SIZE]);
        let (silent_level, _) = analyzer.step_frame(sample_rate, 1.0, true);
        assert!(silent_level < level);
    }

    #[test]
    fn sanitizes_music_reactive_params_bounds() {
        let p = MusicReactiveParams {
            device_id: Some("   ".to_string()),
            route: MusicRouteChoice::Auto,
            lan_host: None,
            gain: 99.0,
            base_pct: 80,
            radius_half_key: 1,
            hue_shift_deg: 250,
            spectrum_dir: 9,
            adaptive_agc: true,
        }
        .sanitized();
        assert_eq!(p.device_id, None);
        assert_eq!(p.gain, 4.0);
        assert_eq!(p.base_pct, 40);
        assert_eq!(p.radius_half_key, 4);
        assert_eq!(p.hue_shift_deg, 180);
        assert_eq!(p.spectrum_dir, 1);
    }
}
