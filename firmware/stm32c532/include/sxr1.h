#ifndef SUIXING_STM32_SXR1_H
#define SUIXING_STM32_SXR1_H

#include <stddef.h>
#include <stdint.h>

#define SXR1_FRAME_SIZE 64u
#define SXR1_CRC_SIZE 48u
#define SXR1_NULL_U16 UINT16_MAX

typedef enum {
    SXR1_WIRE_OK, SXR1_WIRE_ARGUMENT, SXR1_WIRE_LENGTH,
    SXR1_WIRE_MAGIC, SXR1_WIRE_VERSION, SXR1_WIRE_TYPE,
    SXR1_WIRE_CRC, SXR1_WIRE_FIELDS
} sxr1_wire_result;

typedef struct {
    uint32_t session_id, sequence;
    uint64_t sample_ns, generated_ns;
    uint16_t valid_ms, source_age_ms, ttc_min_ms, ttc_max_ms, speed_limit_centi;
    uint8_t quality, reason, left, straight, right, flags;
} sxr1_frame;

uint16_t sxr1_crc16(const uint8_t *bytes, size_t length);
/* No wire-struct casts. On any error, a non-null out is cleared. Reserved
 * bytes 46..47 and 50..63 are ignored; only 0..47 participate in CRC. */
sxr1_wire_result sxr1_decode(const uint8_t *bytes, size_t length, sxr1_frame *out);

#endif
