# Reconstruction invariants

## Purpose

These invariants define correctness independently of implementation and
performance. Violating a critical invariant invalidates the affected state even
when the process can continue running.

Every implementation phase must map changed code to relevant invariants and add
tests demonstrating both accepted and rejected behavior.

## Transport and session invariants

1. A feed sequence is interpreted only within its exact feed, channel, and
   session identity.
2. The first accepted message establishes the expected sequence only under an
   explicit startup or recovery policy.
3. An in-order message advances the expected sequence exactly once.
4. A duplicate or stale message never mutates reconstructed state twice.
5. A forward sequence discontinuity enters `RECOVERING` before the first
   post-gap event can mutate authoritative state.
6. Recovery is successful only when every requested sequence is received,
   validated, ordered, and applied exactly once.
7. Partial, malformed, timed-out, or contradictory recovery is failure, not
   success with warnings.
8. An unrecoverable session enters `QUARANTINED` and cannot publish official
   state updates until a verified rebuild completes.
9. A gap in one session does not modify another session's sequence or validity.
10. A terminated session accepts no new normal downstream messages.
11. A new trading day or transport session creates a new sequence domain; it
    cannot inherit continuity implicitly from the previous domain.
12. A changed session identity on a bound channel is rejected before sequence
    tracking and remains blocked until a trusted rebuild owner explicitly
    authorizes the replacement.
13. Replacement authorization requires contiguous bounded rebuild input,
    authoritative and consistent shadow state, an exact final source position,
    and a deterministic digest carried into the owner-thread commit.
14. A trusted complete-feed source applies bounded I/O waits and every returned
    packet is rechecked against the rebuild deadline before decoding.
15. A production runtime cannot return to ready after replacement unless the
    adopted state can be checkpointed completely or operation is explicitly
    declared non-resumable.

## Protocol invariants

1. Wire fields are decoded according to the exact registered specification
   revision and byte order.
2. Message length is validated before any field is read.
3. Packed or unaligned wire memory is never accessed through assumptions that
   are undefined on a supported architecture.
4. A known message with an invalid length or value is malformed, not unknown.
5. Unknown message types may be preserved or skipped according to adapter policy,
   but still consume their valid transport sequence.
6. Venue-specific identifiers and values are range-checked before normalization.
7. Daily instrument lookup state is established from the applicable directory
   messages and never assumed stable across sessions or trading days.

## Instrument invariants

1. Every active order references exactly one known internal instrument.
2. A venue locate code resolves only within its feed/session/trading-day scope.
3. Two active internal instruments cannot represent the same scoped venue
   instrument identity.
4. Instrument metadata updates do not silently change the identity of active
   orders.
5. Trading and operational states mirror venue messages; downstream execution
   policy is not invented by the reconstructor.
6. Instrument validity cannot be stronger than the validity of its source
   session unless an adapter documents an independent recovery boundary.

## Order invariants

1. An active order ID is unique within the venue scope defined by its adapter.
2. Adding a duplicate active order ID cannot overwrite or orphan the original.
3. Every active order has a valid side, positive remaining quantity, valid price,
   valid instrument, and unique time-priority token.
4. An execution or cancellation never reduces remaining quantity below zero.
5. Full execution, full cancellation, and deletion remove the order from both
   identifier lookup and its price-level queue exactly once.
6. A reference to an unknown order is classified by policy and cannot fabricate
   state.
7. Replacement removes the original order and creates the new order atomically
   from the perspective of observers.
8. A replacement ID already active is a critical conflict and cannot overwrite
   existing state.
9. Recycled storage is not observable through any active lookup or queue.
10. Capacity exhaustion is explicit; it cannot trigger uncontrolled memory
    growth or silent event loss on the critical path.

## Price-book invariants

1. Bid levels are strictly ordered from highest to lowest price.
2. Ask levels are strictly ordered from lowest to highest price.
3. Exactly one level exists per side and price.
4. Every active order appears in exactly one queue at its stored side and price.
5. Every queued order appears in the active-order lookup.
6. Orders within a price level are FIFO by accepted venue priority.
7. Removing a non-head order does not change relative priority of remaining
   orders.
8. An empty price level is absent from the ladder.
9. BBO is a derived view of the first non-empty bid and ask levels.
10. Snapshot, journal replay, recovery, and normal ingestion produce equivalent
    book ordering for equivalent accepted event history.

## Event and publication invariants

1. A normalized event is emitted only after complete protocol validation.
2. A state-mutating event is published only if its defined transition was
   accepted, unless the schema explicitly represents a rejection or anomaly.
3. Publication ordering preserves accepted reconstruction ordering.
4. Publication sequences are contiguous within a stream or the stream is marked
   compromised.
5. Every publication record identifies its schema, stream, source session,
   relevant feed sequence, and state validity.
6. Consumer backpressure cannot mutate or reorder authoritative book state.
7. Loss in a best-effort transport is observable and recoverable through snapshot
   or replay.
8. A quarantined session emits status and diagnostics but no official book
   updates presented as valid.
9. Publication filters affect external views only; they never change retained
   internal state.

## Persistence invariants

1. A journal record or batch is replayable only after its durable commit boundary
   is valid.
2. A torn or partial tail is detected and either safely truncated to the last
   commit or rejected according to policy.
3. Sequence continuity is validated within and across journal segments.
4. Snapshot metadata identifies schema, source scope, trading day, validity, and
   exact journal cut-over.
5. Snapshot integrity covers header and payload using a documented strong digest.
6. Snapshot restoration preserves order FIFO, not only quantities and price
   levels.
7. A snapshot and journal are combined only when their identities and sequence
   boundaries are compatible.
8. No artifact is described as durable solely because bytes were copied into a
   memory mapping.
9. Exported artifacts are byte-order-defined and independent of host object
   layout.
10. Unsupported schema versions fail explicitly or follow a tested migration;
    they are never interpreted as the current layout.

## Concurrency invariants

1. Exactly one logical writer mutates a given authoritative book at a time.
2. Cross-thread records are immutable after publication to a queue.
3. Every SPSC queue has exactly one producer and one consumer for its lifetime.
4. Shared status, counters, and resource ownership are synchronized under the C++
   memory model.
5. Snapshot creation observes a coherent state and an exact journal boundary.
6. Shutdown either drains all accepted records within the declared guarantee or
   returns an explicit failure.

## Observability invariants

1. Health reports process ability to run; readiness reports ability to serve
   authoritative data. They are not interchangeable.
2. Data validity, durability, and publication completeness are externally
   observable.
3. Critical anomalies produce bounded structured diagnostics without synchronous
   per-message file I/O on the hot path.
4. Counters are monotonic within a process lifetime and use stable names and
   units.
5. Metrics and logs never contain feed credentials or control-plane secrets.

## Required invariant checking

Debug and validation builds shall provide an offline consistency checker that
can verify order lookup, queues, level ordering, quantities, identity mappings,
and sequence state. Production hot paths may compile out expensive full scans,
but they must retain constant-time input validation and anomaly counters.

Golden replay must compare a deterministic state digest, not only BBO or active
order count. Snapshot round trips must produce the same digest and FIFO ordering.
