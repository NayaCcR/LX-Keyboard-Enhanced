mod app_watch;
mod ble_v3;
mod config_backup;
mod dev_api;
mod device;
mod firmware_repo;
mod flasher;
mod keypad_hub;
mod knob;
mod lighting;
mod music;
mod ota;
mod protocol;
mod settings;
mod v3;

use std::sync::{Arc, Mutex};

use app_watch::{AppWatchConfig, AppWatchService, AppWatchSnapshot};
use config_backup::ConfigBackupResult;
use dev_api::{DeveloperApiService, DeveloperApiStatus};
use device::UsbDeviceInfo;
use firmware_repo::{
    ReleaseChannel, ReleaseListResponse, ResolvedFirmwareBundle,
};
use flasher::{FlashJobInput, FlashJobResult, FlashSerialPortInfo, ProbedChipInfo};
use keypad_hub::{
    KeypadFsListResponse, KeypadHubService, KeypadHubSnapshot, KeypadKeyBinding, KeypadMacroItem,
    KeypadSpeedTestResult, KeypadTransferStats, KeypadUsbOverview,
};
use knob::{KnobActionInput, KnobConfig, KnobService, KnobStateSnapshot};
use lighting::{KeyboardLightingState, SaveLightingInput};
use music::{
    AudioLoopbackDevice, MusicReactiveEngine, MusicReactiveParams, MusicReactiveSnapshot,
};
use ota::{OtaStatusInfo, WirelessOtaInput, WirelessOtaResult};
use settings::{BatteryPaletteState, CustomKeysState, PowerSettingsState};
use v3::{
    BleActionInput, ConnectionTarget, DeviceOverviewSnapshot, DiscoveredTargets,
    V3BleActionResult, V3BleStatus, V3DiagLogSnapshot, V3InputCfg, V3KeymapSnapshot,
    V3MacrosSnapshot, V3ModeSetResult, V3NotifyConfig, V3NotifyConfigSaveInput,
    V3NotifyTriggerInput, V3StatusAndBattery, V3TouchBarCfg, V3TypingStatsSnapshot, V3WifiStatus,
    WifiActionInput,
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

/* ---------------- Smart Magnetic Companion Keypad Commands ---------------- */

#[tauri::command]
fn keypad_get_hub_state(
    app: tauri::AppHandle,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> KeypadHubSnapshot {
    hub.bind_app_handle(app);
    hub.snapshot()
}

#[tauri::command]
fn keypad_set_hub_options(
    auto_connect: Option<bool>,
    push_stats: Option<bool>,
    inject_keys: Option<bool>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> KeypadHubSnapshot {
    hub.set_options(auto_connect, push_stats, inject_keys)
}

#[tauri::command]
async fn keypad_connect(
    app: tauri::AppHandle,
    host: String,
    port: u16,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<KeypadHubSnapshot, String> {
    hub.bind_app_handle(app);
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || svc.connect(host, port))
        .await
        .map_err(|err| format!("连接小键盘后台任务异常：{err}"))?
}

#[tauri::command]
fn keypad_disconnect(hub: tauri::State<'_, Arc<KeypadHubService>>) -> KeypadHubSnapshot {
    hub.disconnect()
}

#[tauri::command]
async fn keypad_sim_trigger(
    app: tauri::AppHandle,
    action: String,
    key_index: Option<usize>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<KeypadHubSnapshot, String> {
    hub.bind_app_handle(app);
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || svc.sim_trigger(action, key_index))
        .await
        .map_err(|err| format!("虚拟小键盘仿真触发异常：{err}"))?
}

#[tauri::command]
async fn keypad_read_config(
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<serde_json::Value, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::read_config(&svc))
        .await
        .map_err(|err| format!("读取小键盘配置异常：{err}"))?
}

#[tauri::command]
async fn keypad_save_config(
    config: serde_json::Value,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::save_config(&svc, config))
        .await
        .map_err(|err| format!("保存小键盘配置异常：{err}"))?
}

#[tauri::command]
async fn keypad_set_wifi(
    ssid: String,
    pass: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::set_wifi(&svc, ssid, pass))
        .await
        .map_err(|err| format!("设置小键盘 Wi-Fi 异常：{err}"))?
}

#[tauri::command]
async fn keypad_set_led(
    led: serde_json::Value,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::set_led(&svc, led))
        .await
        .map_err(|err| format!("设置小键盘灯光异常：{err}"))?
}

#[tauri::command]
async fn keypad_read_macros(
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Vec<KeypadMacroItem>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::read_macros(&svc))
        .await
        .map_err(|err| format!("读取小键盘宏异常：{err}"))?
}

#[tauri::command]
async fn keypad_save_macros(
    macros: Vec<KeypadMacroItem>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Vec<KeypadMacroItem>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::save_macros(&svc, macros))
        .await
        .map_err(|err| format!("保存小键盘宏异常：{err}"))?
}

#[tauri::command]
async fn keypad_play_macro(
    name: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::play_macro(&svc, name))
        .await
        .map_err(|err| format!("播放小键盘宏异常：{err}"))?
}

#[tauri::command]
async fn keypad_read_keymap(
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Vec<KeypadKeyBinding>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::read_keymap(&svc))
        .await
        .map_err(|err| format!("读取机械轴座键位异常：{err}"))?
}

#[tauri::command]
async fn keypad_save_keymap(
    bindings: Vec<KeypadKeyBinding>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Vec<KeypadKeyBinding>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::save_keymap(&svc, bindings))
        .await
        .map_err(|err| format!("保存机械轴座键位异常：{err}"))?
}

#[tauri::command]
async fn keypad_list_usb_devices(
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<KeypadUsbOverview, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::list_usb_hub_devices(&svc))
        .await
        .map_err(|err| format!("读取小键盘无线 USB HUB 设备异常：{err}"))?
}

#[tauri::command]
async fn keypad_fs_list(
    path: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<KeypadFsListResponse, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::fs_list(&svc, path))
        .await
        .map_err(|err| format!("浏览小键盘文件系统异常：{err}"))?
}

#[tauri::command]
async fn keypad_fs_action(
    endpoint: String,
    body: serde_json::Value,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::fs_action(&svc, &endpoint, body))
        .await
        .map_err(|err| format!("执行小键盘文件操作异常：{err}"))?
}

#[tauri::command]
async fn keypad_fs_upload(
    remote_dir: String,
    explicit_paths: Option<Vec<String>>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Option<KeypadTransferStats>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || {
        keypad_hub::fs_pick_and_upload(&svc, remote_dir, explicit_paths)
    })
    .await
    .map_err(|err| format!("上传文件到小键盘异常：{err}"))?
}

#[tauri::command]
async fn keypad_fs_download(
    remote_path: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<Option<KeypadTransferStats>, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || {
        keypad_hub::fs_download_to_local(&svc, remote_path)
    })
    .await
    .map_err(|err| format!("从小键盘下载文件异常：{err}"))?
}

#[tauri::command]
async fn keypad_fs_speed_test(
    target_root: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<KeypadSpeedTestResult, String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::fs_speed_test(&svc, target_root))
        .await
        .map_err(|err| format!("小键盘无线存储测速异常：{err}"))?
}

#[tauri::command]
async fn keypad_upload_wallpaper_rgb565(
    rgb565_bytes: Vec<u8>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || {
        keypad_hub::upload_wallpaper_rgb565(&svc, rgb565_bytes)
    })
    .await
    .map_err(|err| format!("上传副屏壁纸异常：{err}"))?
}

#[tauri::command]
async fn keypad_clear_wallpaper(
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::clear_wallpaper(&svc))
        .await
        .map_err(|err| format!("重置副屏壁纸异常：{err}"))?
}

#[tauri::command]
async fn keypad_voice_action(
    action: String,
    text: Option<String>,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::voice_action(&svc, action, text))
        .await
        .map_err(|err| format!("执行小键盘语音指令异常：{err}"))?
}

#[tauri::command]
async fn keypad_system_action(
    action: String,
    hub: tauri::State<'_, Arc<KeypadHubService>>,
) -> Result<(), String> {
    let svc = Arc::clone(&*hub);
    tauri::async_runtime::spawn_blocking(move || keypad_hub::system_action(&svc, action))
        .await
        .map_err(|err| format!("执行小键盘系统指令异常：{err}"))?
}

/* ---------------- Smart Motorized FOC Knob & Developer HTTP API ---------------- */

#[tauri::command]
fn get_developer_api_status(
    dev_api: tauri::State<'_, Arc<DeveloperApiService>>,
) -> DeveloperApiStatus {
    dev_api.status()
}

#[tauri::command]
fn set_developer_mode(
    enabled: bool,
    dev_api: tauri::State<'_, Arc<DeveloperApiService>>,
) -> DeveloperApiStatus {
    dev_api.set_enabled(enabled)
}

#[tauri::command]
fn knob_get_state(
    app: tauri::AppHandle,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> KnobStateSnapshot {
    knob.bind_app_handle(app);
    knob.snapshot()
}

#[tauri::command]
async fn knob_read_config(
    app: tauri::AppHandle,
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<KnobStateSnapshot, String> {
    knob.bind_app_handle(app);
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    let svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        svc.read_config(target)
    })
    .await
    .map_err(|err| format!("读取智能旋钮配置异常：{err}"))?
}

#[tauri::command]
async fn knob_save_config(
    app: tauri::AppHandle,
    target: Option<ConnectionTarget>,
    config: KnobConfig,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<KnobStateSnapshot, String> {
    knob.bind_app_handle(app);
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    let svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        svc.save_config(target, config)
    })
    .await
    .map_err(|err| format!("保存智能旋钮配置异常：{err}"))?
}

#[tauri::command]
async fn knob_execute_action(
    app: tauri::AppHandle,
    target: Option<ConnectionTarget>,
    action: KnobActionInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<KnobStateSnapshot, String> {
    knob.bind_app_handle(app);
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    let svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        svc.execute_action(target, action)
    })
    .await
    .map_err(|err| format!("执行智能旋钮指令异常：{err}"))?
}

#[tauri::command]
async fn knob_poll_telemetry(
    app: tauri::AppHandle,
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<KnobStateSnapshot, String> {
    knob.bind_app_handle(app);
    let mutex = Arc::clone(&lock.0);
    let svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let Ok(_g) = mutex.try_lock() else {
            return Ok(svc.snapshot());
        };
        svc.poll_telemetry(target)
    })
    .await
    .map_err(|err| format!("轮询旋钮实时轴角遥测异常：{err}"))?
}

#[tauri::command]
async fn read_v3_diag_log(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3DiagLogSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_diag_log(target)
    })
    .await
    .map_err(|err| format!("读取诊断日志异常：{err}"))?
}

#[tauri::command]
async fn clear_v3_diag_log(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<(), String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::clear_diag_log(target)
    })
    .await
    .map_err(|err| format!("清空诊断日志异常：{err}"))?
}

#[tauri::command]
async fn read_v3_typing_stats(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3TypingStatsSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_typing_stats(target)
    })
    .await
    .map_err(|err| format!("读取打字热力图异常：{err}"))?
}

#[tauri::command]
async fn reset_v3_typing_stats(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<(), String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::reset_typing_stats(target)
    })
    .await
    .map_err(|err| format!("重置打字统计异常：{err}"))?
}

#[tauri::command]
async fn read_v3_input_cfg(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3InputCfg, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_input_cfg(target)
    })
    .await
    .map_err(|err| format!("读取输入性能配置异常：{err}"))?
}

#[tauri::command]
async fn save_v3_input_cfg(
    target: Option<ConnectionTarget>,
    eager_press: Option<bool>,
    nkro_enabled: Option<bool>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3InputCfg, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::save_input_cfg(target, eager_press, nkro_enabled)
    })
    .await
    .map_err(|err| format!("保存输入性能配置异常：{err}"))?
}

#[tauri::command]
async fn read_v3_keymap(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3KeymapSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_keymap_all(target)
    })
    .await
    .map_err(|err| format!("读取可视化键位异常：{err}"))?
}

#[tauri::command]
async fn set_v3_keymap_key(
    target: Option<ConnectionTarget>,
    layer: u8,
    row: u8,
    col: u8,
    keycode: u16,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<u16, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::set_keymap_key(target, layer, row, col, keycode)
    })
    .await
    .map_err(|err| format!("修改按键映射异常：{err}"))?
}

#[tauri::command]
async fn set_v3_keymap_layer_batch(
    target: Option<ConnectionTarget>,
    layer: u8,
    keycodes: Vec<u16>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<(), String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::set_keymap_layer_batch(target, layer, &keycodes)
    })
    .await
    .map_err(|err| format!("批量写入键位层异常：{err}"))?
}

#[tauri::command]
async fn read_v3_macros(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3MacrosSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_macros_all(target)
    })
    .await
    .map_err(|err| format!("读取文本宏异常：{err}"))?
}

#[tauri::command]
async fn set_v3_macro_text(
    target: Option<ConnectionTarget>,
    macro_id: u8,
    text: String,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3MacrosSnapshot, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::set_macro_text(target, macro_id, &text)
    })
    .await
    .map_err(|err| format!("保存文本宏异常：{err}"))?
}

#[tauri::command]
async fn reset_v3_keymap(
    target: Option<ConnectionTarget>,
    reset_macros: bool,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<(), String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::reset_keymap(target, reset_macros)
    })
    .await
    .map_err(|err| format!("恢复默认键位异常：{err}"))?
}

#[tauri::command]
async fn read_v3_touch_bar_cfg(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3TouchBarCfg, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_touch_bar_cfg(target)
    })
    .await
    .map_err(|err| format!("读取触摸条配置异常：{err}"))?
}

#[tauri::command]
async fn save_v3_touch_bar_cfg(
    target: Option<ConnectionTarget>,
    mode: u8,
    invert_dir: bool,
    led_overlay: bool,
    sensitivity: u8,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3TouchBarCfg, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::save_touch_bar_cfg(target, mode, invert_dir, led_overlay, sensitivity)
    })
    .await
    .map_err(|err| format!("保存触摸条配置异常：{err}"))?
}

#[tauri::command]
async fn reset_v3_firmware_module(
    target: Option<ConnectionTarget>,
    module_id: u8,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<(), String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::reset_firmware_module(target, module_id)
    })
    .await
    .map_err(|err| format!("恢复出厂模块异常：{err}"))?
}

#[tauri::command]
async fn export_config_json(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<Option<ConfigBackupResult>, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    let knob_svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        config_backup::export_config_json(target, &knob_svc)
    })
    .await
    .map_err(|err| format!("导出配置备份异常：{err}"))?
}

#[tauri::command]
async fn import_config_json(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
    knob: tauri::State<'_, Arc<KnobService>>,
) -> Result<Option<ConfigBackupResult>, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    let knob_svc = Arc::clone(&*knob);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        config_backup::import_config_json(target, &knob_svc)
    })
    .await
    .map_err(|err| format!("导入配置备份异常：{err}"))?
}

#[tauri::command]
async fn read_v3_wifi_status(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3WifiStatus, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_wifi_status(target)
    })
    .await
    .map_err(|err| format!("读取 Wi-Fi 状态异常：{err}"))?
}

#[tauri::command]
async fn execute_v3_wifi_action(
    target: Option<ConnectionTarget>,
    action: WifiActionInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3WifiStatus, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::execute_wifi_action(target, action)
    })
    .await
    .map_err(|err| format!("执行 Wi-Fi 配网操作异常：{err}"))?
}

#[tauri::command]
async fn read_v3_notify_config(
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3NotifyConfig, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::read_notify_config(target)
    })
    .await
    .map_err(|err| format!("读取局域网通知与 MQTT 配置异常：{err}"))?
}

#[tauri::command]
async fn save_v3_notify_config(
    target: Option<ConnectionTarget>,
    input: V3NotifyConfigSaveInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3NotifyConfig, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::save_notify_config(target, input)
    })
    .await
    .map_err(|err| format!("保存局域网通知与 MQTT 配置异常：{err}"))?
}

#[tauri::command]
async fn trigger_v3_notify(
    target: Option<ConnectionTarget>,
    input: V3NotifyTriggerInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<V3NotifyConfig, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        v3::trigger_notify(target, input)
    })
    .await
    .map_err(|err| format!("触发通知光效与旋钮震动异常：{err}"))?
}

#[tauri::command]
fn open_lan_url(url: String) -> Result<(), String> {
    let trimmed = url.trim();
    if !(trimmed.starts_with("http://") || trimmed.starts_with("https://"))
        || trimmed.chars().any(|c| c.is_control() || c.is_whitespace() || "\"'`$&|;<>".contains(c))
    {
        return Err("仅允许打开合法的 http:// 或 https:// 局域网地址".to_string());
    }
    #[cfg(target_os = "windows")]
    {
        std::process::Command::new("explorer.exe")
            .arg(trimmed)
            .spawn()
            .map_err(|e| format!("拉起系统浏览器失败：{e}"))?;
        Ok(())
    }
    #[cfg(not(target_os = "windows"))]
    {
        let _ = trimmed;
        Err("当前系统暂不支持直接拉起外部浏览器".to_string())
    }
}

#[tauri::command]
async fn probe_wireless_ota(
    mode: String,
    wifi_host: Option<String>,
    wifi_port: Option<u16>,
    target: Option<ConnectionTarget>,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<OtaStatusInfo, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        if mode == "wifi" {
            ota::probe_wireless_ota(&mode, wifi_host, wifi_port, None)
        } else {
            let _pause = music_engine.pause_for_config();
            let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
            ota::probe_wireless_ota(&mode, None, None, target)
        }
    })
    .await
    .map_err(|err| format!("探测无线 OTA 状态异常：{err}"))?
}

#[tauri::command]
async fn start_wireless_ota(
    app: tauri::AppHandle,
    input: WirelessOtaInput,
    lock: tauri::State<'_, DeviceAccessLock>,
    music: tauri::State<'_, Arc<MusicReactiveEngine>>,
) -> Result<WirelessOtaResult, String> {
    let mutex = Arc::clone(&lock.0);
    let music_engine = Arc::clone(&*music);
    tauri::async_runtime::spawn_blocking(move || {
        let _pause = music_engine.pause_for_config();
        let _g = mutex.lock().map_err(|_| "通信锁异常".to_string())?;
        ota::execute_wireless_ota(&app, input)
    })
    .await
    .map_err(|err| format!("执行无线 OTA 升级异常：{err}"))?
}

#[tauri::command]
fn app_watch_get_state(
    app: tauri::AppHandle,
    watcher: tauri::State<'_, Arc<AppWatchService>>,
) -> AppWatchSnapshot {
    watcher.bind_app_handle(app);
    watcher.snapshot()
}

#[tauri::command]
fn app_watch_update_config(
    app: tauri::AppHandle,
    config: AppWatchConfig,
    target: Option<ConnectionTarget>,
    watcher: tauri::State<'_, Arc<AppWatchService>>,
) -> AppWatchSnapshot {
    watcher.bind_app_handle(app);
    watcher.update_config(config, target)
}

#[cfg_attr(mobile, tauri::mobile_entry_point)]
pub fn run() {
    let device_lock = DeviceAccessLock::default();
    let music_service = Arc::new(MusicReactiveEngine::default());
    let keypad_service = Arc::new(KeypadHubService::new());
    let knob_service = knob::shared_knob_service();
    let app_watch_service = AppWatchService::new(
        Arc::clone(&device_lock.0),
        Arc::clone(&knob_service),
    );
    let dev_api_service = DeveloperApiService::new(
        Arc::clone(&device_lock.0),
        Arc::clone(&music_service),
        Arc::clone(&keypad_service),
        Arc::clone(&knob_service),
    );
    tauri::Builder::default()
        .manage(device_lock)
        .manage(Arc::clone(&music_service))
        .manage(Arc::clone(&keypad_service))
        .manage(Arc::clone(&knob_service))
        .manage(Arc::clone(&app_watch_service))
        .manage(Arc::clone(&dev_api_service))
        .setup(move |app| {
            let handle = app.handle().clone();
            keypad_service.bind_app_handle(handle.clone());
            knob_service.bind_app_handle(handle.clone());
            app_watch_service.bind_app_handle(handle.clone());
            dev_api_service.bind_app_handle(handle);
            Ok(())
        })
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
            keypad_get_hub_state,
            keypad_set_hub_options,
            keypad_connect,
            keypad_disconnect,
            keypad_sim_trigger,
            keypad_read_config,
            keypad_save_config,
            keypad_set_wifi,
            keypad_set_led,
            keypad_read_macros,
            keypad_save_macros,
            keypad_play_macro,
            keypad_read_keymap,
            keypad_save_keymap,
            keypad_list_usb_devices,
            keypad_fs_list,
            keypad_fs_action,
            keypad_fs_upload,
            keypad_fs_download,
            keypad_fs_speed_test,
            keypad_upload_wallpaper_rgb565,
            keypad_clear_wallpaper,
            keypad_voice_action,
            keypad_system_action,
            get_developer_api_status,
            set_developer_mode,
            knob_get_state,
            knob_read_config,
            knob_save_config,
            knob_execute_action,
            knob_poll_telemetry,
            read_v3_diag_log,
            clear_v3_diag_log,
            read_v3_typing_stats,
            reset_v3_typing_stats,
            read_v3_input_cfg,
            save_v3_input_cfg,
            read_v3_keymap,
            set_v3_keymap_key,
            set_v3_keymap_layer_batch,
            read_v3_macros,
            set_v3_macro_text,
            reset_v3_keymap,
            read_v3_touch_bar_cfg,
            save_v3_touch_bar_cfg,
            reset_v3_firmware_module,
            export_config_json,
            import_config_json,
            read_v3_wifi_status,
            execute_v3_wifi_action,
            read_v3_notify_config,
            save_v3_notify_config,
            trigger_v3_notify,
            open_lan_url,
            probe_wireless_ota,
            start_wireless_ota,
            app_watch_get_state,
            app_watch_update_config,
        ])
        .run(tauri::generate_context!())
        .expect("error while running LX Keyboard Desktop");
}
