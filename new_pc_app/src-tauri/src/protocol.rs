//! LX v2 & v3 wire protocol framing and streaming decoder.
//! Matches `keyboard/components/protocol/lx_protocol.c` and `LX_V3.md`.

pub const HEADER_LEN: usize = 14;
pub const CRC_LEN: usize = 2;
pub const MIN_FRAME_LEN: usize = HEADER_LEN + CRC_LEN;
pub const MAX_PAYLOAD: usize = 234;
pub const MAX_FRAME_LEN: usize = MIN_FRAME_LEN + MAX_PAYLOAD;

pub const PROTOCOL_V2: u8 = 2;
pub const PROTOCOL_V3: u8 = 3;

/* LX v2 message types */
#[cfg(test)]
pub const KIND_KEYBOARD: u8 = 1;
pub const KIND_HELLO: u8 = 7;
#[cfg(test)]
pub const KIND_TEXT: u8 = 10;
pub const KIND_CONTROL: u8 = 12;
pub const KIND_CONTROL_REPLY: u8 = 13;
pub const KIND_CUSTOM_KEYS: u8 = 18;
pub const KIND_CUSTOM_KEYS_REPLY: u8 = 19;
pub const KIND_LIGHTING: u8 = 20;
pub const KIND_LIGHTING_REPLY: u8 = 21;
pub const KIND_POWER: u8 = 22;
pub const KIND_POWER_REPLY: u8 = 23;

/* LX v3 independent message types (wire version == 3) */
pub const V3_INFO_GET: u8 = 0x40;
pub const V3_INFO_REPLY: u8 = 0x41;
pub const V3_STATUS_GET: u8 = 0x42;
pub const V3_STATUS_REPLY: u8 = 0x43;
pub const V3_BATTERY_GET: u8 = 0x44;
pub const V3_BATTERY_REPLY: u8 = 0x45;
pub const V3_MODE_SET: u8 = 0x46;
pub const V3_MODE_REPLY: u8 = 0x47;
pub const V3_BLE_STATUS_GET: u8 = 0x48;
pub const V3_BLE_STATUS_REPLY: u8 = 0x49;
pub const V3_BLE_ACTION: u8 = 0x4A;
pub const V3_BLE_ACTION_REPLY: u8 = 0x4B;
pub const V3_KNOB_GET: u8 = 0x4C;
pub const V3_KNOB_REPLY: u8 = 0x4D;
pub const V3_KNOB_SET: u8 = 0x4E;
pub const V3_KNOB_ACTION: u8 = 0x50;
pub const V3_KNOB_ACTION_REPLY: u8 = 0x51;
pub const V3_KNOB_TELEM_GET: u8 = 0x52;
pub const V3_KNOB_TELEM_REPLY: u8 = 0x53;
pub const V3_DIAG_LOG_GET: u8 = 0x56;
pub const V3_DIAG_LOG_REPLY: u8 = 0x57;
pub const V3_TYPING_STATS_GET: u8 = 0x58;
pub const V3_TYPING_STATS_REPLY: u8 = 0x59;
pub const V3_INPUT_CFG_GET: u8 = 0x5A;
pub const V3_INPUT_CFG_REPLY: u8 = 0x5B;
pub const V3_INPUT_CFG_SET: u8 = 0x5C;
pub const V3_KEYMAP_OP: u8 = 0x5E;
pub const V3_KEYMAP_REPLY: u8 = 0x5F;
pub const V3_TOUCH_CFG_GET: u8 = 0x60;
pub const V3_TOUCH_CFG_REPLY: u8 = 0x61;
pub const V3_TOUCH_CFG_SET: u8 = 0x62;
pub const V3_RESET_MODULE: u8 = 0x64;
pub const V3_RESET_MODULE_REPLY: u8 = 0x65;
pub const V3_WIFI_GET: u8 = 0x66;
pub const V3_WIFI_SET: u8 = 0x67;
pub const V3_WIFI_REPLY: u8 = 0x68;
pub const V3_NOTIFY_CFG_GET: u8 = 0x69;
pub const V3_NOTIFY_CFG_SET: u8 = 0x6A;
pub const V3_NOTIFY_CFG_REPLY: u8 = 0x6B;
pub const V3_OTA_CTRL: u8 = 0x6C;
pub const V3_OTA_REPLY: u8 = 0x6D;
pub const V3_ERROR_REPLY: u8 = 0x7F;

/* Unified LX v3 status codes (reply payload byte 0) */
pub const V3_OK: u8 = 0;
pub const V3_ACCEPTED_REBOOT: u8 = 1;
pub const V3_ERR_INVALID_ARG: u8 = 2;
pub const V3_ERR_UNSUPPORTED: u8 = 3;
pub const V3_ERR_BUSY: u8 = 4;
pub const V3_ERR_FAILED: u8 = 5;

pub fn v3_status_message(code: u8) -> &'static str {
    match code {
        V3_OK => "操作成功",
        V3_ACCEPTED_REBOOT => "键盘已接受设置，正在重启生效",
        V3_ERR_INVALID_ARG => "参数超出有效范围或模式与 USB 策略组合冲突",
        V3_ERR_UNSUPPORTED => "当前硬件或固件编译变体不支持该功能",
        V3_ERR_BUSY => "设备当前正忙（如正在配网、切换模式或蓝牙栈未在当前模式运行）",
        V3_ERR_FAILED => "设备内部执行或 NVS 保存失败",
        _ => "设备返回未知状态码",
    }
}

#[derive(Debug, Clone, PartialEq, Eq)]
pub struct Packet {
    pub version: u8,
    pub kind: u8,
    pub sequence: u32,
    pub session: u32,
    pub payload: Vec<u8>,
}

impl Packet {
    pub fn new_v2(kind: u8, sequence: u32, session: u32, payload: impl Into<Vec<u8>>) -> Self {
        Self {
            version: PROTOCOL_V2,
            kind,
            sequence,
            session,
            payload: payload.into(),
        }
    }

    pub fn new_v3(kind: u8, sequence: u32, session: u32, payload: impl Into<Vec<u8>>) -> Self {
        Self {
            version: PROTOCOL_V3,
            kind,
            sequence,
            session,
            payload: payload.into(),
        }
    }
}

/// CRC-16/CCITT-FALSE (poly 0x1021, init 0xFFFF), identical to Python `binascii.crc_hqx(body, 0xffff)`.
pub fn crc16_ccitt_false(data: &[u8]) -> u16 {
    let mut crc: u16 = 0xFFFF;
    for &byte in data {
        crc ^= (byte as u16) << 8;
        for _ in 0..8 {
            if (crc & 0x8000) != 0 {
                crc = (crc << 1) ^ 0x1021;
            } else {
                crc <<= 1;
            }
        }
    }
    crc
}

pub fn encode(packet: &Packet) -> Result<Vec<u8>, String> {
    if packet.version != PROTOCOL_V2 && packet.version != PROTOCOL_V3 {
        return Err(format!("不支持的协议版本：{}", packet.version));
    }
    if packet.payload.len() > MAX_PAYLOAD {
        return Err("协议负载超过最大长度（234 字节）".to_string());
    }
    let mut frame = Vec::with_capacity(MIN_FRAME_LEN + packet.payload.len());
    frame.extend_from_slice(b"LX");
    frame.push(packet.version);
    frame.push(packet.kind);
    frame.extend_from_slice(&(packet.payload.len() as u16).to_le_bytes());
    frame.extend_from_slice(&packet.sequence.to_le_bytes());
    frame.extend_from_slice(&packet.session.to_le_bytes());
    frame.extend_from_slice(&packet.payload);

    let crc = crc16_ccitt_false(&frame);
    frame.extend_from_slice(&crc.to_le_bytes());
    Ok(frame)
}

pub fn decode_any(data: &[u8]) -> Result<Packet, String> {
    if !(MIN_FRAME_LEN..=MAX_FRAME_LEN).contains(&data.len()) {
        return Err("协议帧长度无效".to_string());
    }
    if &data[0..2] != b"LX" {
        return Err("协议帧头魔数无效".to_string());
    }
    let version = data[2];
    if version != PROTOCOL_V2 && version != PROTOCOL_V3 {
        return Err("协议帧版本无效".to_string());
    }
    let kind = data[3];
    let length = u16::from_le_bytes([data[4], data[5]]) as usize;
    if length > MAX_PAYLOAD || data.len() != MIN_FRAME_LEN + length {
        return Err("协议帧长度字段与实际长度不匹配".to_string());
    }
    let sequence = u32::from_le_bytes([data[6], data[7], data[8], data[9]]);
    let session = u32::from_le_bytes([data[10], data[11], data[12], data[13]]);

    let crc_offset = data.len() - CRC_LEN;
    let expected_crc = u16::from_le_bytes([data[crc_offset], data[crc_offset + 1]]);
    if crc16_ccitt_false(&data[..crc_offset]) != expected_crc {
        return Err("协议帧 CRC 校验失败".to_string());
    }

    Ok(Packet {
        version,
        kind,
        sequence,
        session,
        payload: data[HEADER_LEN..crc_offset].to_vec(),
    })
}

#[cfg(test)]
pub fn decode_v2(data: &[u8]) -> Result<Packet, String> {
    let pkt = decode_any(data)?;
    if pkt.version != PROTOCOL_V2 {
        return Err("期望 LX v2 协议帧".to_string());
    }
    Ok(pkt)
}

pub struct StreamDecoder {
    buffer: Vec<u8>,
    accept_v2: bool,
    accept_v3: bool,
}

impl Default for StreamDecoder {
    fn default() -> Self {
        Self::new_dual()
    }
}

impl StreamDecoder {
    #[cfg(test)]
    pub fn new_v2() -> Self {
        Self {
            buffer: Vec::new(),
            accept_v2: true,
            accept_v3: false,
        }
    }

    pub fn new_v3() -> Self {
        Self {
            buffer: Vec::new(),
            accept_v2: false,
            accept_v3: true,
        }
    }

    pub fn new_dual() -> Self {
        Self {
            buffer: Vec::new(),
            accept_v2: true,
            accept_v3: true,
        }
    }

    fn accepts(&self, version: u8) -> bool {
        (version == PROTOCOL_V2 && self.accept_v2) || (version == PROTOCOL_V3 && self.accept_v3)
    }

    pub fn feed(&mut self, data: &[u8]) -> Vec<Packet> {
        let mut packets = Vec::new();
        for &byte in data {
            self.buffer.push(byte);
            while self.buffer.len() >= MIN_FRAME_LEN {
                let length = u16::from_le_bytes([self.buffer[4], self.buffer[5]]) as usize;
                let ver = self.buffer[2];
                if &self.buffer[..2] != b"LX" || !self.accepts(ver) || length > MAX_PAYLOAD {
                    self.buffer.remove(0);
                    continue;
                }
                let frame_len = MIN_FRAME_LEN + length;
                if self.buffer.len() < frame_len {
                    break;
                }
                match decode_any(&self.buffer[..frame_len]) {
                    Ok(packet) if self.accepts(packet.version) => {
                        packets.push(packet);
                        self.buffer.drain(..frame_len);
                    }
                    _ => {
                        self.buffer.remove(0);
                    }
                }
            }
        }
        packets
    }

    #[cfg(test)]
    pub fn buffered_len(&self) -> usize {
        self.buffer.len()
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    fn to_hex(bytes: &[u8]) -> String {
        bytes.iter().map(|b| format!("{b:02x}")).collect()
    }

    #[test]
    fn split_corrupt_recover_matches_python_test_vector() {
        let packet = Packet::new_v2(
            KIND_KEYBOARD,
            0x1234_5678,
            0x1020_3040,
            vec![1, 2, 3, 4, 5, 6, 7, 8],
        );
        let encoded = encode(&packet).expect("encode should succeed");
        assert_eq!(
            to_hex(&encoded),
            "4c5802010800785634124030201001020304050607083be3"
        );
        assert_eq!(decode_v2(&encoded).expect("decode should succeed"), packet);

        for cut in 0..=encoded.len() {
            let mut stream = StreamDecoder::new_v2();
            let mut out = stream.feed(&encoded[..cut]);
            out.extend(stream.feed(&encoded[cut..]));
            assert_eq!(out, vec![packet.clone()]);
        }

        let mut corrupt = encoded.clone();
        corrupt[14] ^= 1;
        let mut mixed = b"noise".to_vec();
        mixed.extend_from_slice(&corrupt);
        mixed.extend_from_slice(&encoded);
        let mut stream = StreamDecoder::new_v2();
        assert_eq!(stream.feed(&mixed), vec![packet.clone()]);

        for end in 0..encoded.len() {
            assert!(decode_v2(&encoded[..end]).is_err());
        }
    }

    #[test]
    fn dual_v2_and_v3_coexistence_and_bounds() {
        let v2_pkt = Packet::new_v2(KIND_TEXT, 0xFFFF_FFFF, 1, vec![b'x'; MAX_PAYLOAD]);
        let v2_raw = encode(&v2_pkt).expect("max v2 payload");
        assert_eq!(v2_raw.len(), MAX_FRAME_LEN);

        let v3_pkt = Packet::new_v3(V3_INFO_GET, 0x0102_0304, 0, vec![]);
        let v3_raw = encode(&v3_pkt).expect("v3 info get");
        assert_eq!(v3_raw.len(), MIN_FRAME_LEN);
        assert_eq!(v3_raw[2], PROTOCOL_V3);
        assert!(decode_v2(&v3_raw).is_err());

        let mut v2_only = StreamDecoder::new_v2();
        let mut combined = Vec::new();
        combined.extend_from_slice(&v3_raw);
        combined.extend_from_slice(&v2_raw);
        assert_eq!(v2_only.feed(&combined), vec![v2_pkt.clone()]);

        let mut dual = StreamDecoder::new_dual();
        assert_eq!(dual.feed(&combined), vec![v3_pkt, v2_pkt]);

        dual.feed(&vec![b'x'; 10_000]);
        assert!(dual.buffered_len() < MAX_FRAME_LEN);
    }
}
