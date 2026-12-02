# Interpretation Delivery Contract

The interpretation client validates transport framing and consumer semantics
before data reaches an application-facing sink. The sink interface is typed;
wire buffers and host ABI representations are never exposed as the delivery
contract.

Snapshot and replay delivery are transactions. A sink must stage all records
received between `begin_*` and `commit_*`. Staged records must not be visible to
readers before a successful commit. `abort_*` discards the complete staged
transaction and must be safe after any rejected transaction callback,
including a rejected begin or commit.

Live events are individually atomic and are accepted only while no transaction
is active. A callback returning false is a hard delivery failure. The
coordinator aborts the active transaction, enters a sticky failed state, and
rejects further data until a new transport generation explicitly resets it.

The coordinator performs no allocation or I/O. A null sink disables external
delivery while retaining lifecycle validation and counters. This permits the
same consumer/recovery path to run before a concrete downstream is configured.

The stream decoder invokes delivery only after a frame has passed framing and
consumer-state validation. Rejected duplicates, gaps, source replacements, and
malformed frames are never delivered. A sink rejection is a fatal stream
failure and forces a fresh transport generation.

Replay is first validated and applied as a complete consumer batch, then
staged as one delivery transaction. If staging or commit fails, the consumer
returns to its resynchronization barrier and the recovery client requests an
authoritative snapshot. That snapshot request resets the failed delivery
coordinator before new snapshot records are accepted.

## Bounded SPSC handoff

`BoundedInterpretationDeliveryQueue` is the reference asynchronous sink. Its
ring and transaction staging area are allocated at construction; producer and
consumer operations allocate no memory and never wait. One producer may feed
one consumer. Queue capacity and maximum transaction size are explicit.

The producer writes a complete staged snapshot or replay into unpublished ring
slots and advances the public head once with release ordering. The consumer
therefore sees either the complete transaction, including typed begin/commit
records and a stable transaction ID, or none of it. Insufficient capacity
rejects the commit without publishing a prefix. Live records are individually
enqueued.

A full queue reports not-ready and rejects new output. Delivery rejection then
uses the existing fail-closed recovery path; data is never silently dropped.
The supervisor readiness gauge requires a connected, live recovery state, an
idle delivery coordinator, and a ready sink. Queue depth, capacity, and
rejections are exposed as stable Prometheus metrics.

`StreamingInterpretationDeliveryQueue` is the scalable handoff variant. It
publishes transaction records incrementally, permits a transaction bound much
larger than ring capacity, and waits only for an explicit bounded interval
under pressure. Its allocation contains one additional control slot that data
cannot consume. If a record times out, the producer can therefore always
publish an ordered abort command behind every accepted prefix.

## Durable record framing

The downstream record codec wraps every typed queue record in a portable
little-endian envelope. It carries a format version, exact record length,
record type, transaction ID, canonical `ProtocolCodec` payload, SHA-256 digest,
repeated length, and terminal commit magic. It never serializes the in-process
`InterpretationDeliveryRecord` layout.

The decoder consumes one record at a time, permits subsequent records in the
same byte span, enforces a configured size ceiling, and rejects malformed
transaction identities, unsupported types or versions, payload/type mismatch,
truncation, and integrity failure. This framing is the stable foundation for a
recoverable file sink; file activation is a separate versioned lot.

## Transaction-aware file

The delivery file scanner validates record integrity and the complete semantic
sequence. Snapshot cardinality, duplicate identifiers, instrument-before-order
ordering, replay metadata and exact event sequence, source identity, and live
continuity are checked independently from the producer.

The scanner validates transaction records incrementally and retains only the
identifier indexes needed for exact duplicate detection. It never accumulates
the payload records. Visitors receive no snapshot or replay record until the
matching commit has been validated; a non-blocking shared lock then protects a
second read pass from concurrent mutation. A torn final record and a sequence
of complete records without a transaction commit are classified separately, with
`committed_bytes` pointing to the last fully visible boundary. Corruption in a
committed prefix is never repairable.

The exclusive writer streams a transaction into an uncommitted file tail and
advances its visible boundary only after the commit record passes incremental
validation and synchronization. Explicit abort truncates that tail to the
previous boundary. Startup may likewise truncate a torn or uncommitted tail to
the scanner-authorized boundary and refuses every other scan outcome.
Files are private (`0600`), size-bounded, locked against a second writer, and
support explicit none, data, or full synchronization modes.

## Asynchronous file sink

The standalone sink moves codec and filesystem work to one dedicated worker.
Producer callbacks only stage or enqueue bounded value records; they perform no
file I/O. Shutdown first closes producer admission, then drains all published
records, synchronizes according to policy, and joins the worker.

Output open, append, allocation, or synchronization failure is sticky. The
sink becomes not-ready, rejects subsequent records, increments stable failure
telemetry, and causes the standalone process to terminate with exit code 4.
Queue pressure remains a normal fail-closed delivery rejection and therefore
also invalidates the client generation rather than dropping records.

The asynchronous sink now drains streaming record and rollback commands. The
delivery file's uncommitted tail acts as the transaction spool: readers cannot
observe it, commit advances the durable boundary, and abort truncates it. Ring
capacity is independent from the maximum transaction size. Durable output
remains disabled by default until queue pressure and filesystem throughput are
qualified on the target production host.

Returned I/O failures are covered by the deterministic campaign documented in
[`INTERPRETATION_DELIVERY_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_FAILURE_CAMPAIGN.md).
The observer seam is library-test-only and has no runtime configuration path.

## Segmented file foundation

The segmented authority model is documented in
[`SEGMENTED_INTERPRETATION_DELIVERY.md`](SEGMENTED_INTERPRETATION_DELIVERY.md).
It defines canonical paths, chained content digests, exact descriptors, and
cross-segment source/Kinetic continuity.
The portable self-digested catalog codec is specified separately in
[`INTERPRETATION_DELIVERY_SEGMENT_CATALOG.md`](INTERPRETATION_DELIVERY_SEGMENT_CATALOG.md).
Its isolated retained-file publication protocol is documented in
[`INTERPRETATION_DELIVERY_CATALOG_PUBLICATION.md`](INTERPRETATION_DELIVERY_CATALOG_PUBLICATION.md).
The offline/quiescent rotation composition is documented in
[`INTERPRETATION_DELIVERY_SEGMENT_ROTATION.md`](INTERPRETATION_DELIVERY_SEGMENT_ROTATION.md).
It does not activate runtime rotation or add configuration; the asynchronous
sink still requires an explicit pause/drain/resume integration.
Its process-crash and returned-I/O verification is documented in
[`INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md).
The asynchronous pause/drain/rotate/reopen/resume library handoff is documented
in
[`ASYNC_INTERPRETATION_DELIVERY_ROTATION.md`](ASYNC_INTERPRETATION_DELIVERY_ROTATION.md).
It remains control-plane only and is not yet configurable or automatic.
Restart-time primary catalog and active-segment selection is specified in
[`INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md`](INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md).
