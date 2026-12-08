mod ble_v3;
mod device;
mod firmware_repo;
mod flasher;
mod lighting;
mod music;
mod protocol;
mod settings;
mod v3;

use std::sync::{Arc, Mutex};

use device::UsbDeviceInfo;
use firmware_repo::{
    ReleaseChannel, ReleaseListResponse, ResolvedFirmwareBundle,
};
use flasher::{FlashJobInput, FlashJobResult, FlashSerialPortInfo, ProbedChipInfo};
use lighting::{KeyboardLightingState, SaveLightingInput};
use music::{
    AudioLoopbackDevice, MusicReactiveEngine, MusicReactiveParams, MusicReactiveSnapshot,
};
use settings::{BatteryPaletteState, CustomKeysState, PowerSettingsState};
use v3::{
    BleActionInput, ConnectionTarget, DeviceOverviewSnapshot, DiscoveredTargets,
    V3BleActionResult, V3BleStatus, V3ModeSetResult, V3StatusAndBattery,
};

#[derive(Default)]
struct DeviceAccessLock(Arc<Mutex<()>>);

#[tauri::command]
async fn list_usb_devices() -> Result<Vec<UsbDeviceInfo>, String> {
    tauri::async_runtime::spawn_blocking(device::list_usb_devices)
        .await
        .map_err(|err| format!("后台扫描 USB 任务异常：{err}"))?
}

#[tauri::command]
async fn discover_targets() -> Result<DiscoveredTargets, String> {
    tauri::async_runtime::spawn_blocking(v3::discover_targets)
        .await
        .map_err(|err| format!("后台扫描设备任务异常：{err}"))?
}

#[tauri::command]
async fn probe_device_overview(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<DeviceOverviewSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::probe_overview(target)
    })
    .await
    .map_err(|err| format!("后台查询设备总览异常：{err}"))?
}

#[tauri::command]
async fn refresh_v3_status_and_battery(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3StatusAndBattery, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::refresh_status_and_battery(target)
    })
    .await
    .map_err(|err| format!("后台刷新状态与电量异常：{err}"))?
}

#[tauri::command]
async fn set_v3_mode_policy(
    target: Option<ConnectionTarget>,
    input_transport: u8,
    usb_policy: u8,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3ModeSetResult, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::set_mode_and_usb_policy(target, input_transport, usb_policy)
    })
    .await
    .map_err(|err| format!("后台切换模式异常：{err}"))?
}

#[tauri::command]
async fn read_v3_ble_status(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3BleStatus, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_ble_status(target)
    })
    .await
    .map_err(|err| format!("后台读取蓝牙状态异常：{err}"))?
}

#[tauri::command]
async fn execute_v3_ble_action(
    target: Option<ConnectionTarget>,
    action: BleActionInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3BleActionResult, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::execute_ble_action(target, action)
    })
    .await
    .map_err(|err| format!("后台执行蓝牙操作异常：{err}"))?
}

#[tauri::command]
async fn read_keyboard_lighting(
    port: Option<String>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<KeyboardLightingState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        lighting::read_keyboard_lighting(port)
    })
    .await
    .map_err(|err| format!("后台读取灯光任务异常：{err}"))?
}

#[tauri::command]
async fn save_keyboard_lighting(
    port: Option<String>,
    input: SaveLightingInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<KeyboardLightingState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        lighting::save_keyboard_lighting(port, input)
    })
    .await
    .map_err(|err| format!("后台保存灯光任务异常：{err}"))?
}

#[tauri::command]
async fn read_custom_keys(
    port: Option<String>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<CustomKeysState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::read_custom_keys(port)
    })
    .await
    .map_err(|err| format!("后台读取自定义键异常：{err}"))?
}

#[tauri::command]
async fn save_custom_keys(
    port: Option<String>,
    desired: CustomKeysState,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<CustomKeysState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::save_custom_keys(port, desired)
    })
    .await
    .map_err(|err| format!("后台保存自定义键异常：{err}"))?
}

#[tauri::command]
async fn read_power_settings(
    port: Option<String>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<PowerSettingsState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::read_power_settings(port)
    })
    .await
    .map_err(|err| format!("后台读取电源设置异常：{err}"))?
}

#[tauri::command]
async fn save_power_settings(
    port: Option<String>,
    desired: PowerSettingsState,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<PowerSettingsState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::save_power_settings(port, desired)
    })
    .await
    .map_err(|err| format!("后台保存电源设置异常：{err}"))?
}

#[tauri::command]
async fn read_battery_palette(
    port: Option<String>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<BatteryPaletteState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::read_battery_palette(port)
    })
    .await
    .map_err(|err| format!("后台读取电量条颜色异常：{err}"))?
}

#[tauri::command]
async fn save_battery_palette(
    port: Option<String>,
    desired: BatteryPaletteState,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<BatteryPaletteState, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        settings::save_battery_palette(port, desired)
    })
    .await
    .map_err(|err| format!("后台保存电量条颜色异常：{err}"))?
}

#[tauri::command]
async fn list_audio_loopback_devices() -> Result<Vec<AudioLoopbackDevice>, String> {
    tauri::async_runtime::spawn_blocking(music::list_loopback_devices)
        .await
        .map_err(|err| format!("扫描系统音频输出设备异常：{err}"))?
}

#[tauri::command]
fn get_music_reactive_state(
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> MusicReactiveSnapshot {
    music.snapshot()
}

#[tauri::command]
async fn start_music_reactive(
    app: tauri::AppHandle,
    params: MusicReactiveParams,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<MusicReactiveSnapshot, String> {
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || music_engine.start(app, params))
        .await
        .map_err(|err| format!("启动电脑音乐律动异常：{err}"))
}

#[tauri::command]
fn update_music_reactive_params(
    params: MusicReactiveParams,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> MusicReactiveSnapshot {
    music.update_params(params)
}

#[tauri::command]
async fn stop_music_reactive(
    app: tauri::AppHandle,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<MusicReactiveSnapshot, String> {
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || music_engine.stop(Some(&app)))
        .await
        .map_err(|err| format!("停止电脑音乐律动异常：{err}"))
}

#[tauri::command]
async fn fetch_firmware_releases(
    channel: ReleaseChannel,
    repo: Option<String>,
) -> Result<ReleaseListResponse, String> {
    tauri::async_runtime::spawn_blocking(move || {
        firmware_repo::fetch_channel_releases(channel, repo)
    })
    .await
    .map_err(|err| format!("后台拉取 Release 列表异常：{err}"))?
}

#[tauri::command]
async fn download_release_firmware(
    app: tauri::AppHandle,
    asset_name: String,
    download_url: String,
    expected_sha256: Option<String>,
) -> Result<ResolvedFirmwareBundle, String> {
    tauri::async_runtime::spawn_blocking(move || {
        firmware_repo::download_and_inspect_asset(&app, asset_name, download_url, expected_sha256)
    })
    .await
    .map_err(|err| format!("后台下载固件包异常：{err}"))?
}

#[tauri::command]
async fn pick_local_firmware() -> Result<Option<ResolvedFirmwareBundle>, String> {
    tauri::async_runtime::spawn_blocking(firmware_repo::pick_local_firmware_files)
        .await
        .map_err(|err| format!("打开固件选择对话框异常：{err}"))?
}

#[tauri::command]
async fn inspect_local_firmware_paths(paths: Vec<String>) -> Result<ResolvedFirmwareBundle, String> {
    tauri::async_runtime::spawn_blocking(move || firmware_repo::inspect_local_firmware(paths))
        .await
        .map_err(|err| format!("解析本地固件文件异常：{err}"))?
}

#[tauri::command]
async fn list_flash_serial_ports() -> Result<Vec<FlashSerialPortInfo>, String> {
    tauri::async_runtime::spawn_blocking(flasher::list_flash_ports)
        .await
        .map_err(|err| format!("扫描烧录串口异常：{err}"))?
}

#[tauri::command]
async fn probe_flash_serial_chip(
    port: String,
    manual_boot_mode: bool,
    lock: tauri::State<'_, DeviceAccessLock>,
) -> Result<ProbedChipInfo, String> {
    let mutex = Arc::clone(&lock.0);
    tauri::async_runtime::spawn_blocking(move || {
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        flasher::probe_flash_chip(port, manual_boot_mode)
    })
    .await
    .map_err(|err| format!("后台探测芯片信息异常：{err}"))?
}

#[tauri::command]
async fn flash_device_firmware(
    app: tauri::AppHandle,
    input: FlashJobInput,
    lock: tauri::State<'_, DeviceAccessLock>,
) -> Result<FlashJobResult, String> {
    let mutex = Arc::clone(&lock.0);
    tauri::async_runtime::spawn_blocking(move || {
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        flasher::execute_firmware_flash(&app, input)
    })
    .await
    .map_err(|err| format!("后台烧录任务异常：{err}"))?
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    tauri::Builder::default()
        .manage(DeviceAccessLock::default())
        .manage(Arc::new(MusicReactiveEngine::default()))
        .invoke_handler(tauri::generate_handler![
            list_usb_devices,
            discover_targets,
            probe_device_overview,
            refresh_v3_status_and_battery,
            set_v3_mode_policy,
            read_v3_ble_status,
            execute_v3_ble_action,
            read_keyboard_lighting,
            save_keyboard_lighting,
            read_custom_keys,
            save_custom_keys,
            read_power_settings,
            save_power_settings,
            read_battery_palette,
            save_battery_palette,
            list_audio_loopback_devices,
            get_music_reactive_state,
            start_music_reactive,
            update_music_reactive_params,
            stop_music_reactive,
            fetch_firmware_releases,
            download_release_firmware,
            pick_local_firmware,
            inspect_local_firmware_paths,
            list_flash_serial_ports,
            probe_flash_serial_chip,
            flash_device_firmware,
        ])
        .run(tauri::generate_context!())
        .expect("error while running LX Keyboard Desktop");
}
