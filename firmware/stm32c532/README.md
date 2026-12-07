# STM32C532 SXR1 receive core

This directory implements the **receive-only** STM32 side of a CPU3-forwarded SXR1 v1 stream. It contains portable C11, original fixtures and an offline harness. It contains no peripheral setup, pins, HAL calls, motor commands, startup code or flashable firmware image.

**Every output snapshot reports `motor_enabled=false` and `stop_requested=true`.** There is no enable API or build-time switch to enable motors. `stop_requested` is a logical request; it does not assert that a driver is electrically disabled, braking is engaged or a wheel has stopped. Those require board implementation and measurements.

The handoff defines SXR1 as a **Linux → CPU3 risk summary**, not a CPU3 → STM32 MotionPermit. This core can inspect its unchanged bytes if CPU3 forwards them. All motion authorization and powered integration remain blocked by the missing contracts below.

## Source and files

| File | Purpose |
|---|---|
| `include/sxr1.h`, `src/sxr1.c` | Fixed 64-byte wire decoder; no packed-struct or unaligned reads |
| `include/sxr1_receiver.h`, `src/sxr1_receiver.c` | Stream assembly, admission, clocks, expiry and latched deny state |
| `tests/test_sxr1.c`, `verify.py` | Native execution of the actual C core; independent Python CRC/fixture/provenance checks |
| `CMakeLists.txt` | Static-library target `suixing_sxr1`, usable with `add_subdirectory` |
| [reference/SOURCE.json](reference/SOURCE.json) | Exact SHA-256 hashes and provenance of 14 preserved source files |
| [wire definition](reference/docs/RISKSUMMARY-WIRE.md), [CPU3 handoff](reference/CPU3-HANDOFF.md), [C reference](reference/cpu3/risk_rx.c) | Original handoff, unmodified |
| `reference/fixtures/{normal,exact_expiry,both_missing}/` | Original `input.json`, `expected.json`, `risk.hex` |

The source subset was copied from the existing local M2/M3 delivery at commit `db7678f0dfb477fcd8dac50f8ae2d77f69beca95` (`perception/m2-m3`). The task book's upstream revision `da81638770d6f08e9f6369df5737fcfbe3b44864` was unavailable in the local object stores; byte identity to that revision is **not established**. The subset makes verification independent of that other checkout, ROS, network access and ignored `.bin` files. `risk.hex` reconstructs the original 64-byte fixture, checked against each original `risk.bin` SHA-256 in the manifest. Git attributes preserve the imported bytes and their hashes across platforms.

## Validation and receiver policy

Wire validation checks exact length, `SXR1`, version 1, risk message type 1, CRC-16/CCITT-FALSE over bytes **0–47** against little-endian bytes **48–49**, defined quality/flag bits, reason 0–6, risk values 0–3 and timestamp representation. Failed decoding clears the output. `generated_ns` must be nonzero, and a sample cannot be later than generation. A zero sample is valid only with three UNKNOWN risks, unknown validity and no observation/semantic quality bits, as in the C reference.

The receiver ignores reserved bytes **46–47** and **50–63** as required by the wire prose. Bytes 46–47 still participate in CRC; bytes 50–63 do not. Tail bytes never carry stop, authorization, pins or commands. Unknown quality/flag bits and reason values are rejected conservatively; this is stricter than the minimal upstream C decoder. Optional TTC and speed fields are decoded for diagnostics, without inventing missing cross-field semantics.

The following are explicit **receiver policies**, not a new wire version:

- The expected 32-bit session is bound explicitly by the caller. An unbound receiver or any other session is denied. A received packet cannot select or switch the session.
- Sequence progression uses unsigned modulo-2³² distance: `0 < new-old < 2³¹`. Duplicates, backwards packets and the ambiguous half-range jump are rejected. Wrap from `0xffffffff` to zero is accepted. Rejected frames never change the accepted frame, sequence baseline, receipt time or lifetime.
- The caller supplies current time in both an extended 64-bit local monotonic domain and a **verified mapping to the original sender's ROS clock**. No synchronization, clock offset or pin/tick frequency is assumed. Unsynchronized or future frames are denied. Local or mapped-clock rollback invalidates evidence and requires trusted local reinitialization. Regressing generation time within an admitted session is rejected.
- Observed evidence needs a known, nonzero lifetime. Admission requires `sender_now-generated < valid_ms*1,000,000`. The local lease starts with only the **remaining** lifetime at receipt. A newer sequence with the same generation timestamp cannot extend that captured local lease, even if its transmitted lifetime increases; an expired generation cannot be revived. Polling expires at equality in either time domain, independently of the configured local receive watchdog. Subtractions avoid overflowing timestamp-plus-lifetime additions.
- Valid no-observation frames advance the session/sequence baseline and record receipt, but provide no fresh evidence. This prevents an earlier CLEAR packet from undoing a newer UNKNOWN. They never extend an observation's lease. Both original `exact_expiry` and `both_missing` fixtures represent no observations, rather than a live frame with a zero lifetime. Exact receiver expiry is additionally tested with `normal` at 1,139,999,999 ns and 1,140,000,000 ns.
- Only all-directions CLEAR, reason zero, at least one observation source, aligned evidence, no unknown-region flag and no explicit zero speed limit yields `SXR1_RX_EVIDENCE`. All other admitted risk frames yield `SXR1_RX_DENIED`. There is no selected travel direction or permit to justify a less restrictive policy. A missing speed limit in the normal fixture remains unknown; it is never interpreted as a wheel command.
- Every wire/session/sequence/time/transport fault, expiry, watchdog, partial-frame timeout and local stop latches a deny reason. Noise also revokes current evidence conservatively. A subsequent fresh packet can update diagnostic evidence but **cannot clear any deny latch or enable motion**. Local stop has no release message. Reinitialization clears history and latches only for offline/trusted integration; it still cannot enable motors.

`evidence_fresh` describes timely risk data, including timely danger data. It is never a movement permission. Always retain the deny reasons alongside it. `last_frame` remains diagnostic after evidence is revoked; use `has_frame` and `evidence_fresh` before consuming it. Accepted/rejected counters saturate at `UINT32_MAX`; accepted includes admitted deny frames.

## Integration boundary

Initialize a caller-owned `sxr1_receiver` with `sxr1_rx_init` before any other call. Supply nonzero `watchdog_ns` and `partial_timeout_ns`; there are no board defaults. `session_bound=false` is allowed for observation of rejected traffic but never admits evidence. A failed initialization leaves an inert receiver.

Use **one** input mode per instance:

1. `sxr1_rx_frame` for an already-delimited datagram, with its exact length. Legacy 32-byte RPMsg echo traffic must stay on its own endpoint/dispatch branch.
2. `sxr1_rx_feed` for byte chunks. It consumes at most **256 bytes per call** and returns the exact count. Retain the rest and reschedule with a current timestamp. A zero count with nonempty input indicates an argument/configuration/latched-clock fault; do not spin. A return count says bytes were consumed, not that a frame was accepted; inspect `sxr1_rx_view` and its counters.

Assembly uses one 64-byte buffer, with no allocation or queue. Magic-prefix recovery handles noise, overlapping prefixes, bad CRCs, deleted bytes and back-to-back frames. A structurally valid frame consumes all 64 bytes, including ignored tail bytes. A failed candidate advances by one byte and searches at most the remaining 63 bytes. Each consumed byte can trigger at most one fixed-size decode and one bounded prefix search; a call consumes at most 256 bytes. Frame assembly has an absolute timeout from the first retained byte; dribbling fragments do not renew it. A recovered suffix retains the earlier assembly start, conservatively bounding recovery time. This is a processing bound, not a measured MCU execution-time guarantee.

Call `sxr1_rx_poll` periodically even with **no incoming bytes**. The view does not read a clock; a cached view becomes stale if its owner stops polling. Call `sxr1_rx_transport_fault` on UART framing errors, overrun, DMA/queue loss or link errors; it drops partial input and revokes evidence. Call `sxr1_rx_local_stop` for a local stop event. These functions contain no hardware behavior and are not an independent electrical emergency-stop path.

All entry points require one serialized owner. An ISR/DMA integration must copy or own its buffer, account for loss and use a bounded queue before calling the parser in its owning task. It must not call these functions concurrently with polling or stop processing. A raw wrapping 32-bit HAL tick is not `local_ns`; extension, units and synchronization need a board-reviewed adapter. Chunk timestamps describe completion at the parser; queued input must still be checked against sender time.

## Offline verification

From the repository root, with Python 3.10+ and native GCC/Clang available:

```powershell
python -B firmware/stm32c532/verify.py
```

Use `--cc C:/path/to/gcc.exe` to select a native compiler. `--sanitize` enables AddressSanitizer and UndefinedBehaviorSanitizer where the installed compiler supports them. No packages are downloaded. The runner verifies source hashes and the three fixtures with Python's `binascii.crc_hqx`, generates temporary fixture arrays, compiles the actual C sources with strict warnings, runs them, and removes only its own temporary build directory. Any mismatch, compile failure or failed C check exits nonzero. No device is opened.

Optional Cortex-M33 object compilation, using an installed ARM GCC:

```powershell
python -B firmware/stm32c532/verify.py --arm-cc C:/path/to/arm-none-eabi-gcc.exe
```

This compiles both portable objects with `-mcpu=cortex-m33 -mthumb -ffreestanding`; it does not link, flash or exercise the STM32C532. Board-specific startup, HAL2, linker settings and memory/stack budgets remain a separate build.

Tests cover all three original fixtures, known CRC values, every protected single-bit corruption, malformed lengths/header/enums, ignored reserved bytes, unaligned input, session/replay/half-range/wrap handling, exact expiry and watchdog boundaries, late arrival, frozen/unsynchronized/rollback clocks, near-`UINT64_MAX` arithmetic, zero/unknown lifetime, UNKNOWN/CAUTION/DANGER/zero-speed denial, latched local stop, all fragment splits, concatenation, feed limits, noise/truncation recovery, assembly timeout, transport loss and deterministic stream stress with buffer canaries. `CHECK` assertions remain active regardless of `NDEBUG`.

## Explicit blockers to powered integration

| ID | Missing contract/evidence | Required before proceeding |
|---|---|---|
| P1 | SXR1 is only the Linux → CPU3 risk message. No CPU3 → STM32 forwarding or MotionPermit wire schema is handed off. | Freeze the actual board-to-board protocol: framing/transport, message versions, CPU3 permit/deny/stop, wheel targets/units/direction, deadlines, acknowledgement and fault feedback. Until then this module only inspects unchanged forwarded risk bytes. |
| P2 | No measured Linux/CPU3/STM32 clock mapping, uncertainty, drift or queue-delay budget. | Specify and verify the clock adapter and freshness margin, loss-of-sync/frozen-clock detection, timer extension and maximum polling latency. Do not set `clock_synced=true` from receipt time alone. A fresh sequence is not proof that ROS time advances. |
| P3 | Session selection/restart/recovery handshake and persistent replay defense are unspecified; the wire ID is only 32 bits. | Define trusted session binding, collision handling, boot/session uniqueness, sequence ambiguity policy and local recovery. Reusing a session after receiver reset loses replay history. CRC provides corruption detection, not source authentication. |
| P4 | Heartbeat rate, accepted loss, local watchdog, partial-frame timeout and physical stop deadline are not frozen. | Measure bus/task latency and physical stopping, then supply reviewed timeout values and a scheduling budget. Test values are synthetic and must not become board defaults. |
| P5 | Cross-field guarantees for optional TTC, speed-valid/null combinations, directional permission, semantic flags/reasons and permitted single-source operation are incomplete. | Freeze their interpretation with CPU3. The core retains the fields for diagnostics and uses the conservative deny policy above; speed/TTC cannot drive outputs. |
| H1 | No agreed board revision, pin table, selected peripheral/electrical interface, HAL2 configuration, startup or linker project. | Review schematic and generated CubeMX2 project, UART/CAN electrical/framing/error behavior and buffer ownership; integrate the two sources into its actual build. No assignments are inferred here. |
| H2 | Driver disable polarity, brake/coast behavior, independent emergency stop, encoder direction, wheel feedback and fault/rearm behavior are unverified. | Implement and measure the local protection path and execution feedback. Software stop requests cannot be reported as driver confirmation or wheel stop. Reconnection/estop release must not restore motion automatically. |
| V1 | Only host execution and portable-object compilation have been verified. | Build/link the actual STM32C532 target, measure stack/RAM and worst-case timing, run output-isolated communication fault injection, then independently review the powered bench gates. |

Verification on 2026-11-30: the native harness passed **12 test groups / 63,215 checks** with MinGW GCC 15.2.0, the CMake static library built with strict warnings and GCC `-fanalyzer`, and both freestanding objects compiled with GNU Tools for STM32 15.3.1. The existing M1 verification and 10 assist-prototype tests also passed. Independent review's frozen-generation renewal finding was reproduced by a failing regression and fixed by retaining the captured local lease. Cube CLI bundle discovery failed before resolving the ecosystem directory; the compiler was found directly in the installed bundle. There is no board-build, electrical disable or physical-stop evidence from this change.
