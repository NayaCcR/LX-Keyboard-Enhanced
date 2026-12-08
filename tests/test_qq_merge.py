"""Hardware-free regression checks for the selected modified-version merge."""
import asyncio
import importlib.util
import queue
import sys
import threading
import types
import unittest
from pathlib import Path
from unittest.mock import Mock, patch

APP = Path(__file__).resolve().parents[1] / 'pc_app'
if str(APP) not in sys.path:
    sys.path.insert(0, str(APP))
from lx_protocol import ACK, POWER, POWER_REPLY, Packet, decode, encode
from load_protocol import AmbiguousTarget, SyncUnavailable, stats_payload


def load(name):
    device = types.ModuleType('device')
    device.Device = Mock()
    device.devices = lambda: []
    device.device_present = lambda candidate: True
    serial = types.ModuleType('serial')
    serial.Serial = Mock()
    spec = importlib.util.spec_from_file_location('qq_test_' + name, APP / (name + '.py'))
    module = importlib.util.module_from_spec(spec)
    with patch.dict(sys.modules, {'device': device, 'serial': serial}):
        spec.loader.exec_module(module)
    return module


class PowerTests(unittest.TestCase):
    def setUp(self):
        self.power = load('power')

    def test_ranges_and_order(self):
        self.assertEqual(self.power.validate((0, 0, 0)), (0, 0, 0))
        self.assertEqual(self.power.validate((43200, 86400, 100)), (43200, 86400, 100))
        for value in ((-1, 0, 0), (43201, 0, 0), (0, 86401, 0),
                      (180, 60, 0), (0, 0, 101), (True, 0, 0)):
            with self.subTest(value=value), self.assertRaises(ValueError):
                self.power.validate(value)

    def test_request_round_trip(self):
        import struct
        device = Mock(role='keyboard')
        value = (180, 1800, 20)
        device.exchange.return_value = Packet(POWER_REPLY, 1, 0,
            bytes((1, 1, 0, 0)) + struct.pack('<IIB', *value))
        self.assertEqual(self.power.request(device, value), value)
        args = device.exchange.call_args.args
        self.assertEqual(args, (POWER, bytes((1, 1)) + struct.pack('<IIB', *value), POWER_REPLY))
        self.assertEqual(decode(encode(Packet(POWER, 1, 0, args[1]))).payload, args[1])

    def test_error_reply_rejected(self):
        device = Mock(role='keyboard')
        device.exchange.return_value = Packet(POWER_REPLY, 1, 0, bytes((1, 0, 1, 0)) + bytes(9))
        with self.assertRaises(RuntimeError):
            self.power.request(device)

    def test_disconnect_blocks_write(self):
        factory = Mock()
        with self.assertRaises(RuntimeError):
            self.power.transfer({'role': 'keyboard', 'port': 'COM1'},
                                (180, 1800, 20), factory=factory, present=lambda _: False)
        factory.assert_not_called()


class RouteTests(unittest.TestCase):
    def setUp(self):
        self.routes = load('load_routes')
        self.ble = Mock()
        self.ble.probe.return_value = {'mode': 1, 'mac': bytes(range(1, 7))}
        self.values = {'cpu': 10, 'gpu': 255, 'ram': 20}

    def test_gpu_unknown_and_invalid_samples(self):
        peer = {'mac': bytes(range(1, 7))}
        self.assertEqual(stats_payload(self.values, peer), bytes((33, 10, 255, 20)) + peer['mac'])
        for key, value in (('cpu', 255), ('gpu', 101), ('ram', -1), ('gpu', True)):
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                stats_payload({**self.values, key: value}, peer)

    def test_failed_preferred_route_falls_back(self):
        routes = self.routes.LoadRoutes(ble=self.ble)
        routes.last_ok = 'ble'
        self.ble.probe.side_effect = SyncUnavailable('offline')
        routes.usb_send = Mock(return_value='usb accepted')
        with patch.object(self.routes, 'devices', return_value=[{'role': 'keyboard'}]):
            self.assertEqual(routes.send(self.values), 'usb accepted')
        routes.usb_send.assert_called_once()

    def test_successful_ble_remembered_without_usb_write(self):
        routes = self.routes.LoadRoutes(ble=self.ble)
        routes.last_ok = 'ble'
        routes.usb_send = Mock()
        with patch.object(self.routes, 'devices', return_value=[{'role': 'keyboard'}]):
            self.assertIn('蓝牙', routes.send(self.values))
        self.assertEqual(routes.last_ok, 'ble')
        routes.usb_send.assert_not_called()

    def test_ambiguous_devices_never_fall_through(self):
        routes = self.routes.LoadRoutes(ble=self.ble)
        with patch.object(self.routes, 'devices', return_value=[{'role': 'keyboard'}] * 2):
            with self.assertRaises(AmbiguousTarget):
                routes.send(self.values)
        self.ble.probe.assert_not_called()


class SharedBusTests(unittest.TestCase):
    def test_pause_keeps_ownership_and_resumes(self):
        bus_module = load('bus')
        bus = bus_module.KeyboardBus()
        handle = Mock()
        bus.ports['COM1'] = {'serial': handle}
        bus.pause()
        handle.close.assert_called_once()
        self.assertEqual(bus.ports, {})
        with self.assertRaises(RuntimeError):
            bus.send('COM1', POWER, b'')
        bus.resume()
        self.assertFalse(bus.paused)

    def test_gpu_sentinel_but_not_out_of_range_load(self):
        bus_module = load('bus')
        bus = Mock()
        bus.exchange.return_value = Packet(ACK, 1, 0, b'')
        session = bus_module.BusSession(bus, 'COM1')
        session.stats({'cpu': 1, 'gpu': 255, 'ram': 2})
        self.assertEqual(bus.exchange.call_args.args[2], bytes((1, 255, 2)))
        with self.assertRaises(ValueError):
            session.stats({'cpu': 101, 'gpu': 255, 'ram': 2})
        session.close()
        bus.close.assert_not_called()


    def test_failed_handle_is_discarded_and_reopened(self):
        bus_module = load('bus')
        broken = Mock(is_open=True, in_waiting=0)
        broken.write.side_effect = OSError('disconnected')
        recovered = Mock(is_open=True, in_waiting=0)
        bus_module.serial.Serial.side_effect = [broken, recovered]
        bus = bus_module.KeyboardBus()
        with self.assertRaises(OSError):
            bus.send('COM1', POWER, b'')
        self.assertNotIn('COM1', bus.ports)
        broken.close.assert_called_once()
        bus.send('COM1', POWER, b'')
        self.assertIs(bus.ports['COM1']['serial'], recovered)
        self.assertEqual(bus_module.serial.Serial.call_count, 2)

    def test_exchange_timeout_discards_connection(self):
        bus_module = load('bus')
        handle = Mock(is_open=True, in_waiting=0)
        bus_module.serial.Serial.return_value = handle
        bus = bus_module.KeyboardBus()
        with self.assertRaises(TimeoutError):
            bus.exchange('COM1', POWER, b'', POWER_REPLY, timeout=0)
        self.assertNotIn('COM1', bus.ports)
        handle.close.assert_called_once()


class ReceiverMusicTests(unittest.TestCase):
    def test_receiver_waits_for_each_control_and_checks_errors(self):
        from load_protocol import identity
        from lx_protocol import CONTROL, CONTROL_REPLY
        music = load('music')
        streamer = music.Streamer(None)
        streamer.kind = 'receiver'
        streamer.session = Mock()
        payload = bytes((0, 0, 2, 0, 1, 2, 3, 4, 5, 6))
        streamer.peer = identity(payload)
        streamer.session.exchange.return_value = Packet(CONTROL_REPLY, 1, 0, payload)
        streamer.send(120)
        streamer.send_bands(range(8))
        self.assertEqual(streamer.session.exchange.call_args_list[0].args,
                         (CONTROL, bytes((34, 120, 10, 10, 30)), CONTROL_REPLY))
        self.assertEqual(streamer.session.exchange.call_args_list[1].args,
                         (CONTROL, bytes((35, *range(8))), CONTROL_REPLY))
        streamer.session.send.assert_not_called()
        streamer.session.exchange.return_value = Packet(CONTROL_REPLY, 1, 0, bytes((1, 0)) + payload[2:])
        with self.assertRaises(SyncUnavailable):
            streamer.send(120)


class UiSchedulingTests(unittest.TestCase):
    def test_enumeration_runs_off_caller_and_does_not_overlap(self):
        main = load('main')
        app = main.App.__new__(main.App)
        app.jobs = queue.Queue()
        app.port_refresh_thread = None
        started, release = threading.Event(), threading.Event()
        def scan():
            started.set()
            release.wait(2)
            return [{'role': 'keyboard'}]
        with patch.object(main, 'devices', side_effect=scan) as devices:
            try:
                app.refresh_async()
                self.assertTrue(started.wait(1))
                app.refresh_async()
                self.assertEqual(devices.call_count, 1)
            finally:
                release.set()
                app.port_refresh_thread.join(3)
        self.assertEqual(app.jobs.get_nowait(), {'devices': [{'role': 'keyboard'}]})


class BleMusicTests(unittest.TestCase):
    def test_uses_advertised_write_with_response_and_checks_failure(self):
        ble = load('ble_load')
        class Buffer(bytearray):
            pass
        gatt = types.ModuleType('winrt.windows.devices.bluetooth.genericattributeprofile')
        gatt.GattWriteOption = types.SimpleNamespace(WRITE_WITH_RESPONSE='response')
        gatt.GattCommunicationStatus = types.SimpleNamespace(SUCCESS='ok')
        streams = types.ModuleType('winrt.windows.storage.streams')
        streams.Buffer = Buffer
        calls = []
        class Characteristic:
            status = 'ok'
            async def write_value_with_result_and_option_async(self, buffer, option):
                calls.append((bytes(buffer), option))
                return types.SimpleNamespace(status=self.status)
        obj = ble.BleLoad.__new__(ble.BleLoad)
        obj.characteristic = Characteristic()
        with patch.dict(sys.modules, {gatt.__name__: gatt, streams.__name__: streams}):
            asyncio.run(obj._send_level(100))
            asyncio.run(obj._send_bands(range(8)))
            obj.characteristic.status = 'failed'
            with self.assertRaises(SyncUnavailable):
                asyncio.run(obj._send_level(100))
        self.assertEqual(calls[0], (bytes((34, 100, 10, 10, 30)), 'response'))
        self.assertEqual(calls[1], (bytes((35, *range(8))), 'response'))


if __name__ == '__main__':
    unittest.main()
