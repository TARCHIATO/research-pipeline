# Interpretation export gate

## Scope

Version `v0.10.3-phase-6-pre-ipc-hardening` extends the optional,
in-process producer boundary for an external interpreter such as Kinetic LOB.
The reconstructor remains the sole owner of live order and book structures.
The export gate owns neither `Order`, `OrderMap`, nor `PriceBook` objects and
returns only copied value records.

The feature is disabled by default. With the gate disabled, the existing
`BookEvent`, `PublicationChannel`, persistence paths, and transition behavior
are unchanged. No export ring is allocated and no export event is built.

## Ordering and ownership

The owner thread performs the following sequence for each normalized message:

1. decode and validate one complete ITCH message;
2. capture a value-only view of a referenced resting order when required;
3. apply the authoritative transition, including the existing durable commit
   boundary when configured;
4. publish one `InterpretationEvent` to the dedicated SPSC ring.

An event is therefore visible to the interpretation consumer only after the
transition is accepted. If the portable committer is configured, it is visible
after that event has been durably committed. The interpretation ring is never
shared with the existing publisher consumer.

`InterpretationExportGate::try_consume` copies a record to the consumer. The
consumer must be the only reader and must not call engine APIs from its thread.
The producer is the pipeline owner thread. The ring uses monotonic indices,
64-byte-separated atomics, a fixed power-of-two capacity, and a startup-only
allocation.

## Event schema

Schema version `2` is a trivially-copyable value record. Identifiers and
timestamps retain their source domains, prices are signed integer ticks, and
optional fields are represented by zero plus an explicit flag. `event_type`
uses the stable `lob::domain::EventKind` value. `validity` uses
`lob::domain::StateValidity`.

Every normalized record also carries the complete copied `NormalizedEvent`,
the transition status, `validity_before`, `validity_after`, and
`commit_succeeded`. `kinetic_sequence` is a monotonic sequence owned by this
export stream; it is independent from the legacy publication sequence.
`journal_sequence` is present only when a durable normalized-event committer
assigned one. This makes an event usable by Kinetic without reconstructing
state from `BookEvent`.

The convenience API is named `publish_applied`, not `publish_accepted`: it
reports an engine-applied event but always sets `commit_succeeded = 0` because
it has no durable committer evidence. Callers that have a real durable commit
must use `publish_transition` and pass that result explicitly.

The flags identify instrument, venue instrument, order, match/replacement
identifier, price, quantity, quantity delta, capture/receive timestamps, and
recovered delivery. For execute, cancel, delete, and replace events, the
pipeline supplies the pre-transition order as a copied `OrderView`. This
preserves the resting instrument, side, price, and residual quantity where the
normalized ITCH payload does not carry them. No pointer escapes the engine.

`quantity` means the event quantity. For a delete it is the residual quantity
removed from the book. `quantity_delta` is positive for an add, negative for a
book reduction, and is absent when the value cannot be represented by the
signed field. Tape-only events carry quantity but no book delta.

## Snapshot contract

`IngestionPipeline::export_interpretation_snapshot` is an owner-thread-only
operation. It first verifies engine validity, deep consistency, digestability,
directory cardinality, and the presence of the last accepted source cursor.
It then calls an `InterpretationSnapshotWriter` with a header, instruments in
dense instrument order, and active orders in price/FIFO traversal order.

The header binds feed, channel, session, trading day, exact last feed sequence,
validity, state digest, instrument count, and active-order count. The writer
may allocate and serialize in its own context. A failed callback calls
`abort()` and the operation never reports a partial snapshot as successful.

The first implementation intentionally exposes no concurrent snapshot reader.
The caller must establish a control-plane barrier or invoke the operation on
the engine owner loop. This is the required safety boundary until a future
double-buffered snapshot service is added.

## Overflow and resynchronization

The export path never waits. If the ring is full, it increments the overflow
counter, sets sticky `compromised`, sets `resync_required`, and stops exporting
further events. When control publication is enabled, the reserved emergency
record is `ExportOverflow` with the explicit `ResyncRequired` flag; the
overflow is therefore an unconditional resynchronization boundary. The
authoritative book continues independently. A consumer
must discard or otherwise account for the incomplete suffix, request a
resynchronization, obtain a coherent snapshot, drain the old ring, and only
then ask the owner to call `reset_after_snapshot` with the exact snapshot
header. The reset validates both the feed sequence and the complete source
identity (feed, channel, session, and trading day).

Source gaps, session replacement, and quarantined engine state are propagated
through both gate status and control records (`GapDetected`, `GapRecovered`,
`SessionReplacement`, `Quarantined`, and `SnapshotReady`). Decode failures are
quality records carrying the source context, error code, and resulting
validity. A synchronously recovered source gap can clear its
temporary resync indication when no sticky compromise remains. Overflow,
replacement, and quarantine remain fail-closed until an explicit snapshot
boundary reset.

## Configuration

```ini
[interpretation_export]
enabled = false
transport = spsc
mode = in_process_spsc
overflow_policy = mark_invalid
capacity = 65536
schema_version = 2
publish_events = false
publish_quality_records = false
publish_control_records = false
publish_snapshots = false
fail_closed_on_overflow = true
```

MoldUDP source identity is configured independently of the transport session:

```ini
[moldudp]
feed_id = 1
channel_id = 1
trading_day = 0
```

These values are part of every normalized, quality, control, and snapshot
record. Multiple pipeline instances can therefore represent independent
feed/channel/day identities without changing the export schema.

Only `spsc`/`in_process_spsc`, schema version `2`, power-of-two capacity, and
`fail_closed_on_overflow = true` are accepted. The runtime constructs the gate
only when `enabled = true`; it creates no export thread. A runtime deployment
that enables event publication must provide and drain the dedicated consumer
through its integration layer.

## Metrics

The optional metrics sink exposes:

- `lob_interpretation_events_exported_total`;
- `lob_interpretation_export_overflows_total`;
- `lob_interpretation_resync_requests_total`;
- `lob_interpretation_export_compromised`;
- `lob_interpretation_resync_required`.
- `lob_interpretation_last_export_feed_sequence`;
- `lob_interpretation_last_export_commit_sequence`;
- `lob_interpretation_snapshot_feed_sequence`;
- `lob_interpretation_ring_occupancy`;
- `lob_interpretation_producer_consumer_latency_ns`.

These are sampled at the existing packet metrics boundary and do not add a
per-event metrics atomic to the default disabled path.

## Performance qualification

The complete `NormalizedEvent` is copied by value and the producer records a
monotonic timestamp for each published record. The repository includes a
release microbenchmark for the in-process contract:

```sh
cmake --build build --target interpretation_export_benchmark -j2
./build/interpretation_export_benchmark 5000000
```

It reports event size and producer/consumer round-trip nanoseconds. Release
results must be collected on the target deployment hardware with the engine
and consumer pinned to their planned cores, after L3-cache and sustained
throughput runs. Those measurements are a release gate; they are not inferred
from unit-test timings.

## Deliberate limits

This lot does not add a network transport, TLS, authentication, or remote
control endpoint. The in-process record contains the complete normalized value
so a Kinetic adapter can consume it directly; an inter-process implementation
must add an explicit versioned binary framing and must not expose this C++
layout. The existing portable journal and complete snapshot formats are not
changed or dual-written by this feature.

## Versioned wire framing

Version `v0.10.4-phase-6-interpretation-wire-codec` adds the first transport-
neutral IPC boundary in `core/InterpretationProtocol.h`. Each frame starts
with the eight-byte magic `LOBIPC1`, protocol version `1`, a frame type, zero
reserved header flags, and a little-endian total frame length. The complete
header is 16 bytes and the maximum frame is 1 MiB. A stream can concatenate
event, snapshot-header, snapshot-instrument, snapshot-order, and snapshot-end
frames; `decode_one` returns the exact consumed length for the next frame.

The codec serializes fields explicitly and never sends `InterpretationEvent`,
`InterpretationInstrument`, or `InterpretationOrder` with `sizeof()` or raw
object bytes. Normalized events are length-delimited and use the canonical
21-kind journal event codec, including complete source context. Snapshot
headers carry source identity, cut-over sequence, digest schema, state digest,
and record counts. Reserved bits, unknown versions/types, invalid enum values,
oversized lengths, contradictory normalized-event flags, and every truncated
prefix are rejected before a payload is exposed.

This is a codec boundary only. It does not open a socket, create a consumer
thread, authenticate a peer, or define replay acknowledgements. Those are
separate Phase 6 contracts.
