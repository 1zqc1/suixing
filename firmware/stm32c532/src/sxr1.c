#include "sxr1.h"
#include <string.h>

uint16_t sxr1_crc16(const uint8_t *bytes, size_t length)
{
    uint16_t crc = UINT16_C(0xffff);
    if (!bytes && length != 0) {
        return 0;
    }
    for (size_t i = 0; i < length; ++i) {
        crc ^= (uint16_t)((uint16_t)bytes[i] << 8);
        for (unsigned bit = 0; bit < 8; ++bit) {
            crc = (uint16_t)(((uint32_t)crc << 1) ^
                             ((crc & UINT16_C(0x8000)) ? UINT32_C(0x1021) : 0u));
        }
    }
    return crc;
}

static uint64_t read_le(const uint8_t *bytes, size_t length)
{
    uint64_t value = 0;
    for (size_t i = 0; i < length; ++i) {
        value |= (uint64_t)bytes[i] << (8u * i);
    }
    return value;
}

sxr1_wire_result sxr1_decode(const uint8_t *bytes, size_t length, sxr1_frame *out)
{
    if (!out) {
        return SXR1_WIRE_ARGUMENT;
    }
    memset(out, 0, sizeof *out);
    if (!bytes) {
        return SXR1_WIRE_ARGUMENT;
    }
    if (length != SXR1_FRAME_SIZE) {
        return SXR1_WIRE_LENGTH;
    }
    if (memcmp(bytes, "SXR1", 4) != 0) {
        return SXR1_WIRE_MAGIC;
    }
    if (bytes[4] != 1) {
        return SXR1_WIRE_VERSION;
    }
    if (bytes[5] != 1) {
        return SXR1_WIRE_TYPE;
    }
    if (read_le(bytes + 48, 2) != sxr1_crc16(bytes, SXR1_CRC_SIZE)) {
        return SXR1_WIRE_CRC;
    }
    sxr1_frame frame = {
        .quality = bytes[6], .reason = bytes[7],
        .session_id = (uint32_t)read_le(bytes + 8, 4),
        .sequence = (uint32_t)read_le(bytes + 12, 4),
        .sample_ns = read_le(bytes + 16, 8),
        .generated_ns = read_le(bytes + 24, 8),
        .valid_ms = (uint16_t)read_le(bytes + 32, 2),
        .source_age_ms = (uint16_t)read_le(bytes + 34, 2),
        .ttc_min_ms = (uint16_t)read_le(bytes + 36, 2),
        .ttc_max_ms = (uint16_t)read_le(bytes + 38, 2),
        .left = bytes[40], .straight = bytes[41], .right = bytes[42],
        .flags = bytes[43], .speed_limit_centi = (uint16_t)read_le(bytes + 44, 2)
    };
    if ((frame.quality & 0xe0u) != 0 || frame.reason > 6 ||
        frame.left > 3 || frame.straight > 3 || frame.right > 3 ||
        (frame.flags & 0xf0u) != 0 || frame.generated_ns == 0 ||
        frame.sample_ns > frame.generated_ns) {
        return SXR1_WIRE_FIELDS;
    }
    /* The handoff explicitly represents no observations by sample=0,
     * unknown risks, unknown validity and no observation/semantic quality. */
    if (frame.sample_ns == 0 && (frame.left != 0 || frame.straight != 0 ||
        frame.right != 0 || frame.valid_ms != SXR1_NULL_U16 ||
        (frame.quality & 0x0fu) != 0)) {
        return SXR1_WIRE_FIELDS;
    }
    *out = frame;
    return SXR1_WIRE_OK;
}
