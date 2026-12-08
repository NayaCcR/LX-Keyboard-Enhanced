"""PC music level: WASAPI loopback capture -> CONTROL op 34 to the keyboard."""
import queue
import threading
import time

import numpy as np

from lx_protocol import CONTROL, Packet, encode

SAMPLE_RATE = 48000
BLOCK = 960          # 20 ms
SEND_INTERVAL = 1 / 25
FLOOR_DB = -60.0
DEFAULT_DEVICE = '系统默认输出'
FFT_SIZE = 1024
BAND_EDGES = (40.0, 100.0, 200.0, 400.0, 800.0, 1600.0, 3200.0, 6400.0, 12000.0)
BAND_FLOOR_DB = -70.0
BAND_TOP_DB = -10.0


def loopback_devices():
    """Loopback (speaker) devices usable for capture, plus the default entry."""
    names = [DEFAULT_DEVICE]
    try:
        import soundcard as sc
        seen = set()
        for mic in sc.all_microphones(include_loopback=True):
            if not getattr(mic, 'isloopback', False):
                continue
            name = str(mic.name)
            if name not in seen:
                seen.add(name)
                names.append(name)
    except Exception:
        pass
    return names


class Streamer:
    """Pushes op 34 levels through the app's shared serial bus."""

    def __init__(self, session_factory, channel=None):
        self.session_factory = session_factory
        self.channel = channel
        self.kind = None
        self.session = None
        self.ble = None

    # -- opening -------------------------------------------------------
    def open(self):
        self.close()
        if self.channel == 'usb':
            self._open_serial('keyboard')
        elif self.channel == 'receiver':
            self._open_serial('receiver')
        elif self.channel == 'ble':
            self._open_ble()
        else:
            self._open_auto()

    def _session_for(self, role):
        from device import devices
        from load_protocol import identity
        from lx_protocol import CONTROL_REPLY
        candidates = [d for d in devices() if d['role'] == role]
        if len(candidates) != 1:
            raise RuntimeError('请只连接一台要控制的设备')
        if self.session_factory is None:
            raise RuntimeError('串口通道不可用')
        session = self.session_factory(candidates[0]['port'], role)
        try:
            peer = identity(session.exchange(CONTROL, b'', CONTROL_REPLY, 1.25).payload)
        except Exception as error:
            raise RuntimeError('串口暂不可用（%s 被占用或键盘已重新枚举），正在重试'
                               % candidates[0]['port']) from error
        return session, peer

    def _open_serial(self, role):
        session, peer = self._session_for(role)
        if role == 'keyboard' and peer['mode'] != 0:
            raise RuntimeError('键盘不在 USB 模式，请切换后再试')
        if role == 'receiver' and peer['mode'] not in (2, 3):
            raise RuntimeError('接收器尚未连上键盘')
        self.kind = 'usb' if role == 'keyboard' else 'receiver'
        self.session = session
        self.peer = peer

    def _open_ble(self):
        from ble_load import BleLoad
        ble = BleLoad()
        peer = ble.probe()
        if not peer or peer['mode'] != 1:
            ble.close()
            raise RuntimeError('蓝牙键盘未连接或不在蓝牙模式')
        self.kind = 'ble'
        self.ble = ble
        self.peer = peer

    def _open_auto(self):
        errors = []
        for opener in (lambda: self._open_serial('keyboard'), self._open_ble,
                       lambda: self._open_serial('receiver')):
            try:
                opener()
                return
            except Exception as error:
                errors.append(str(error))
        raise RuntimeError('未找到可用通道：' + ' / '.join(errors[-2:]))

    # -- sending -------------------------------------------------------
    def _send_serial(self, payload):
        if self.kind == 'receiver':
            from lx_protocol import CONTROL_REPLY
            from load_protocol import confirm
            # Receiver forwarding permits only one outstanding CONTROL request.
            reply = self.session.exchange(CONTROL, payload, CONTROL_REPLY)
            confirm(reply.payload, self.peer)
        else:
            self.session.send(CONTROL, payload)

    def send(self, level, base_pct=10, radius=10, hue_shift=30):
        level = max(0, min(255, int(level)))
        base_pct = max(0, min(40, int(base_pct)))
        radius = max(4, min(20, int(radius)))
        hue_shift = max(0, min(180, int(hue_shift)))
        if self.kind in ('usb', 'receiver'):
            self._send_serial(bytes((34, level, base_pct, radius, hue_shift)))
        elif self.kind == 'ble':
            self.ble.send_level(level, base_pct, radius, hue_shift)
        else:
            raise RuntimeError('通道未打开')

    def send_bands(self, bands):
        payload = bytes([35] + [max(0, min(255, int(v))) for v in list(bands)[:8]])
        if self.kind in ('usb', 'receiver'):
            self._send_serial(payload)
        elif self.kind == 'ble':
            self.ble.send_bands(list(bands)[:8])
        else:
            raise RuntimeError('通道未打开')

    def close(self):
        session, ble = self.session, self.ble
        self.session = self.ble = None
        self.kind = None
        if session is not None:
            try: session.close()
            except Exception: pass
        if ble is not None:
            try: ble.close()
            except Exception: pass

    @property
    def label(self):
        return {'usb': 'USB', 'ble': '蓝牙', 'receiver': '接收器'}.get(self.kind, '未连接')


class MusicSession:
    """Capture loopback audio and stream the level while running."""

    def __init__(self, device_name=None, channel=None, session_factory=None, gain_ref=None, base_ref=None, radius_ref=None, hue_ref=None):
        self.device_name = device_name
        self.channel = channel
        self.session_factory = session_factory
        self.gain_ref = gain_ref
        self.base_ref = base_ref
        self.radius_ref = radius_ref
        self.hue_ref = hue_ref
        self.events = queue.Queue()
        self.stop_event = threading.Event()
        self.thread = None
        self._buffer = np.zeros(0, dtype=np.float32)
        self._bands_env = [0.0] * 8

    def start(self):
        self.thread = threading.Thread(target=self._run, daemon=True)
        self.thread.start()

    def stop(self):
        self.stop_event.set()
        if self.thread:
            self.thread.join(timeout=2)
            self.thread = None

    def _run(self):
        try:
            # WASAPI capture runs on this worker thread, so initialize COM here.
            import ctypes
            ctypes.windll.ole32.CoInitialize(None)
        except Exception:
            pass
        while not self.stop_event.is_set():
            streamer = None
            try:
                streamer = Streamer(self.session_factory, self.channel)
                streamer.open()
                self.events.put(('connected', streamer.label))
                self._capture(streamer)
            except Exception as error:
                self.events.put(('error', str(error)))
                self.stop_event.wait(2.0)
            finally:
                if streamer is not None:
                    try: streamer.close()
                    except Exception: pass

    def _compute_bands(self):
        """8 段对数频谱，0..255，快起慢落。"""
        if self._buffer.shape[0] < FFT_SIZE:
            return [0] * 8
        window = np.hanning(FFT_SIZE)
        spectrum = np.abs(np.fft.rfft(self._buffer * window)) / (FFT_SIZE / 2)
        freqs = np.fft.rfftfreq(FFT_SIZE, 1.0 / SAMPLE_RATE)
        gain = self.gain_ref[0] if self.gain_ref is not None else 1.0
        out = []
        for index in range(8):
            low, high = BAND_EDGES[index], BAND_EDGES[index + 1]
            mask = (freqs >= low) & (freqs < high)
            magnitude = float(spectrum[mask].mean()) if mask.any() else 0.0
            db = 20.0 * np.log10(max(magnitude, 1e-7))
            norm = (db - BAND_FLOOR_DB) / (BAND_TOP_DB - BAND_FLOOR_DB)
            norm = max(0.0, min(1.0, norm * gain))
            previous = self._bands_env[index]
            self._bands_env[index] = norm if norm > previous else max(norm, previous - 0.15)
            out.append(int(round(self._bands_env[index] * 255)))
        return out

    def _capture(self, streamer):
        import soundcard as sc
        target = self.device_name or str(sc.default_speaker().name)
        microphone = sc.get_microphone(id=target, include_loopback=True)
        release = 0.0
        next_send = 0.0
        with microphone.recorder(samplerate=SAMPLE_RATE, channels=2, blocksize=BLOCK) as recorder:
            while not self.stop_event.is_set():
                data = recorder.record(numframes=BLOCK)
                mono = data.mean(axis=1) if data.ndim > 1 else data
                self._buffer = np.concatenate((self._buffer, mono.astype(np.float32)))[-FFT_SIZE:]
                rms = float(np.sqrt(np.mean(np.square(data, dtype=np.float64))))
                if self.gain_ref is not None:
                    rms *= self.gain_ref[0]
                db = 20.0 * np.log10(max(rms, 1e-6))
                norm = max(0.0, min(1.0, (db - FLOOR_DB) / -FLOOR_DB))
                if norm > release:
                    release = norm
                else:
                    release = max(norm, release - 0.10)
                now = time.monotonic()
                if now >= next_send:
                    next_send = now + SEND_INTERVAL
                    level = int(round(release * 255))
                    try:
                        streamer.send(level, self.base_ref[0] if self.base_ref is not None else 10,
                                      self.radius_ref[0] if self.radius_ref is not None else 10,
                                      self.hue_ref[0] if self.hue_ref is not None else 30)
                        streamer.send_bands(self._compute_bands())
                    except RuntimeError as error:
                        if '正在配置' in str(error):
                            time.sleep(0.2)  # config holds the port briefly
                            continue
                        raise
                    self.events.put(('level', level))
