"""LX v2 & v3 wire format, separate from the unchanged knob LX v1 protocol."""
from dataclasses import dataclass
import struct
import binascii

HEADER = struct.Struct('<2sBBHII')
MAX_PAYLOAD = 234
VERSION_V2 = 2
VERSION_V3 = 3
V3_MINOR = 0

# LX v2 message types (preserved unchanged)
KEYBOARD, ACK, KEEPALIVE, LED_STATE, MOUSE, CONSUMER, HELLO, RELEASE, HOST_STATS, TEXT, CONFIG = range(1, 12)
CONTROL, CONTROL_REPLY = 12, 13
SETUP, SETUP_REPLY = 14, 15
ACTIVATION, ACTIVATION_REPLY = 16, 17
CUSTOM_KEYS, CUSTOM_KEYS_REPLY = 18, 19
LIGHTING, LIGHTING_REPLY = 20, 21
POWER, POWER_REPLY = 22, 23

# LX v3 independent message types (wire version == 3)
V3_INFO_GET, V3_INFO_REPLY = 0x40, 0x41
V3_STATUS_GET, V3_STATUS_REPLY = 0x42, 0x43
V3_BATTERY_GET, V3_BATTERY_REPLY = 0x44, 0x45
V3_MODE_SET, V3_MODE_REPLY = 0x46, 0x47
V3_BLE_STATUS_GET, V3_BLE_STATUS_REPLY = 0x48, 0x49
V3_BLE_ACTION, V3_BLE_ACTION_REPLY = 0x4A, 0x4B
V3_KNOB_GET, V3_KNOB_REPLY, V3_KNOB_SET = 0x4C, 0x4D, 0x4E
V3_KNOB_ACTION, V3_KNOB_ACTION_REPLY = 0x50, 0x51
V3_KNOB_TELEM_GET, V3_KNOB_TELEM_REPLY = 0x52, 0x53
V3_SCAN_DIAG_GET, V3_SCAN_DIAG_REPLY = 0x54, 0x55
V3_DIAG_LOG_GET, V3_DIAG_LOG_REPLY = 0x56, 0x57
V3_TYPING_STATS_GET, V3_TYPING_STATS_REPLY = 0x58, 0x59
V3_INPUT_CFG_GET, V3_INPUT_CFG_REPLY, V3_INPUT_CFG_SET = 0x5A, 0x5B, 0x5C
V3_KEYMAP_OP, V3_KEYMAP_REPLY = 0x5E, 0x5F
V3_TOUCH_CFG_GET, V3_TOUCH_CFG_REPLY, V3_TOUCH_CFG_SET = 0x60, 0x61, 0x62
V3_RESET_MODULE, V3_RESET_MODULE_REPLY = 0x64, 0x65
V3_WIFI_GET, V3_WIFI_SET, V3_WIFI_REPLY = 0x66, 0x67, 0x68
V3_NOTIFY_CFG_GET, V3_NOTIFY_CFG_SET, V3_NOTIFY_CFG_REPLY = 0x69, 0x6A, 0x6B
V3_OTA_CTRL, V3_OTA_REPLY = 0x6C, 0x6D
V3_ERROR_REPLY = 0x7F

# LX v3 unified status codes
V3_OK = 0
V3_ACCEPTED_REBOOT = 1
V3_ERR_INVALID_ARG = 2
V3_ERR_UNSUPPORTED = 3
V3_ERR_BUSY = 4
V3_ERR_FAILED = 5

# LX v3 capability bits
V3_CAP_BATTERY = 1 << 0
V3_CAP_BATTERY_EXACT = 1 << 1
V3_CAP_SLE = 1 << 2
V3_CAP_USB_CDC_ONLY = 1 << 3
V3_CAP_BLE_MGMT = 1 << 4
V3_CAP_BLE_BAS = 1 << 5
V3_CAP_VOICE = 1 << 6
V3_CAP_LIGHTING = 1 << 7
V3_CAP_POWER_POLICY = 1 << 8
V3_CAP_CUSTOM_KEYS = 1 << 9
V3_CAP_KNOB_CTRL = 1 << 10
V3_CAP_HOT_SWITCH = 1 << 11
V3_CAP_DIAG_LOG = 1 << 12
V3_CAP_NKRO_EAGER = 1 << 13
V3_CAP_VIA_RAW = 1 << 14
V3_CAP_TYPING_HUD = 1 << 15
V3_CAP_TOUCH_BAR = 1 << 16
V3_CAP_KEYMAP_V3 = 1 << 17
V3_CAP_WIFI_NET = 1 << 18
V3_CAP_OTA_WIRELESS = 1 << 19

# USB policies & BLE actions
USB_POLICY_HID_CDC, USB_POLICY_CDC_ONLY, USB_POLICY_HOST, USB_POLICY_AUTO = 0, 1, 2, 3
BLE_SLOT_COUNT = 3
BLE_OP_PAIRING_START = 1
BLE_OP_SELECT_SLOT = 2
BLE_OP_CLEAR_SLOT = 3
BLE_OP_CLEAR_ALL = 4
BLE_OP_DISCONNECT = 5
BLE_OP_SET_POWER_MODE = 6
BLE_OP_SET_NAME = 7


@dataclass(frozen=True)
class Packet:
    type: int
    sequence: int
    session: int
    payload: bytes = b''
    version: int = VERSION_V2


def encode_version(packet: Packet, version: int | None = None) -> bytes:
    ver = packet.version if version is None else version
    if ver not in (VERSION_V2, VERSION_V3):
        raise ValueError('unsupported protocol version')
    if len(packet.payload) > MAX_PAYLOAD:
        raise ValueError('payload too long')
    body = HEADER.pack(b'LX', ver, packet.type, len(packet.payload), packet.sequence, packet.session) + packet.payload
    return body + struct.pack('<H', binascii.crc_hqx(body, 0xffff))


def encode(packet: Packet) -> bytes:
    return encode_version(packet, VERSION_V2)


def encode_v3(packet: Packet) -> bytes:
    return encode_version(packet, VERSION_V3)


def decode_any(data: bytes, *, required_version: int | None = None) -> Packet:
    if not 16 <= len(data) <= 250:
        raise ValueError('packet length')
    magic, version, kind, length, sequence, session = HEADER.unpack_from(data)
    if magic != b'LX' or length > MAX_PAYLOAD or len(data) != 16 + length:
        raise ValueError('packet header')
    if required_version is not None:
        if version != required_version:
            raise ValueError('packet version')
    elif version not in (VERSION_V2, VERSION_V3):
        raise ValueError('packet version')
    if binascii.crc_hqx(data[:-2], 0xffff) != struct.unpack_from('<H', data, len(data) - 2)[0]:
        raise ValueError('packet CRC')
    return Packet(kind, sequence, session, data[14:-2], version)


def decode(data: bytes) -> Packet:
    return decode_any(data, required_version=VERSION_V2)


def decode_v3(data: bytes) -> Packet:
    return decode_any(data, required_version=VERSION_V3)


class StreamDecoder:
    """Handles serial/TCP/BLE splits with bounded buffering; only valid frames escape."""

    def __init__(self, accept_versions=(VERSION_V2,)):
        self.buffer = bytearray()
        self.accept_versions = tuple(accept_versions)

    def feed(self, data: bytes):
        packets = []
        for byte in data:
            self.buffer.append(byte)
            while len(self.buffer) >= 16:
                length = int.from_bytes(self.buffer[4:6], 'little')
                if (self.buffer[:2] != b'LX' or self.buffer[2] not in self.accept_versions
                        or length > MAX_PAYLOAD):
                    del self.buffer[0]
                    continue
                if len(self.buffer) < 16 + length:
                    break
                try:
                    packet = decode_any(bytes(self.buffer[:16 + length]))
                except ValueError:
                    del self.buffer[0]
                    continue
                if packet.version not in self.accept_versions:
                    del self.buffer[0]
                    continue
                packets.append(packet)
                del self.buffer[:16 + length]
        return packets
