"""Regression tests for firmware features contributed by Qingqiu (来自清秋)."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


class QingqiuFirmwareIntegrationTests(unittest.TestCase):
    def test_link_control_supports_spectrum_dir_and_battery_palette_ops(self):
        src = (ROOT / "keyboard/components/network_link/link_control.c").read_text(encoding="utf-8")
        hdr = (ROOT / "keyboard/components/network_link/include/link_control.h").read_text(encoding="utf-8")
        rcv_src = (ROOT / "receiver/components/network_link/link_control.c").read_text(encoding="utf-8")
        rcv_hdr = (ROOT / "receiver/components/network_link/include/link_control.h").read_text(encoding="utf-8")

        self.assertEqual(src, rcv_src)
        self.assertEqual(hdr, rcv_hdr)
        self.assertIn("unsigned link_control_spectrum_dir(void);", hdr)
        self.assertIn("link_control_set_palette_handlers", hdr)
        # op 34 6th byte spectrum_dir (0..1)
        self.assertIn("if(length>=6 && data[5]<=1) s_spectrum_dir=data[5];", src)
        # op 36 (5 bytes, slot < 7) & op 37 (2 bytes, slot < 7, custom_reply guard)
        self.assertIn("else if(length==5 && data[0]==36)", src)
        self.assertIn("else if(length==2 && data[0]==37)", src)
        self.assertIn("custom_reply=true;", src)
        self.assertIn("if(!custom_reply)", src)

    def test_battery_palette_deferred_nvs_and_low_cutoff(self):
        src = (ROOT / "keyboard/main/battery_led.c").read_text(encoding="utf-8")
        board_src = (ROOT / "keyboard/main/board.c").read_text(encoding="utf-8")
        ctrl_src = (ROOT / "keyboard/main/user_controls.c").read_text(encoding="utf-8")

        self.assertIn("#define BATTERY_PALETTE_SLOTS 7", src)
        self.assertIn('"batt_pal"', src)
        self.assertIn("s.palette_serial++", src)
        self.assertIn("bool battery_led_low_cutoff(void)", src)
        self.assertIn("battery_led_low_cutoff()", board_src)
        self.assertIn("battery_led_palette_save();", ctrl_src)

    def test_keypad_link_hotplug_mutex_and_hid_merge(self):
        kp_src = (ROOT / "keyboard/main/keypad_link.c").read_text(encoding="utf-8")
        main_src = (ROOT / "keyboard/main/main.c").read_text(encoding="utf-8")
        cmake_src = (ROOT / "keyboard/main/CMakeLists.txt").read_text(encoding="utf-8")

        self.assertIn('"keypad_link.c"', cmake_src)
        self.assertIn("#define KEYPAD_I2C_ADDR         0x50", kp_src)
        self.assertIn("board_power_bus_lock", kp_src)
        self.assertIn("board_power_bus_unlock", kp_src)
        self.assertIn("merge_keypad_report(&report,&keypad_snapshot)", main_src)
        self.assertIn("keypad_link_start(keypad_submit)", main_src)

    def test_ble_gatt_permissions_and_i2c_resilience(self):
        ble_src = (ROOT / "keyboard/main/ble_keys.c").read_text(encoding="utf-8")
        board_src = (ROOT / "keyboard/main/board.c").read_text(encoding="utf-8")
        audio_src = (ROOT / "keyboard/main/board_audio.c").read_text(encoding="utf-8")

        self.assertIn(
            "READ | BLE_GATT_CHR_F_WRITE | BLE_GATT_CHR_F_WRITE_NO_RSP",
            ble_src,
        )
        self.assertIn("power_i2c_init()", board_src)
        self.assertIn("LX_I2C power SDA/SCL auto-swapped", board_src)
        self.assertIn("i2c_master_bus_reset(board_audio_bus())", audio_src)

    def test_keeps_250hz_wireless_sleep_scan_and_credits_qingqiu(self):
        main_src = (ROOT / "keyboard/main/main.c").read_text(encoding="utf-8")
        readme_src = (ROOT / "README.md").read_text(encoding="utf-8")
        changelog_src = (ROOT / "CHANGELOG.md").read_text(encoding="utf-8")

        m = re.search(r"#define\s+SCAN_PERIOD_SLEEP_US\s+(\d+)", main_src)
        self.assertIsNotNone(m)
        self.assertEqual(int(m.group(1)), 4000)
        self.assertIn("来自清秋", readme_src)
        self.assertIn("来自清秋", changelog_src)


if __name__ == "__main__":
    unittest.main()
