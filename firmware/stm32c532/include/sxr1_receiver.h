#ifndef SUIXING_STM32_SXR1_RECEIVER_H
#define SUIXING_STM32_SXR1_RECEIVER_H

#include "sxr1.h"
#include <stdbool.h>

/* Scheduling bound, not a transport MTU. Call again with the unconsumed tail. */
#define SXR1_FEED_BUDGET 256u

#define SXR1_DENY_NO_MOTION_PROTOCOL (UINT32_C(1) << 0)
#define SXR1_DENY_CONFIG             (UINT32_C(1) << 1)
#define SXR1_DENY_NO_EVIDENCE        (UINT32_C(1) << 2)
#define SXR1_DENY_WIRE               (UINT32_C(1) << 3)
#define SXR1_DENY_SESSION            (UINT32_C(1) << 4)
#define SXR1_DENY_SEQUENCE           (UINT32_C(1) << 5)
#define SXR1_DENY_CLOCK              (UINT32_C(1) << 6)
#define SXR1_DENY_EXPIRY             (UINT32_C(1) << 7)
#define SXR1_DENY_WATCHDOG           (UINT32_C(1) << 8)
#define SXR1_DENY_RISK               (UINT32_C(1) << 9)
#define SXR1_DENY_PARTIAL            (UINT32_C(1) << 10)
#define SXR1_DENY_TRANSPORT          (UINT32_C(1) << 11)
#define SXR1_DENY_LOCAL_STOP         (UINT32_C(1) << 12)

typedef enum { SXR1_RX_REJECTED, SXR1_RX_EVIDENCE, SXR1_RX_DENIED } sxr1_rx_result;

typedef struct {
    uint64_t local_ns; /* extended monotonic time, never a raw wrapping HAL tick */
    uint64_t sender_ns; /* current ROS-domain time, using a verified mapping */
    bool clock_synced;
} sxr1_time;

typedef struct {
    uint64_t watchdog_ns, partial_timeout_ns; /* nonzero; no hardware defaults */
    uint32_t session_id; /* trusted expected sender session, not first seen */
    bool session_bound;
} sxr1_rx_config;

/* Caller-owned static storage; one serialized owner, no ISR/task races.
 * Treat members as private. Reinitialization discards anti-replay history. */
typedef struct {
    sxr1_rx_config config;
    sxr1_frame last_frame;
    uint64_t last_local_ns, last_sender_ns, received_local_ns, remaining_ns;
    uint64_t partial_started_ns;
    uint32_t latched_denials, accepted_frames, rejected_frames;
    size_t used;
    uint8_t buffer[SXR1_FRAME_SIZE];
    bool configured, time_seen, sender_time_seen, clock_fault;
    bool has_frame, evidence_live;
    sxr1_rx_result last_result;
} sxr1_receiver;

typedef struct {
    sxr1_frame last_frame; /* diagnostic only; check has_frame/evidence_fresh */
    uint32_t deny_reasons, accepted_frames, rejected_frames;
    bool has_frame, evidence_fresh;
    bool motor_enabled; /* always false; there is no enabling API */
    bool stop_requested; /* logical request only, always true */
} sxr1_view;

bool sxr1_rx_init(sxr1_receiver *rx, const sxr1_rx_config *config);
/* Poll independently of incoming bytes, at an integration-verified cadence. */
void sxr1_rx_poll(sxr1_receiver *rx, sxr1_time now);
sxr1_rx_result sxr1_rx_frame(sxr1_receiver *rx, const uint8_t *bytes,
                            size_t length, sxr1_time now);
/* At most 256 bytes are consumed per call; completion time applies to every
 * frame completed in this call. No queue, allocation, or output callback. */
size_t sxr1_rx_feed(sxr1_receiver *rx, const uint8_t *bytes, size_t length,
                    sxr1_time now);
void sxr1_rx_transport_fault(sxr1_receiver *rx);
void sxr1_rx_local_stop(sxr1_receiver *rx); /* latched, no remote clear */
sxr1_view sxr1_rx_view(const sxr1_receiver *rx);

#endif
