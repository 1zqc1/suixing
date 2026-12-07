#include "sxr1_receiver.h"
#include <string.h>

static void increment(uint32_t *counter)
{
    if (*counter != UINT32_MAX) {
        ++*counter;
    }
}

static void invalidate(sxr1_receiver *rx, uint32_t reason)
{
    rx->latched_denials |= reason;
    rx->evidence_live = false;
    rx->last_result = SXR1_RX_REJECTED;
}

static sxr1_rx_result reject(sxr1_receiver *rx, uint32_t reason)
{
    invalidate(rx, reason);
    increment(&rx->rejected_frames);
    return SXR1_RX_REJECTED;
}

bool sxr1_rx_init(sxr1_receiver *rx, const sxr1_rx_config *config)
{
    if (!rx) {
        return false;
    }
    memset(rx, 0, sizeof *rx);
    if (!config || config->watchdog_ns == 0 || config->partial_timeout_ns == 0) {
        rx->latched_denials = SXR1_DENY_CONFIG;
        return false;
    }
    rx->config = *config;
    rx->configured = true;
    return true;
}

void sxr1_rx_poll(sxr1_receiver *rx, sxr1_time now)
{
    if (!rx) {
        return;
    }
    if (!rx->configured) {
        invalidate(rx, SXR1_DENY_CONFIG);
        return;
    }
    if (rx->time_seen && now.local_ns < rx->last_local_ns) {
        rx->clock_fault = true;
    }
    rx->time_seen = true;
    rx->last_local_ns = now.local_ns;
    if (now.clock_synced && rx->sender_time_seen && now.sender_ns < rx->last_sender_ns) {
        rx->clock_fault = true;
    }
    if (rx->clock_fault || !now.clock_synced) {
        invalidate(rx, SXR1_DENY_CLOCK);
        rx->used = 0;
        return;
    }
    rx->sender_time_seen = true;
    rx->last_sender_ns = now.sender_ns;

    /* Subtractions follow monotonicity checks; no deadline additions overflow. */
    if (rx->used != 0 && now.local_ns - rx->partial_started_ns >= rx->config.partial_timeout_ns) {
        invalidate(rx, SXR1_DENY_PARTIAL);
        rx->used = 0;
    }
    if (rx->has_frame) {
        uint64_t elapsed = now.local_ns - rx->received_local_ns;
        if (elapsed >= rx->config.watchdog_ns) {
            invalidate(rx, SXR1_DENY_WATCHDOG);
        }
        if (rx->evidence_live && (elapsed >= rx->remaining_ns ||
            now.sender_ns < rx->last_frame.generated_ns ||
            now.sender_ns - rx->last_frame.generated_ns >=
                (uint64_t)rx->last_frame.valid_ms * UINT64_C(1000000))) {
            invalidate(rx, SXR1_DENY_EXPIRY);
        }
    }
}

static bool clear_evidence(const sxr1_frame *frame)
{
    /* No selected travel direction or CPU3 MotionPermit exists in SXR1.
     * Use the conservative all-directions-clear policy for this receiver. */
    return frame->sample_ns != 0 && frame->left == 1 && frame->straight == 1 &&
           frame->right == 1 && frame->reason == 0 && (frame->flags & 1u) == 0 &&
           (frame->quality & 3u) != 0 && (frame->quality & 4u) != 0 &&
           !((frame->flags & 4u) != 0 && frame->speed_limit_centi == 0);
}

static sxr1_rx_result accept_frame(sxr1_receiver *rx, const sxr1_frame *frame,
                                   sxr1_time now)
{
    if (!rx->configured) {
        return reject(rx, SXR1_DENY_CONFIG);
    }
    if (!rx->config.session_bound || frame->session_id != rx->config.session_id) {
        return reject(rx, SXR1_DENY_SESSION);
    }
    if (rx->has_frame) {
        uint32_t delta = frame->sequence - rx->last_frame.sequence;
        if (delta == 0 || delta >= UINT32_C(0x80000000)) {
            return reject(rx, SXR1_DENY_SEQUENCE);
        }
    }
    if (rx->clock_fault || !now.clock_synced || now.sender_ns < frame->generated_ns ||
        (rx->has_frame && frame->generated_ns < rx->last_frame.generated_ns)) {
        return reject(rx, SXR1_DENY_CLOCK);
    }
    uint64_t remaining = 0;
    if (frame->sample_ns != 0) {
        uint64_t lifetime = (uint64_t)frame->valid_ms * UINT64_C(1000000);
        uint64_t age = now.sender_ns - frame->generated_ns;
        if (frame->valid_ms == 0 || frame->valid_ms == SXR1_NULL_U16 || age >= lifetime) {
            return reject(rx, SXR1_DENY_EXPIRY);
        }
        remaining = lifetime - age;
        if (rx->has_frame && frame->generated_ns == rx->last_frame.generated_ns) {
            /* Advancing sequence numbers do not make a frozen generation new
             * evidence. Rebase its already-captured local lease, never renew
             * it (even if a later packet increases valid_ms). */
            uint64_t elapsed = now.local_ns - rx->received_local_ns;
            if (elapsed >= rx->remaining_ns) {
                return reject(rx, SXR1_DENY_EXPIRY);
            }
            uint64_t previous_remaining = rx->remaining_ns - elapsed;
            if (remaining > previous_remaining) {
                remaining = previous_remaining;
            }
        }
    }
    rx->last_frame = *frame;
    rx->has_frame = true;
    rx->received_local_ns = now.local_ns;
    rx->remaining_ns = remaining;
    rx->evidence_live = frame->sample_ns != 0;
    increment(&rx->accepted_frames);
    if (!clear_evidence(frame)) {
        rx->latched_denials |= SXR1_DENY_RISK;
        rx->last_result = SXR1_RX_DENIED;
    } else {
        rx->last_result = SXR1_RX_EVIDENCE;
    }
    return rx->last_result;
}

sxr1_rx_result sxr1_rx_frame(sxr1_receiver *rx, const uint8_t *bytes,
                            size_t length, sxr1_time now)
{
    if (!rx) {
        return SXR1_RX_REJECTED;
    }
    sxr1_rx_poll(rx, now);
    sxr1_frame frame;
    if (sxr1_decode(bytes, length, &frame) != SXR1_WIRE_OK) {
        return reject(rx, SXR1_DENY_WIRE);
    }
    return accept_frame(rx, &frame, now);
}

static void discard_byte(sxr1_receiver *rx)
{
    --rx->used;
    memmove(rx->buffer, rx->buffer + 1, rx->used);
}

static void align_magic(sxr1_receiver *rx)
{
    while (rx->used != 0) {
        size_t prefix = rx->used < 4 ? rx->used : 4;
        if (memcmp(rx->buffer, "SXR1", prefix) == 0) {
            break;
        }
        invalidate(rx, SXR1_DENY_WIRE);
        discard_byte(rx);
    }
}

size_t sxr1_rx_feed(sxr1_receiver *rx, const uint8_t *bytes, size_t length, sxr1_time now)
{
    if (!rx) {
        return 0;
    }
    sxr1_rx_poll(rx, now);
    if (!bytes && length != 0) {
        sxr1_rx_transport_fault(rx);
        return 0;
    }
    if (!rx->configured || rx->clock_fault) {
        return 0;
    }
    size_t count = length < SXR1_FEED_BUDGET ? length : SXR1_FEED_BUDGET;
    for (size_t i = 0; i < count; ++i) {
        if (rx->used == 0) {
            rx->partial_started_ns = now.local_ns;
        }
        rx->buffer[rx->used++] = bytes[i];
        align_magic(rx);
        if (rx->used == SXR1_FRAME_SIZE) {
            sxr1_frame frame;
            if (sxr1_decode(rx->buffer, SXR1_FRAME_SIZE, &frame) == SXR1_WIRE_OK) {
                (void)accept_frame(rx, &frame, now);
                rx->used = 0; /* validated tail is never scanned as a new header */
            } else {
                (void)reject(rx, SXR1_DENY_WIRE);
                discard_byte(rx);
                align_magic(rx); /* at most 63 bytes; preserves overlapping magic */
            }
        }
    }
    return count;
}

void sxr1_rx_transport_fault(sxr1_receiver *rx)
{
    if (rx) {
        rx->used = 0;
        invalidate(rx, SXR1_DENY_TRANSPORT);
    }
}

void sxr1_rx_local_stop(sxr1_receiver *rx)
{
    if (rx) {
        invalidate(rx, SXR1_DENY_LOCAL_STOP);
    }
}

sxr1_view sxr1_rx_view(const sxr1_receiver *rx)
{
    sxr1_view result = {.deny_reasons = SXR1_DENY_NO_MOTION_PROTOCOL,
                        .motor_enabled = false, .stop_requested = true};
    if (!rx) {
        result.deny_reasons |= SXR1_DENY_CONFIG | SXR1_DENY_NO_EVIDENCE;
        return result;
    }
    result.last_frame = rx->last_frame;
    result.has_frame = rx->has_frame;
    result.evidence_fresh = rx->evidence_live;
    result.accepted_frames = rx->accepted_frames;
    result.rejected_frames = rx->rejected_frames;
    result.deny_reasons |= rx->latched_denials;
    if (!rx->evidence_live) {
        result.deny_reasons |= SXR1_DENY_NO_EVIDENCE;
    }
    if (!rx->configured) {
        result.deny_reasons |= SXR1_DENY_CONFIG;
    }
    if (!rx->config.session_bound) {
        result.deny_reasons |= SXR1_DENY_SESSION;
    }
    return result;
}
