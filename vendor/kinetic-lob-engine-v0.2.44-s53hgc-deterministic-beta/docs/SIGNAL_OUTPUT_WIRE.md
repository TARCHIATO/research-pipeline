# Signal Output Wire Protocol

## Scope

Wire version 1 serializes one validated local `PublishedSignalRecord` into one
fixed 104-byte frame. The frame is portable across endianness and native ABI.
It is intended for a downstream transport adapter after the local SPSC output
consumer. It is not a memory image, shared-memory layout or authorization
boundary.

Encoding and decoding are allocation-free, bounded and transactional. The
producer hot path does not call this codec. A transport adapter receives an
already accepted native record, encodes it into adapter-owned storage and then
performs transport-specific publication.

## Integer and floating-point representation

All integers are unsigned little-endian values of the declared width. All
floating-point values are IEEE-754 binary32 bit patterns carried as little-
endian `uint32` values. No native padding, alignment, enum representation or
host byte order enters the frame.

Wire version 1 requires:

- binary32 support for the four signal values;
- local published-signal schema 2;
- frame flags and every reserved field equal to zero;
- exactly 104 bytes, with neither truncation nor trailing bytes.

## Header layout

The header occupies bytes 0 through 23.

| Offset | Width | Field | Version 1 value |
| ---: | ---: | --- | --- |
| 0 | 4 | magic | `0x4B534F57` |
| 4 | 2 | wire version | `1` |
| 6 | 2 | header bytes | `24` |
| 8 | 2 | payload bytes | `80` |
| 10 | 2 | native schema | `2` |
| 12 | 4 | frame flags | `0` |
| 16 | 4 | payload checksum | FNV-1a 32-bit |
| 20 | 4 | reserved | `0` |

The checksum covers the exact 80 payload bytes and no header bytes. Header
fields are independently validated before payload interpretation. The checksum
detects accidental corruption only; it is not cryptographic authentication.

## Payload layout

Payload offsets below are relative to byte 24 of the frame.

| Offset | Width | Field |
| ---: | ---: | --- |
| 0 | 1 | valid |
| 1 | 1 | pressure regime |
| 2 | 2 | reserved, zero |
| 4 | 4 | semantic flags |
| 8 | 8 | publication sequence |
| 16 | 8 | kinetic sequence |
| 24 | 8 | signal-plan generation |
| 32 | 8 | pressure-plan generation |
| 40 | 8 | OFI-plan generation |
| 48 | 8 | evaluation timestamp, ns |
| 56 | 8 | output epoch |
| 64 | 4 | score, binary32 bits |
| 68 | 4 | confidence, binary32 bits |
| 72 | 4 | pressure, binary32 bits |
| 76 | 4 | raw pressure, binary32 bits |

The local magic, local semantic checksum and local reserved bytes are not
transported. A successful decoder reconstructs the local record, zeros native
reserved storage, recomputes its semantic checksum and calls the canonical
native verifier before committing the caller's output.

## Transactional behavior

Encoding first validates the complete native record and writes a staged frame.
The caller's output frame changes only on success. Decoding validates exact
length, header identity, reserved fields and checksum before constructing a
staged record. The caller's native output changes only after canonical record
verification succeeds.

Every malformed class has an explicit terminal status: short buffer, size
mismatch, magic, wire version, header size, payload size, native schema, frame
flags, reserved bytes, checksum or reconstructed-record rejection. There is no
best-effort decode and no implicit version downgrade.

## Ordering and recovery

The frame preserves publication sequence, kinetic sequence and output epoch.
The transport must preserve frame boundaries but need not be trusted for
ordering: the downstream `SignalEpochGate` still enforces exact publication
continuity, kinetic monotonicity and acknowledged epoch transitions after
decoding.

Wire framing does not define reconnect, replay, batching, transport queue
capacity, credentials or remote control. Those belong to a separate transport
runtime contract. A receiver must fail closed on an undecodable frame and must
not advance its sequence or epoch state.

## Bounded local wire adapter

`SignalWireAdapter<N>` is the in-process boundary between the validated native
consumer and a transport worker. Its producer owner performs, in order:

1. flush a previously encoded frame if one is pending;
2. poll the integrated native output consumer;
3. encode an accepted native record into a staged version-1 frame;
4. push that frame to a bounded SPSC wire queue.

If step 4 observes a full queue, the adapter retains exactly that frame and
returns `SinkBackpressure`. Every later poll retries the retained frame before
touching the native input queue. It therefore neither drops nor reorders an
accepted record, and input occupancy cannot make pending output disappear.

The wire consumer owns `tryPopWire`. Producer and consumer counters occupy
separate cache-line-aligned regions and are readable only by their owner or
while quiescent. Adapter recovery requires all three roles—native producer,
adapter producer and wire consumer—to be stopped. Recovery discards queued and
pending wire frames, seeds the native epoch gate and retains lifetime counters.

Epoch transitions remain explicit. `ResetRequired` produces no frame. After the
caller resets dependent state, exact acknowledgement returns the retained
native transition record; the adapter encodes and forwards it under the same
backpressure rule before any later input record can be consumed.

## Latency baseline

The phase 51-C benchmark separates direct encoding, direct decoding, integrated
native-consumer-to-wire forwarding, wire pop, pending-frame backpressure retry
and concurrent encode/transfer/decode. Queue preparation and drainage are kept
outside the corresponding single-thread timed regions.

Across seven exploratory unpinned arm64 runs, warmed medians were:

- 204-212 ns for native-record encoding;
- 303 ns for frame decoding and canonical native verification;
- 510-511 ns for integrated native poll, epoch gate, encoding and wire enqueue;
- 3 ns for an uncontended wire-frame pop;
- 10 ns for retry while the wire queue remains full;
- 686-724 ns per record for concurrent transfer and decode over 100,000 records.

The p99 values were scheduling-sensitive, especially for encode and integrated
forwarding. These measurements are diagnostic and do not qualify a deployment.
Production evidence still requires isolated CPUs, explicit producer/consumer
affinity, fixed power policy, target compiler flags and accepted p50/p99/p999
budgets.

## Change control

Any field addition, offset change, checksum change or semantic reinterpretation
requires a new wire version. Version 1 bytes are never redefined. A future
decoder may dispatch explicit versions, but it must continue rejecting unknown
versions rather than guessing layout compatibility.
