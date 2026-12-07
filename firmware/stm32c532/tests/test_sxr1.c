#include "sxr1_receiver.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "fixtures.h"

static unsigned checks;
#define CHECK(condition) do { \
    ++checks; \
    if (!(condition)) { \
        fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE); \
    } \
} while (0)

static const uint64_t start = UINT64_C(500000000);
static const uint64_t generated = UINT64_C(1020000000);

static sxr1_time at(uint64_t local_ns)
{
    return (sxr1_time){local_ns, generated + (local_ns - start), true};
}

static sxr1_rx_config config(void)
{
    return (sxr1_rx_config){UINT64_C(200000000), UINT64_C(10000000),
                            UINT32_C(0x01234567), true};
}

static void reset(sxr1_receiver *rx)
{
    sxr1_rx_config cfg = config();
    CHECK(sxr1_rx_init(rx, &cfg));
}

static void put_le(uint8_t *bytes, uint64_t value, size_t length)
{
    for (size_t i = 0; i < length; ++i) {
        bytes[i] = (uint8_t)(value >> (8u * i));
    }
}

static void reseal(uint8_t bytes[64])
{
    put_le(bytes + 48, sxr1_crc16(bytes, 48), 2);
}

static void sequence(uint8_t bytes[64], uint32_t seq)
{
    memcpy(bytes, fixture_normal, 64);
    put_le(bytes + 12, seq, 4);
    reseal(bytes);
}

static sxr1_view view(const sxr1_receiver *rx)
{
    sxr1_view result = sxr1_rx_view(rx);
    CHECK(!result.motor_enabled);
    CHECK(result.stop_requested);
    CHECK(result.deny_reasons & SXR1_DENY_NO_MOTION_PROTOCOL);
    return result;
}

static void test_wire_and_original_fixtures(void)
{
    sxr1_frame frame;
    CHECK(sxr1_crc16((const uint8_t *)"123456789", 9) == UINT16_C(0x29b1));
    CHECK(sxr1_crc16(fixture_normal, 48) == UINT16_C(0x6cd1));
    CHECK(sxr1_decode(fixture_normal, 64, &frame) == SXR1_WIRE_OK);
    CHECK(frame.session_id == UINT32_C(0x01234567) && frame.sequence == 1);
    CHECK(frame.sample_ns == UINT64_C(1000000000) && frame.generated_ns == generated);
    CHECK(frame.valid_ms == 120 && frame.source_age_ms == 20);
    CHECK(frame.left == 1 && frame.straight == 1 && frame.right == 1);
    CHECK(frame.quality == 0x17 && frame.reason == 0 && frame.flags == 0);
    CHECK(frame.speed_limit_centi == UINT16_MAX && frame.ttc_min_ms == UINT16_MAX);
    const uint8_t *missing[] = {fixture_exact_expiry, fixture_both_missing};
    for (size_t i = 0; i < 2; ++i) {
        CHECK(sxr1_decode(missing[i], 64, &frame) == SXR1_WIRE_OK);
        CHECK(frame.sample_ns == 0 && frame.valid_ms == UINT16_MAX);
        CHECK(frame.left == 0 && frame.straight == 0 && frame.right == 0);
        CHECK(frame.sequence == i + 2 && frame.speed_limit_centi == 0 && frame.reason == 1);
    }
    uint8_t unaligned[65];
    memcpy(unaligned + 1, fixture_normal, 64);
    CHECK(sxr1_decode(unaligned + 1, 64, &frame) == SXR1_WIRE_OK);
}

static void test_wire_rejects_and_reserved_bytes(void)
{
    uint8_t bytes[65];
    sxr1_frame frame;
    CHECK(sxr1_decode(NULL, 64, &frame) == SXR1_WIRE_ARGUMENT);
    CHECK(sxr1_decode(fixture_normal, 64, NULL) == SXR1_WIRE_ARGUMENT);
    for (size_t n = 0; n < 66; ++n) {
        if (n != 64) {
            CHECK(sxr1_decode(fixture_normal, n, &frame) == SXR1_WIRE_LENGTH);
            CHECK(frame.session_id == 0 && frame.sample_ns == 0);
        }
    }
    for (size_t n = 0; n < 50; ++n) {
        for (unsigned bit = 0; bit < 8; ++bit) {
            memcpy(bytes, fixture_normal, 64);
            bytes[n] ^= (uint8_t)(1u << bit);
            CHECK(sxr1_decode(bytes, 64, &frame) != SXR1_WIRE_OK);
            CHECK(frame.sequence == 0 && frame.generated_ns == 0);
        }
    }
    memcpy(bytes, fixture_normal, 64);
    memset(bytes + 50, 0xa5, 14);
    CHECK(sxr1_decode(bytes, 64, &frame) == SXR1_WIRE_OK);
    bytes[46] = 0x91;
    reseal(bytes);
    CHECK(sxr1_decode(bytes, 64, &frame) == SXR1_WIRE_OK);
    const struct { size_t offset; uint8_t value; sxr1_wire_result want; } invalid[] = {
        {0, '!', SXR1_WIRE_MAGIC}, {4, 2, SXR1_WIRE_VERSION},
        {5, 2, SXR1_WIRE_TYPE}, {6, 0x80, SXR1_WIRE_FIELDS},
        {7, 7, SXR1_WIRE_FIELDS}, {40, 4, SXR1_WIRE_FIELDS},
        {41, 255, SXR1_WIRE_FIELDS}, {42, 4, SXR1_WIRE_FIELDS},
        {43, 0x80, SXR1_WIRE_FIELDS}
    };
    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; ++i) {
        memcpy(bytes, fixture_normal, 64);
        bytes[invalid[i].offset] = invalid[i].value;
        reseal(bytes);
        CHECK(sxr1_decode(bytes, 64, &frame) == invalid[i].want);
    }
    memcpy(bytes, fixture_normal, 64);
    put_le(bytes + 24, 0, 8);
    reseal(bytes);
    CHECK(sxr1_decode(bytes, 64, &frame) == SXR1_WIRE_FIELDS);
    memcpy(bytes, fixture_normal, 64);
    put_le(bytes + 16, generated + 1, 8);
    reseal(bytes);
    CHECK(sxr1_decode(bytes, 64, &frame) == SXR1_WIRE_FIELDS);
    memcpy(bytes, fixture_normal, 64);
    put_le(bytes + 16, 0, 8);
    reseal(bytes);
    CHECK(sxr1_decode(bytes, 64, &frame) == SXR1_WIRE_FIELDS);
}

static void test_default_and_session_binding(void)
{
    sxr1_receiver rx;
    CHECK(!sxr1_rx_init(&rx, NULL));
    CHECK(!view(&rx).evidence_fresh);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_REJECTED);
    sxr1_rx_config cfg = config();
    cfg.watchdog_ns = 0;
    CHECK(!sxr1_rx_init(&rx, &cfg));
    cfg = config(); cfg.partial_timeout_ns = 0;
    CHECK(!sxr1_rx_init(&rx, &cfg));
    cfg = config(); cfg.session_bound = false;
    CHECK(sxr1_rx_init(&rx, &cfg));
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_REJECTED);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_SESSION);
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    CHECK(view(&rx).evidence_fresh && view(&rx).has_frame);
    CHECK(view(&rx).deny_reasons == SXR1_DENY_NO_MOTION_PROTOCOL);
    uint8_t bytes[64]; sequence(bytes, 2);
    put_le(bytes + 8, UINT32_C(0xabcdef01), 4); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 1)) == SXR1_RX_REJECTED);
    CHECK(!view(&rx).evidence_fresh && view(&rx).last_frame.sequence == 1);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_SESSION);
    sequence(bytes, 2);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 2)) == SXR1_RX_EVIDENCE);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_SESSION); /* fault remains latched */
}

static void test_sequence_replay_and_wrap(void)
{
    sxr1_receiver rx; uint8_t bytes[64];
    const uint32_t rejected[] = {1, 0, UINT32_C(0x80000001), UINT32_MAX};
    for (size_t i = 0; i < sizeof rejected / sizeof rejected[0]; ++i) {
        reset(&rx);
        CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
        sequence(bytes, rejected[i]);
        CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 100)) == SXR1_RX_REJECTED);
        CHECK(view(&rx).accepted_frames == 1 && view(&rx).last_frame.sequence == 1);
        CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_SEQUENCE));
        sequence(bytes, 2);
        CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 200)) == SXR1_RX_EVIDENCE);
    }
    reset(&rx); sequence(bytes, UINT32_MAX);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start)) == SXR1_RX_EVIDENCE);
    sequence(bytes, 0);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 1)) == SXR1_RX_EVIDENCE);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 2)) == SXR1_RX_REJECTED);
    sequence(bytes, 1);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 3)) == SXR1_RX_EVIDENCE);
    sequence(bytes, 2); bytes[20] ^= 0x40;
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 4)) == SXR1_RX_REJECTED);
    sequence(bytes, 2);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 5)) == SXR1_RX_EVIDENCE);
}

static void test_exact_expiry_and_watchdog(void)
{
    sxr1_receiver rx; reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, at(start + UINT64_C(119999999)));
    CHECK(view(&rx).evidence_fresh);
    sxr1_rx_poll(&rx, at(start + UINT64_C(120000000)));
    CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_EXPIRY));
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start + UINT64_C(119999999))) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, at(start + UINT64_C(120000000)));
    CHECK(!view(&rx).evidence_fresh); /* receive must not restart full valid_ms */
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start + UINT64_C(120000000))) == SXR1_RX_REJECTED);
    CHECK(view(&rx).accepted_frames == 0);
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){start + UINT64_C(120000000), generated, true});
    CHECK(!view(&rx).evidence_fresh); /* frozen sender clock cannot freeze lease */
    sxr1_rx_config cfg = config(); cfg.watchdog_ns = UINT64_C(50000000);
    CHECK(sxr1_rx_init(&rx, &cfg));
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, at(start + UINT64_C(49999999)));
    CHECK(view(&rx).evidence_fresh);
    sxr1_rx_poll(&rx, at(start + UINT64_C(50000000)));
    CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_WATCHDOG));
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start + UINT64_C(50000001))) == SXR1_RX_REJECTED);
    CHECK(!view(&rx).evidence_fresh); /* duplicate cannot revive watchdog */
}

static void test_clock_faults_and_overflow(void)
{
    sxr1_receiver rx; uint8_t bytes[64]; reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, (sxr1_time){start, generated, false}) == SXR1_RX_REJECTED);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, (sxr1_time){start + 1, generated - 1, true}) == SXR1_RX_REJECTED);
    CHECK(view(&rx).accepted_frames == 0);
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){start + 1, generated, false});
    CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_CLOCK));
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){start + 1, generated - 1, true});
    CHECK(!view(&rx).evidence_fresh);
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){start - 1, generated, true});
    sequence(bytes, 2);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 1)) == SXR1_RX_REJECTED);
    CHECK(!view(&rx).evidence_fresh); /* local rollback needs reinitialization */
    reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    sequence(bytes, 2); put_le(bytes + 24, generated - 1, 8); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 1)) == SXR1_RX_REJECTED);
    reset(&rx); sequence(bytes, 1); put_le(bytes + 32, 1, 2); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, (sxr1_time){UINT64_MAX - UINT64_C(1000000), generated, true}) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){UINT64_MAX - 1, generated, true});
    CHECK(view(&rx).evidence_fresh);
    sxr1_rx_poll(&rx, (sxr1_time){UINT64_MAX, generated, true});
    CHECK(!view(&rx).evidence_fresh);
    reset(&rx); sequence(bytes, 1);
    put_le(bytes + 24, UINT64_MAX - UINT64_C(1000000), 8);
    put_le(bytes + 32, 2, 2); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, (sxr1_time){start, UINT64_MAX, true}) == SXR1_RX_EVIDENCE);
    sxr1_rx_poll(&rx, (sxr1_time){start + UINT64_C(1000000), UINT64_MAX, true});
    CHECK(!view(&rx).evidence_fresh); /* no overflowing generated+TTL addition */
}

static void test_new_sequences_cannot_renew_frozen_generation(void)
{
    sxr1_receiver rx; uint8_t bytes[64]; reset(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    const uint64_t offsets[] = {UINT64_C(40000000), UINT64_C(80000000), UINT64_C(119999999)};
    for (size_t i = 0; i < 3; ++i) {
        sequence(bytes, (uint32_t)i + 2);
        /* Even an increased lifetime cannot extend the captured generation. */
        put_le(bytes + 32, 240, 2); reseal(bytes);
        CHECK(sxr1_rx_frame(&rx, bytes, 64,
              (sxr1_time){start + offsets[i], generated, true}) == SXR1_RX_EVIDENCE);
    }
    sxr1_rx_poll(&rx, (sxr1_time){start + UINT64_C(120000000), generated, true});
    CHECK(!view(&rx).evidence_fresh);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_EXPIRY);
    sequence(bytes, 5);
    CHECK(sxr1_rx_frame(&rx, bytes, 64,
          (sxr1_time){start + UINT64_C(120000001), generated, true}) == SXR1_RX_REJECTED);
    CHECK(view(&rx).accepted_frames == 4 && view(&rx).last_frame.sequence == 4);
    /* A genuinely later generation is new evidence; the old deny stays latched. */
    put_le(bytes + 24, generated + UINT64_C(120000001), 8); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + UINT64_C(120000001))) == SXR1_RX_EVIDENCE);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_EXPIRY);
}

static void test_stop_and_deny_frames(void)
{
    sxr1_receiver rx; uint8_t bytes[64];
    const uint8_t *missing[] = {fixture_exact_expiry, fixture_both_missing};
    for (size_t i = 0; i < 2; ++i) {
        reset(&rx);
        CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
        sxr1_time now = at(start + (i == 0 ? UINT64_C(120000000) : UINT64_C(180000000)));
        CHECK(sxr1_rx_frame(&rx, missing[i], 64, now) == SXR1_RX_DENIED);
        CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_RISK));
        CHECK(view(&rx).last_frame.sequence == i + 2);
        CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, now) == SXR1_RX_REJECTED);
    }
    const struct { size_t offset; uint8_t value; } deny[] = {
        {40, 0}, {41, 2}, {42, 3}, {43, 1}, {6, 0x10}, {6, 3}, {7, 1}, {7, 2},
        {7, 3}, {7, 4}, {7, 5}, {7, 6}
    };
    for (size_t i = 0; i < sizeof deny / sizeof deny[0]; ++i) {
        reset(&rx); sequence(bytes, 1); bytes[deny[i].offset] = deny[i].value; reseal(bytes);
        CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start)) == SXR1_RX_DENIED);
        CHECK(view(&rx).deny_reasons & SXR1_DENY_RISK);
        sequence(bytes, 2);
        CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start + 1)) == SXR1_RX_EVIDENCE);
        CHECK(view(&rx).deny_reasons & SXR1_DENY_RISK);
    }
    reset(&rx); sequence(bytes, 1); bytes[43] = 4; put_le(bytes + 44, 0, 2); reseal(bytes);
    CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start)) == SXR1_RX_DENIED);
    for (unsigned i = 0; i < 2; ++i) {
        reset(&rx); sequence(bytes, 1); put_le(bytes + 32, i == 0 ? 0 : UINT16_MAX, 2); reseal(bytes);
        CHECK(sxr1_rx_frame(&rx, bytes, 64, at(start)) == SXR1_RX_REJECTED);
        CHECK(!view(&rx).evidence_fresh);
    }
    reset(&rx); sxr1_rx_local_stop(&rx);
    CHECK(sxr1_rx_frame(&rx, fixture_normal, 64, at(start)) == SXR1_RX_EVIDENCE);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_LOCAL_STOP);
}

static void test_stream_fragmentation_and_budget(void)
{
    sxr1_receiver rx;
    for (size_t split = 0; split <= 64; ++split) {
        reset(&rx);
        CHECK(sxr1_rx_feed(&rx, fixture_normal, split, at(start)) == split);
        CHECK(sxr1_rx_feed(&rx, fixture_normal + split, 64 - split, at(start)) == 64 - split);
        CHECK(view(&rx).accepted_frames == 1 && view(&rx).evidence_fresh);
    }
    reset(&rx);
    for (size_t i = 0; i < 64; ++i) {
        CHECK(sxr1_rx_feed(&rx, fixture_normal + i, 1, at(start)) == 1);
    }
    CHECK(view(&rx).accepted_frames == 1);
    uint8_t stream[320];
    for (size_t i = 0; i < 5; ++i) { sequence(stream + 64 * i, (uint32_t)i + 1); }
    reset(&rx);
    CHECK(sxr1_rx_feed(&rx, stream, sizeof stream, at(start)) == 256);
    CHECK(view(&rx).last_frame.sequence == 4 && view(&rx).accepted_frames == 4);
    CHECK(sxr1_rx_feed(&rx, stream + 256, 64, at(start)) == 64);
    CHECK(view(&rx).last_frame.sequence == 5 && view(&rx).accepted_frames == 5);
    reset(&rx);
    CHECK(sxr1_rx_feed(&rx, stream, SIZE_MAX, at(start)) == 256);
    CHECK(view(&rx).accepted_frames == 4); /* capped before reading caller data */
}

static void test_stream_resync_and_partial_deadline(void)
{
    sxr1_receiver rx; uint8_t stream[192];
    memset(stream, 'S', sizeof stream);
    memcpy(stream + 8, fixture_normal, 64); stream[28] ^= 1;
    memcpy(stream + 72, fixture_normal, 64);
    reset(&rx);
    CHECK(sxr1_rx_feed(&rx, stream, 136, at(start)) == 136);
    CHECK(view(&rx).accepted_frames == 1 && view(&rx).evidence_fresh);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_WIRE);
    reset(&rx);
    memcpy(stream, fixture_normal, 63); memcpy(stream + 63, fixture_normal, 64);
    CHECK(sxr1_rx_feed(&rx, stream, 127, at(start)) == 127);
    CHECK(view(&rx).accepted_frames == 1);
    reset(&rx);
    CHECK(sxr1_rx_feed(&rx, fixture_normal, 20, at(start)) == 20);
    CHECK(sxr1_rx_feed(&rx, fixture_normal + 20, 20, at(start + UINT64_C(9999999))) == 20);
    sxr1_rx_poll(&rx, at(start + UINT64_C(10000000)));
    CHECK(view(&rx).deny_reasons & SXR1_DENY_PARTIAL);
    CHECK(sxr1_rx_feed(&rx, fixture_normal + 40, 24, at(start + UINT64_C(10000000))) == 24);
    CHECK(view(&rx).accepted_frames == 0);
    CHECK(sxr1_rx_feed(&rx, fixture_normal, 64, at(start + UINT64_C(10000001))) == 64);
    CHECK(view(&rx).accepted_frames == 1);
    reset(&rx);
    CHECK(sxr1_rx_feed(&rx, fixture_normal, 64, at(start)) == 64);
    CHECK(sxr1_rx_feed(&rx, NULL, 0, at(start + UINT64_C(120000000))) == 0);
    CHECK(!view(&rx).evidence_fresh); /* no traffic still runs poll */
}

static void test_transport_faults_and_arguments(void)
{
    sxr1_receiver rx; uint8_t bytes[64]; reset(&rx);
    CHECK(sxr1_rx_feed(&rx, fixture_normal, 64, at(start)) == 64);
    CHECK(sxr1_rx_feed(&rx, fixture_normal, 15, at(start + 1)) == 15);
    sxr1_rx_transport_fault(&rx);
    CHECK(!view(&rx).evidence_fresh && (view(&rx).deny_reasons & SXR1_DENY_TRANSPORT));
    sequence(bytes, 2);
    CHECK(sxr1_rx_feed(&rx, bytes, 64, at(start + 2)) == 64);
    CHECK(view(&rx).accepted_frames == 2);
    CHECK(view(&rx).deny_reasons & SXR1_DENY_TRANSPORT);
    CHECK(sxr1_rx_feed(&rx, NULL, 1, at(start + 3)) == 0);
    CHECK(!view(&rx).evidence_fresh);
    CHECK(!sxr1_rx_init(NULL, NULL));
    CHECK(sxr1_rx_frame(NULL, NULL, 0, at(start)) == SXR1_RX_REJECTED);
    CHECK(sxr1_rx_feed(NULL, NULL, 0, at(start)) == 0);
    sxr1_rx_poll(NULL, at(start)); sxr1_rx_transport_fault(NULL); sxr1_rx_local_stop(NULL);
    CHECK(!view(NULL).evidence_fresh);
}

static void test_deterministic_stream_stress(void)
{
    struct { uint64_t before; sxr1_receiver rx; uint64_t after; } guarded;
    guarded.before = UINT64_C(0x1122334455667788);
    guarded.after = UINT64_C(0x8877665544332211);
    reset(&guarded.rx);
    uint32_t random = UINT32_C(0x12345678);
    uint8_t byte, bytes[64];
    for (uint32_t i = 0; i < 20000; ++i) {
        random = random * UINT32_C(1664525) + UINT32_C(1013904223);
        byte = (uint8_t)(random >> 24);
        CHECK(sxr1_rx_feed(&guarded.rx, &byte, 1, at(start)) == 1);
        CHECK(guarded.before == UINT64_C(0x1122334455667788));
        CHECK(guarded.after == UINT64_C(0x8877665544332211));
    }
    sxr1_rx_transport_fault(&guarded.rx);
    for (uint32_t seq = 1; seq <= 200; ++seq) {
        sequence(bytes, seq);
        CHECK(sxr1_rx_feed(&guarded.rx, bytes, 64, at(start)) == 64);
        CHECK(view(&guarded.rx).last_frame.sequence == seq);
    }
    CHECK(view(&guarded.rx).accepted_frames == 200);
    CHECK(guarded.before == UINT64_C(0x1122334455667788));
    CHECK(guarded.after == UINT64_C(0x8877665544332211));
}

#define RUN(test) do { test(); puts("PASS " #test); } while (0)
int main(void)
{
    RUN(test_wire_and_original_fixtures);
    RUN(test_wire_rejects_and_reserved_bytes);
    RUN(test_default_and_session_binding);
    RUN(test_sequence_replay_and_wrap);
    RUN(test_exact_expiry_and_watchdog);
    RUN(test_clock_faults_and_overflow);
    RUN(test_new_sequences_cannot_renew_frozen_generation);
    RUN(test_stop_and_deny_frames);
    RUN(test_stream_fragmentation_and_budget);
    RUN(test_stream_resync_and_partial_deadline);
    RUN(test_transport_faults_and_arguments);
    RUN(test_deterministic_stream_stress);
    printf("PASS 12 test groups, %u checks; motor outputs always disabled\n", checks);
    return EXIT_SUCCESS;
}
