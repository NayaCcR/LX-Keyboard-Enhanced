"""Protocol and source-contract checks for LX v3 and compile-time no-voice variant."""
import importlib.util
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def load_keyboard_protocol():
    path = ROOT / 'keyboard/components/protocol/lx_protocol.py'
    spec = importlib.util.spec_from_file_location('kb_lx_protocol', path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class LxV3WireTests(unittest.TestCase):
    def setUp(self):
        self.proto = load_keyboard_protocol()

    def test_v2_and_v3_strict_separation(self):
        p = self.proto
        v2_pkt = p.Packet(p.KEYBOARD, 0x12345678, 0x10203040, bytes(range(1, 9)))
        v2_raw = p.encode(v2_pkt)
        self.assertEqual(v2_raw.hex(), '4c5802010800785634124030201001020304050607083be3')
        self.assertEqual(p.decode(v2_raw), v2_pkt)
        with self.assertRaises(ValueError):
            p.decode_v3(v2_raw)

        v3_pkt = p.Packet(p.V3_INFO_GET, 0x01020304, 0, b'', p.VERSION_V3)
        v3_raw = p.encode_v3(v3_pkt)
        self.assertEqual(len(v3_raw), 16)
        self.assertEqual(v3_raw[2], 3)
        self.assertEqual(v3_raw[3], 0x40)
        with self.assertRaises(ValueError):
            p.decode(v3_raw)
        self.assertEqual(p.decode_v3(v3_raw), v3_pkt)
        self.assertEqual(p.decode_any(v3_raw), v3_pkt)

    def test_stream_coexistence_and_split_recovery(self):
        p = self.proto
        v2_pkt = p.Packet(p.HELLO, 1, 0, b'keyboard', p.VERSION_V2)
        v3_pkt = p.Packet(p.V3_MODE_SET, 2, 0, bytes((1, 1)), p.VERSION_V3)
        v2_raw = p.encode(v2_pkt)
        v3_raw = p.encode_v3(v3_pkt)

        # Strict v2 decoder must ignore v3 frames.
        v2_stream = p.StreamDecoder()
        self.assertEqual(v2_stream.feed(v3_raw + v2_raw), [v2_pkt])

        # Dual decoder accepts split/noisy/mixed v2 + v3 frames.
        bad = bytearray(v3_raw)
        bad[-1] ^= 0xFF
        blob = b'\xaaLX\x04\x00' + bytes(bad) + v2_raw + v3_raw
        for cut in range(len(blob) + 1):
            dual = p.StreamDecoder(accept_versions=(p.VERSION_V2, p.VERSION_V3))
            got = dual.feed(blob[:cut]) + dual.feed(blob[cut:])
            self.assertEqual(got, [v2_pkt, v3_pkt])

    def test_bounds_and_version_guard(self):
        p = self.proto
        max_pkt = p.Packet(p.V3_BLE_ACTION, 0xFFFFFFFF, 7, b'a' * p.MAX_PAYLOAD, p.VERSION_V3)
        raw = p.encode_v3(max_pkt)
        self.assertEqual(len(raw), 250)
        self.assertEqual(p.decode_v3(raw), max_pkt)
        with self.assertRaises(ValueError):
            p.encode_v3(p.Packet(p.V3_BLE_ACTION, 0, 0, b'a' * (p.MAX_PAYLOAD + 1), p.VERSION_V3))
        with self.assertRaises(ValueError):
            p.encode_version(p.Packet(p.V3_INFO_GET, 0, 0, b'', 4))


class FirmwareV3ContractTests(unittest.TestCase):
    def test_v3_numbers_never_collide_with_power_22_23(self):
        header = (ROOT / 'keyboard/components/protocol/include/lx_protocol.h').read_text(encoding='utf-8')
        self.assertIn('LX_MSG_POWER=22, LX_MSG_POWER_REPLY=23', header)
        for name, num in (
            ('LX_V3_MSG_INFO_GET', '0x40'),
            ('LX_V3_MSG_STATUS_GET', '0x42'),
            ('LX_V3_MSG_BATTERY_GET', '0x44'),
            ('LX_V3_MSG_MODE_SET', '0x46'),
            ('LX_V3_MSG_BLE_STATUS_GET', '0x48'),
            ('LX_V3_MSG_BLE_ACTION', '0x4A'),
            ('LX_V3_MSG_ERROR_REPLY', '0x7F'),
        ):
            self.assertIn(f'{name}', header)
            self.assertIn(num, header)

    def test_ble_gatt_services_and_slot_compat(self):
        ble = (ROOT / 'keyboard/main/ble_keys.c').read_text(encoding='utf-8')
        self.assertIn('BLE_UUID16_DECLARE(0x180f)', ble)
        self.assertIn('BLE_UUID16_DECLARE(0x2a19)', ble)
        self.assertIn('0x02,0xc0,0xb8,0x7d', ble)
        self.assertIn('0x03,0xc0,0xb8,0x7d', ble)
        self.assertIn('address[0] = (uint8_t)(address[0] + (slot % LX_V3_BLE_SLOT_COUNT));', ble)

    def test_usb_cdc_only_and_auto_switching_guards(self):
        p = load_keyboard_protocol()
        self.assertEqual(p.USB_POLICY_AUTO, 3)
        usb = (ROOT / 'keyboard/components/bringup_usb/bringup_usb.c').read_text(encoding='utf-8')
        keys = (ROOT / 'keyboard/components/bringup_usb/usb_keys.c').read_text(encoding='utf-8')
        main_c = (ROOT / 'keyboard/main/main.c').read_text(encoding='utf-8')
        ble_c = (ROOT / 'keyboard/main/ble_keys.c').read_text(encoding='utf-8')
        self.assertNotIn('s_cdc_only_configuration', usb)
        self.assertIn('bringup_usb_stop', usb)
        self.assertIn('lx_stream_feed_any', usb)
        self.assertIn('bringup_usb_start_ex', usb)
        self.assertIn('usb_auto_task', main_c)
        self.assertIn('LX_USB_POLICY_AUTO', main_c)
        self.assertIn('ble_svc_gatt_changed(0x0001, 0xffff);', ble_c)
        self.assertGreaterEqual(keys.count('if(!s_task) return;'), 3)

    def test_no_voice_excludes_assets_and_marks_unsupported(self):
        top_cmake = (ROOT / 'keyboard/CMakeLists.txt').read_text(encoding='utf-8')
        main_cmake = (ROOT / 'keyboard/main/CMakeLists.txt').read_text(encoding='utf-8')
        stub = (ROOT / 'keyboard/main/voice_stub.c').read_text(encoding='utf-8')
        self.assertIn('EXCLUDE_COMPONENTS', top_cmake)
        self.assertIn('espressif__esp-sr', top_cmake)
        self.assertIn('voice_stub.c', main_cmake)
        self.assertIn('CMAKE_BUILD_EARLY_EXPANSION', main_cmake)
        self.assertIn('ESP_ERR_NOT_SUPPORTED', stub)
        self.assertIn('LX_MSG_ACTIVATION_REPLY', stub)

    def test_pure_edition_and_zero_reboot_hot_switch_contracts(self):
        p = load_keyboard_protocol()
        self.assertEqual(p.V3_CAP_KNOB_CTRL, 1 << 10)
        self.assertEqual(p.V3_CAP_HOT_SWITCH, 1 << 11)

        header = (ROOT / 'keyboard/components/protocol/include/lx_protocol.h').read_text(encoding='utf-8')
        kconfig = (ROOT / 'keyboard/main/Kconfig.projbuild').read_text(encoding='utf-8')
        sdk_pure = (ROOT / 'keyboard/sdkconfig.pure').read_text(encoding='utf-8')
        main_c = (ROOT / 'keyboard/main/main.c').read_text(encoding='utf-8')
        v3_c = (ROOT / 'keyboard/main/lx_v3.c').read_text(encoding='utf-8')
        usb_keys = (ROOT / 'keyboard/components/bringup_usb/usb_keys.c').read_text(encoding='utf-8')
        ble_c = (ROOT / 'keyboard/main/ble_keys.c').read_text(encoding='utf-8')
        wifi_c = (ROOT / 'keyboard/components/network_link/wifi_keys.c').read_text(encoding='utf-8')
        radio_c = (ROOT / 'keyboard/components/radio_keys/radio_keys.c').read_text(encoding='utf-8')
        pwr_c = (ROOT / 'keyboard/main/power_policy.c').read_text(encoding='utf-8')
        ctl_c = (ROOT / 'keyboard/main/user_controls.c').read_text(encoding='utf-8')
        build_py = (ROOT / 'scripts/build.py').read_text(encoding='utf-8')

        self.assertIn('LX_V3_CAP_HOT_SWITCH', header)
        self.assertIn('config LX_EDITION_PURE', kconfig)
        self.assertIn('CONFIG_LX_EDITION_PURE=y', sdk_pure)
        self.assertIn('CONFIG_LX_VOICE_ENABLED=n', sdk_pure)
        self.assertIn('LX_PURE_HOT_SWITCH', main_c)
        self.assertIn('hot_switch_mode', main_c)
        self.assertIn('s_mode_epoch', main_c)
        self.assertIn('lx_v3_resolve_mode_policy_ex', v3_c)
        self.assertIn('LX_V3_CAP_HOT_SWITCH', v3_c)
        self.assertIn('usb_keys_set_active', usb_keys)
        self.assertIn('ble_keys_set_active', ble_c)
        self.assertIn('wifi_keys_set_active', wifi_c)
        self.assertIn('radio_keys_set_active', radio_c)
        self.assertIn('power_policy_set_mode', pwr_c)
        self.assertIn('user_controls_flash_mode', ctl_c)
        self.assertIn('--edition', build_py)
        self.assertIn('build-pure', build_py)

    def test_cross_edition_six_pack_contracts(self):
        p = load_keyboard_protocol()
        self.assertEqual(p.V3_CAP_DIAG_LOG, 1 << 12)
        self.assertEqual(p.V3_CAP_NKRO_EAGER, 1 << 13)
        self.assertEqual(p.V3_CAP_VIA_RAW, 1 << 14)
        self.assertEqual(p.V3_CAP_TYPING_HUD, 1 << 15)
        self.assertEqual(p.V3_DIAG_LOG_GET, 0x56)
        self.assertEqual(p.V3_TYPING_STATS_GET, 0x58)
        self.assertEqual(p.V3_INPUT_CFG_GET, 0x5A)
        self.assertEqual(p.V3_INPUT_CFG_SET, 0x5C)

        input_c = (ROOT / 'keyboard/components/input_core/input_core.c').read_text(encoding='utf-8')
        usb_c = (ROOT / 'keyboard/components/bringup_usb/bringup_usb.c').read_text(encoding='utf-8')
        usb_keys_c = (ROOT / 'keyboard/components/bringup_usb/usb_keys.c').read_text(encoding='utf-8')
        diag_c = (ROOT / 'keyboard/main/diag_log.c').read_text(encoding='utf-8')
        typing_c = (ROOT / 'keyboard/main/typing_stats.c').read_text(encoding='utf-8')
        via_c = (ROOT / 'keyboard/main/via_keymap.c').read_text(encoding='utf-8')
        ctl_c = (ROOT / 'keyboard/main/user_controls.c').read_text(encoding='utf-8')
        knob_hl = (ROOT / 'knob/components/host_link/host_link.c').read_text(encoding='utf-8')
        via_json = (ROOT / 'docs/via/lx_keyboard_via.json').read_text(encoding='utf-8')

        self.assertIn('eager_press', input_c)
        self.assertIn('nkro_report', input_c)
        self.assertIn('ble_slot_request', input_c)
        self.assertIn('s_hid_raw', usb_c)
        self.assertIn('usb_keys_submit_nkro', usb_keys_c)
        self.assertIn('MALLOC_CAP_SPIRAM', diag_c)
        self.assertIn('typing_stats_handle_v3', typing_c)
        self.assertIn('VIA_ID_GET_PROTOCOL_VERSION', via_c)
        self.assertIn('reactive_typing_pixels', ctl_c)
        self.assertIn('HOST_MSG_TYPING_HUD', knob_hl)
        self.assertIn('"vendorId": "0x303A"', via_json)

    def test_visual_keymap_touch_bar_wireless_knob_and_reset_contracts(self):
        p = load_keyboard_protocol()
        self.assertEqual(p.V3_KEYMAP_OP, 0x5E)
        self.assertEqual(p.V3_KEYMAP_REPLY, 0x5F)
        self.assertEqual(p.V3_TOUCH_CFG_GET, 0x60)
        self.assertEqual(p.V3_TOUCH_CFG_REPLY, 0x61)
        self.assertEqual(p.V3_TOUCH_CFG_SET, 0x62)
        self.assertEqual(p.V3_RESET_MODULE, 0x64)
        self.assertEqual(p.V3_RESET_MODULE_REPLY, 0x65)
        self.assertEqual(p.V3_CAP_TOUCH_BAR, 1 << 16)
        self.assertEqual(p.V3_CAP_KEYMAP_V3, 1 << 17)

        via_c = (ROOT / 'keyboard/main/via_keymap.c').read_text(encoding='utf-8')
        tb_c = (ROOT / 'keyboard/main/touch_bar.c').read_text(encoding='utf-8')
        kc_c = (ROOT / 'keyboard/main/knob_custom.c').read_text(encoding='utf-8')
        kl_c = (ROOT / 'keyboard/main/knob_link.c').read_text(encoding='utf-8')
        knob_hl = (ROOT / 'knob/components/host_link/host_link.c').read_text(encoding='utf-8')
        v3_c = (ROOT / 'keyboard/main/lx_v3.c').read_text(encoding='utf-8')

        self.assertIn('via_keymap_handle_v3', via_c)
        self.assertIn('touch_bar_cfg_set', tb_c)
        self.assertIn('LX_KNOB_MODE_WHEEL_CCW_FIRE', kc_c)
        self.assertIn('knob_link_on_espnow_rx', kl_c)
        self.assertIn('host_link_ensure_rf_bridge', knob_hl)
        self.assertIn('LX_V3_MSG_RESET_MODULE', v3_c)

    def test_wifi_web_mqtt_notify_and_flash_layout_contracts(self):
        import json
        p = load_keyboard_protocol()
        self.assertEqual(p.V3_WIFI_GET, 0x66)
        self.assertEqual(p.V3_WIFI_SET, 0x67)
        self.assertEqual(p.V3_WIFI_REPLY, 0x68)
        self.assertEqual(p.V3_NOTIFY_CFG_GET, 0x69)
        self.assertEqual(p.V3_NOTIFY_CFG_SET, 0x6A)
        self.assertEqual(p.V3_NOTIFY_CFG_REPLY, 0x6B)
        self.assertEqual(p.V3_CAP_WIFI_NET, 1 << 18)

        # VIA V3 schema sanity: must not use V2 top-level "lighting" string.
        via_doc = json.loads((ROOT / 'docs/via/lx_keyboard_via.json').read_text(encoding='utf-8'))
        self.assertNotIn('lighting', via_doc)
        self.assertIn('menus', via_doc)
        self.assertIn('qmk_rgb_matrix', via_doc['menus'])

        # 16MB lossless partition table keeps ota_0(0x10000), nvs(0x610000), model(0x620000).
        parts = (ROOT / 'keyboard/partitions.csv').read_text(encoding='utf-8')
        self.assertIn('ota_0,    app,  ota_0,    0x10000', parts)
        self.assertIn('nvs,      data, nvs,      0x610000', parts)
        self.assertIn('model,    data, spiffs,   0x620000', parts)
        self.assertIn('ota_1,    app,  ota_1,    0x720000', parts)
        self.assertIn('coredump, data, coredump, 0xd20000', parts)
        self.assertIn('storage,  data, spiffs,   0xd30000', parts)

        net_svc = (ROOT / 'keyboard/main/net_services.c').read_text(encoding='utf-8')
        ctl_c = (ROOT / 'keyboard/main/user_controls.c').read_text(encoding='utf-8')
        v3_c = (ROOT / 'keyboard/main/lx_v3.c').read_text(encoding='utf-8')
        self.assertIn('net_services_handle_wifi_v3', net_svc)
        self.assertIn('net_services_handle_notify_v3', net_svc)
        self.assertIn('esp_mqtt_client_init', net_svc)
        self.assertIn('httpd_ws_send_frame_async', net_svc)
        self.assertIn('user_controls_trigger_notify', ctl_c)
        self.assertIn('LX_V3_CAP_WIFI_NET', v3_c)

    def test_phase_c_wireless_ota_lan_stream_and_knob_mqtt_contracts(self):
        p = load_keyboard_protocol()
        self.assertEqual(p.V3_OTA_CTRL, 0x6C)
        self.assertEqual(p.V3_OTA_REPLY, 0x6D)
        self.assertEqual(p.V3_CAP_OTA_WIRELESS, 1 << 19)

        ota_c = (ROOT / 'keyboard/main/ota_mgr.c').read_text(encoding='utf-8')
        net_svc = (ROOT / 'keyboard/main/net_services.c').read_text(encoding='utf-8')
        kc_c = (ROOT / 'keyboard/main/knob_custom.c').read_text(encoding='utf-8')
        v3_c = (ROOT / 'keyboard/main/lx_v3.c').read_text(encoding='utf-8')

        self.assertIn('ota_mgr_handle_v3', ota_c)
        self.assertIn('esp_ota_set_boot_partition', ota_c)
        self.assertIn('mbedtls_sha256_finish', ota_c)
        self.assertIn('/api/ota', net_svc)
        self.assertIn('NET_SVC_UDP_STREAM_PORT', net_svc)
        self.assertIn('net_services_publish_knob_mqtt', net_svc)
        self.assertIn('net_services_publish_knob_mqtt', kc_c)
        self.assertIn('LX_V3_CAP_OTA_WIRELESS', v3_c)
        self.assertIn('LX_V3_MSG_OTA_CTRL', v3_c)


if __name__ == '__main__':
    unittest.main()
