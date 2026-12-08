"""Shared serial link so telemetry and music levels can use one COM port."""
import threading
import time

import serial

from lx_protocol import ACK, HOST_STATS, Packet, StreamDecoder, encode


class KeyboardBus:
    """One connection per device port, serialized so callers never fight."""

    def __init__(self):
        self.lock = threading.Lock()
        self.ports = {}
        self.sequence = 0
        self.paused = False

    # -- connection ----------------------------------------------------
    def _entry(self, port):
        entry = self.ports.get(port)
        if entry is not None and entry['serial'].is_open:
            return entry
        handle = serial.Serial(port=None, baudrate=115200, timeout=.05, write_timeout=.5)
        handle.dtr = False
        handle.rts = False
        handle.port = port
        handle.open()
        entry = {'serial': handle, 'decoder': StreamDecoder()}
        self.ports[port] = entry
        return entry

    @staticmethod
    def _drain(entry):
        waiting = entry['serial'].in_waiting
        if waiting:
            entry['decoder'].feed(entry['serial'].read(waiting))

    def _discard(self, port):
        entry = self.ports.pop(port, None)
        if entry is not None:
            try: entry['serial'].close()
            except Exception: pass

    # -- traffic -------------------------------------------------------
    def send(self, port, kind, payload):
        with self.lock:
            if self.paused:
                raise RuntimeError('设备正在配置，稍后重试')
            try:
                entry = self._entry(port)
                self._drain(entry)
                self.sequence = (self.sequence + 1) & 0xFFFFFFFF
                entry['serial'].write(encode(Packet(kind, self.sequence, 0, payload)))
            except OSError:
                self._discard(port)
                raise

    def exchange(self, port, kind, payload, reply_kind, timeout=1.5):
        with self.lock:
            if self.paused:
                raise RuntimeError('设备正在配置，稍后重试')
            try:
                entry = self._entry(port)
                self._drain(entry)
                self.sequence = (self.sequence + 1) & 0xFFFFFFFF
                sequence = self.sequence
                entry['serial'].write(encode(Packet(kind, sequence, 0, payload)))
                until = time.monotonic() + timeout
                while time.monotonic() < until:
                    for packet in entry['decoder'].feed(entry['serial'].read(256)):
                        if packet.sequence == sequence and packet.type == reply_kind:
                            return packet
                raise TimeoutError(f'{port}: no reply')
            except OSError:
                self._discard(port)
                raise

    # -- handoff -------------------------------------------------------
    def pause(self):
        import logging
        log=logging.getLogger('lx.lifecycle')
        log.info('bus pause: waiting')
        with self.lock:
            self.paused = True
            self._close_locked()
        log.info('bus pause: closed')

    def resume(self):
        with self.lock:
            self.paused = False

    def close(self):
        with self.lock:
            self._close_locked()

    def _close_locked(self):
        for entry in self.ports.values():
            try: entry['serial'].close()
            except Exception: pass
        self.ports.clear()

    def session(self, port, role='keyboard'):
        return BusSession(self, port, role)


class BusSession:
    """Device-shaped adapter backed by the shared bus."""

    def __init__(self, bus, port, role='keyboard'):
        self.bus = bus
        self.port = port
        self.role = role

    def exchange(self, kind, payload, reply_kind, timeout=1.5):
        return self.bus.exchange(self.port, kind, payload, reply_kind, timeout)

    def send(self, kind, payload):
        return self.bus.send(self.port, kind, payload)

    def stats(self, values):
        cpu, gpu, ram = values['cpu'], values['gpu'], values['ram']
        if any(type(v) is not int for v in (cpu, gpu, ram)) or not (
                0 <= cpu <= 100 and 0 <= ram <= 100 and (0 <= gpu <= 100 or gpu == 0xFF)):
            raise ValueError('Invalid load sample')
        reply = self.exchange(HOST_STATS, bytes((cpu, gpu, ram)), ACK)
        if reply.payload:
            raise RuntimeError('负载同步响应不匹配')

    def close(self):
        """The bus owns the handle; sessions never close it."""
        return None
