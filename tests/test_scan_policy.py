"""Source-contract checks; these do not replace firmware or hardware tests."""
import re
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MAIN = (ROOT / 'keyboard/main/main.c').read_text(encoding='utf-8')
CORE = (ROOT / 'keyboard/components/input_core/input_core.c').read_text(encoding='utf-8')
HEADER = (ROOT / 'keyboard/components/input_core/include/input_core.h').read_text(encoding='utf-8')
TASK = MAIN.split('static void scan_task(void *arg)', 1)[1].split('static void consumer_input(', 1)[0]
RAW = MAIN.split('static bool scan_raw_activity(', 1)[1].split('static void scan_task(', 1)[0]


class ScanPolicyTests(unittest.TestCase):
    def test_wireless_periods_and_idle_thresholds(self):
        expected = {
            'SCAN_PERIOD_ACTIVE_US': 500,
            'SCAN_PERIOD_IDLE_US': 1000,
            'SCAN_PERIOD_DEEP_IDLE_US': 2000,
            'SCAN_PERIOD_SLEEP_US': 4000,
            'SCAN_PERIOD_STANDBY_US': 20000,
            'IDLE_US_TO_IDLE': 30_000_000,
            'IDLE_US_TO_DEEP_IDLE': 90_000_000,
            'IDLE_US_TO_SLEEP': 300_000_000,
        }
        for name, value in expected.items():
            with self.subTest(name=name):
                match = re.search(r'^#define\s+' + name + r'\s+(\d+)', MAIN, re.M)
                self.assertIsNotNone(match)
                self.assertEqual(int(match[1]), value)

    def test_pseudo_off_standby_tier_and_instant_wake(self):
        power_c = (ROOT / 'keyboard/main/power_policy.c').read_text(encoding='utf-8')
        controls_c = (ROOT / 'keyboard/main/user_controls.c').read_text(encoding='utf-8')
        ble_c = (ROOT / 'keyboard/main/ble_keys.c').read_text(encoding='utf-8')
        sdk_def = (ROOT / 'keyboard/sdkconfig.defaults').read_text(encoding='utf-8')

        self.assertIn('CONFIG_PM_ENABLE=y', sdk_def)
        self.assertIn('if (power_policy_standby())', TASK)
        self.assertIn('if(raw_active && (power_policy_standby() || power_policy_dark())) power_policy_activity();', TASK)
        self.assertIn('POWER_TIER_STANDBY', power_c)
        self.assertIn('low_stby_s', power_c)
        self.assertIn('uint8_t reply[13]={1,op,', power_c)
        self.assertIn('uint8_t reply[17]={2,op,', power_c)
        self.assertIn('board_lights_off()', controls_c)
        self.assertIn('keypad_link_set_standby(standby)', controls_c)
        self.assertIn('void ble_keys_standby(bool enabled)', ble_c)
        self.assertIn('.latency = 16', ble_c)

    def test_usb_forces_active_even_without_keys(self):
        self.assertIn('if(s_mode==0 || raw_active)', TASK)
        self.assertRegex(TASK, r'bool active = s_mode==0 \|\| raw_active')

    def test_raw_wake_is_guarded_and_precedes_debounce(self):
        self.assertIn('raw_active=result==ESP_OK && !s_switching && scan_raw_activity(&input,raw)', TASK)
        wake = TASK.index('if(s_mode==0 || raw_active)')
        timer = TASK.index('app_timer_set_period_us(SCAN_PERIOD_ACTIVE_US)', wake)
        debounce = TASK.index('lx_input_scan(&input,raw,')
        self.assertLess(timer, debounce)
        self.assertIn('last_activity_us=begin;', TASK[wake:debounce])

    def test_raw_edges_and_non_hid_switches_are_activity(self):
        self.assertIn('raw[bit/8]^input->candidate[bit/8]', RAW)
        self.assertIn('if(changed || held) return true;', RAW)
        self.assertIn('!lx_key_usage(bit) && bit!=67 && bit!=69 && bit!=82 && bit!=84', RAW)
        self.assertIn('!(input->boot_held[bit/8]&mask)', RAW)
        self.assertIn('input->extra_keys?LX_KEY_COUNT:74', RAW)

    def test_debounce_remains_enabled(self):
        self.assertRegex(HEADER, r'#define LX_DEBOUNCE_US\s+5000U')
        self.assertIn('(uint32_t)(now-s->changed_at[bit])>=LX_DEBOUNCE_US', CORE)

    def test_timer_state_changes_only_on_success(self):
        self.assertIn('scan_state != target && app_timer_set_period_us(period_us)==ESP_OK', TASK)
        self.assertIn('scan_state!=SCAN_STATE_ACTIVE && app_timer_set_period_us(SCAN_PERIOD_ACTIVE_US)==ESP_OK', TASK)


if __name__ == '__main__':
    unittest.main()
