# Interpretation consumer contract

Version `v0.10.5-phase-6-interpretation-consumer` adds a transport-neutral
consumer state machine in `core/InterpretationConsumer.h`. It is deliberately
separate from sockets and from the authoritative reconstructor: it validates
frames and exposes accepted values to a future client-owned state model, but
never mutates the engine.

## States and barriers

The consumer starts in `AwaitingSnapshot` by default. A complete authoritative
snapshot is accepted as `SnapshotHeader`, zero or more bounded instrument and
order records, and `SnapshotEnd`. Counts must match the header exactly,
instrument and order identifiers must be unique, and records must fit the
configured memory limits. Only a successful end marker enters `Live`.

An accepted snapshot establishes both the source identity and the last kinetic
sequence. The next live event must therefore have exactly
`last_kinetic_sequence + 1`; this is independent of the feed sequence. A
consumer can be configured to accept an initial live event without a snapshot,
but this is an explicit opt-out intended for controlled replay tests.

## Fault handling

Malformed protocol frames, source identity changes, forward sequence gaps,
unexpected frame types, non-authoritative snapshots, count mismatches, and
resource-limit violations enter sticky `ResyncRequired`. Events received in
that state are rejected until a new complete snapshot succeeds. A stale or
duplicate kinetic sequence is rejected and counted without mutating consumer
state; it does not silently advance the stream.

The result reports whether bytes were accepted, the exact frame length consumed,
the semantic error, and whether resynchronization is required. This makes the
same contract usable by a Unix-domain stream, TCP/TLS transport, UDP receiver,
or deterministic test harness. A transport must not discard bytes after a
rejected frame unless its own framing policy explicitly closes the connection.

## Transactional replay recovery

Version 0.10.18 adds a bounded replay transaction. The consumer validates the
entire response and all event frames before applying the first one. Recovery is
allowed only after an authoritative snapshot, unless the consumer explicitly
uses the snapshot-free test mode. The advertised base must equal the last
accepted kinetic sequence, every replay event must be contiguous and retain the
same source identity, and an empty batch cannot clear `ResyncRequired`.

During application the consumer enters `Replay`; success moves it back to
`Live` at the advertised final sequence. Validation, availability, or
application failure leaves a sticky snapshot-required barrier. Status exposes
completed and failed transactions plus the number of replay frames applied.

## Deliberate limits

The initial lot did not implement a socket listener, replay request,
acknowledgement, authentication, or control API. It established the validation
and recovery boundary that those transports call. Consumer state is bounded
except for the explicit
snapshot identifier vectors, which are reserved only up to configured snapshot
limits and are released when a new snapshot begins.
