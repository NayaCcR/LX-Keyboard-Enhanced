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


if __name__ == '__main__':
    unittest.main()
