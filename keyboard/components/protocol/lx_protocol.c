#include <string.h>
#include "lx_protocol.h"

static uint16_t crc16(const uint8_t *p, size_t n)
{
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= (uint16_t)*p++ << 8;
        for (unsigned i = 0; i < 8; i++)
            crc = (crc & 0x8000) ? (crc << 1) ^ 0x1021 : crc << 1;
    }
    return crc;
}

static uint32_t get32(const uint8_t *p)
{
    return p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static void put32(uint8_t *p, uint32_t v)
{
    for (unsigned i = 0; i < 4; i++) p[i] = v >> (8 * i);
}

size_t lx_packet_encode_version(uint8_t *out, size_t capacity, uint8_t version, uint8_t type,
                                uint32_t sequence, uint32_t session,
                                const void *payload, uint16_t length)
{
    size_t total = 16 + length;
    if ((version != LX_PROTOCOL_V2 && version != LX_PROTOCOL_V3) ||
        length > LX_PAYLOAD_MAX || capacity < total || (length && !payload))
        return 0;
    out[0] = 'L';
    out[1] = 'X';
    out[2] = version;
    out[3] = type;
    out[4] = (uint8_t)length;
    out[5] = (uint8_t)(length >> 8);
    put32(out + 6, sequence);
    put32(out + 10, session);
    if (length) memcpy(out + 14, payload, length);
    uint16_t crc = crc16(out, total - 2);
    out[total - 2] = (uint8_t)crc;
    out[total - 1] = (uint8_t)(crc >> 8);
    return total;
}

size_t lx_packet_encode(uint8_t *out, size_t capacity, uint8_t type, uint32_t sequence,
                        uint32_t session, const void *payload, uint16_t length)
{
    return lx_packet_encode_version(out, capacity, LX_PROTOCOL_V2, type, sequence, session, payload, length);
}

size_t lx_packet_encode_v3(uint8_t *out, size_t capacity, uint8_t type, uint32_t sequence,
                           uint32_t session, const void *payload, uint16_t length)
{
    return lx_packet_encode_version(out, capacity, LX_PROTOCOL_V3, type, sequence, session, payload, length);
}

static bool decode_impl(const uint8_t *data, size_t n, uint8_t required_version, lx_packet_t *out)
{
    if (n < 16 || n > LX_PACKET_MAX || data[0] != 'L' || data[1] != 'X') return false;
    uint8_t ver = data[2];
    if (required_version) {
        if (ver != required_version) return false;
    } else if (ver != LX_PROTOCOL_V2 && ver != LX_PROTOCOL_V3) {
        return false;
    }
    unsigned size = data[4] | (unsigned)data[5] << 8;
    if (size > LX_PAYLOAD_MAX || n != 16 + size ||
        crc16(data, n - 2) != (data[n - 2] | (uint16_t)data[n - 1] << 8))
        return false;
    *out = (lx_packet_t){
        .type = data[3],
        .length = (uint16_t)size,
        .sequence = get32(data + 6),
        .session = get32(data + 10),
        .payload = data + 14,
        .version = ver,
    };
    return true;
}

bool lx_packet_decode(const uint8_t *data, size_t n, lx_packet_t *out)
{
    return decode_impl(data, n, LX_PROTOCOL_V2, out);
}

bool lx_packet_decode_v3(const uint8_t *data, size_t n, lx_packet_t *out)
{
    return decode_impl(data, n, LX_PROTOCOL_V3, out);
}

bool lx_packet_decode_any(const uint8_t *data, size_t n, lx_packet_t *out)
{
    return decode_impl(data, n, 0, out);
}

static void stream_feed_impl(lx_stream_t *s, const uint8_t *data, size_t length,
                             uint8_t required_version, lx_packet_callback_t callback, void *arg)
{
    for (size_t i = 0; i < length; i++) {
        s->bytes[s->length++] = data[i];
        while (s->length >= 16) {
            size_t payload = s->bytes[4] | (size_t)s->bytes[5] << 8;
            size_t total = 16 + payload;
            uint8_t ver = s->bytes[2];
            bool ver_ok = required_version ? (ver == required_version)
                                           : (ver == LX_PROTOCOL_V2 || ver == LX_PROTOCOL_V3);
            bool header = s->bytes[0] == 'L' && s->bytes[1] == 'X' && ver_ok && payload <= LX_PAYLOAD_MAX;
            if (header && s->length < total) break;
            lx_packet_t packet;
            size_t used = 1;
            if (header && decode_impl(s->bytes, total, required_version, &packet)) {
                callback(&packet, arg);
                used = total;
            }
            memmove(s->bytes, s->bytes + used, s->length - used);
            s->length -= used;
        }
    }
}

void lx_stream_feed(lx_stream_t *s, const uint8_t *data, size_t length,
                    lx_packet_callback_t callback, void *arg)
{
    stream_feed_impl(s, data, length, LX_PROTOCOL_V2, callback, arg);
}

void lx_stream_feed_any(lx_stream_t *s, const uint8_t *data, size_t length,
                        lx_packet_callback_t callback, void *arg)
{
    stream_feed_impl(s, data, length, 0, callback, arg);
}

typedef struct {
    unsigned v2_count;
    unsigned v3_count;
} test_counts_t;

static void count_packet(const lx_packet_t *packet, void *arg)
{
    test_counts_t *c = arg;
    if (packet->version == LX_PROTOCOL_V2) c->v2_count++;
    else if (packet->version == LX_PROTOCOL_V3) c->v3_count++;
}

unsigned lx_protocol_selftest(void)
{
    uint8_t data[LX_PACKET_MAX], payload[] = {1, 2, 3, 4, 5, 6, 7, 8};
    lx_packet_t p;
    size_t n = lx_packet_encode(data, sizeof(data), LX_MSG_KEYBOARD, 0x12345678, 0x10203040, payload, 8);
    unsigned errors = 0;
    const uint8_t golden[] = {
        0x4c, 0x58, 2, 1, 8, 0,
        0x78, 0x56, 0x34, 0x12,
        0x40, 0x30, 0x20, 0x10,
        1, 2, 3, 4, 5, 6, 7, 8,
        0x3b, 0xe3
    };
    if (n != sizeof(golden) || memcmp(data, golden, sizeof(golden))) errors++;
    if (n != 24 || !lx_packet_decode(data, n, &p) || p.version != LX_PROTOCOL_V2 ||
        p.sequence != 0x12345678 || p.session != 0x10203040 || memcmp(p.payload, payload, 8)) errors++;
    if (lx_packet_decode_v3(data, n, &p)) errors++;

    lx_stream_t stream = {0};
    test_counts_t counts = {0};
    for (unsigned i = 0; i < n; i++) lx_stream_feed(&stream, data + i, 1, count_packet, &counts);
    if (counts.v2_count != 1 || counts.v3_count != 0 || stream.length) errors++;
    for (unsigned i = 0; i < n; i++) if (lx_packet_decode(data, i, &p)) errors++;
    data[14] ^= 1;
    if (lx_packet_decode(data, n, &p)) errors++;
    lx_stream_feed(&stream, data, n, count_packet, &counts);
    lx_stream_feed(&stream, golden, sizeof(golden), count_packet, &counts);
    if (counts.v2_count != 2) errors++;
    if (lx_packet_encode(data, 16, 1, 0, 0, payload, 8)) errors++;

    /* LX v3 encode/decode and dual-version stream coexistence checks. */
    uint8_t v3_buf[LX_PACKET_MAX];
    size_t v3_n = lx_packet_encode_v3(v3_buf, sizeof(v3_buf), LX_V3_MSG_INFO_GET, 0x01020304, 0, NULL, 0);
    if (v3_n != 16 || v3_buf[2] != LX_PROTOCOL_V3 || v3_buf[3] != LX_V3_MSG_INFO_GET) errors++;
    if (lx_packet_decode(v3_buf, v3_n, &p)) errors++;
    if (!lx_packet_decode_v3(v3_buf, v3_n, &p) || p.version != LX_PROTOCOL_V3 ||
        p.type != LX_V3_MSG_INFO_GET || p.sequence != 0x01020304 || p.length != 0) errors++;

    /* Strict v2 stream must ignore v3 frames; dual stream must accept both. */
    lx_stream_t v2_only = {0};
    test_counts_t v2_only_counts = {0};
    lx_stream_feed(&v2_only, v3_buf, v3_n, count_packet, &v2_only_counts);
    if (v2_only_counts.v2_count != 0 || v2_only_counts.v3_count != 0) errors++;

    lx_stream_t dual = {0};
    test_counts_t dual_counts = {0};
    const uint8_t noise[] = {0xAA, 'L', 'X', 4, 0};
    lx_stream_feed_any(&dual, noise, sizeof(noise), count_packet, &dual_counts);
    lx_stream_feed_any(&dual, golden, sizeof(golden), count_packet, &dual_counts);
    for (unsigned i = 0; i < v3_n; i++)
        lx_stream_feed_any(&dual, v3_buf + i, 1, count_packet, &dual_counts);
    if (dual_counts.v2_count != 1 || dual_counts.v3_count != 1 || dual.length != 0) errors++;
    if (lx_packet_encode_version(data, sizeof(data), 4, 1, 0, 0, NULL, 0) != 0) errors++;

    return errors;
}
