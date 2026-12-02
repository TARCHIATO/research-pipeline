# Transactional snapshot and journal restart

## Status and scope

Version 0.7.8 introduced `core::TransactionalRestart`, a restart
transaction that composes complete snapshot format 3 with committed journal
format 2. It reconstructs a new `LobEngine` and `StockDirectory`; it never
mutates or replaces a caller's active state.

Version 0.8.0 uses this API when the runtime explicitly selects
`portable_v3_v2`. The isolated `legacy_lobevt1` backend remains available.
There is no automatic format detection, conversion, or cross-backend fallback.

## Transaction boundary

`TransactionalRestart::restore` receives explicit snapshot and journal paths,
snapshot capacity limits, and journal scan limits. Success returns unique
ownership of both reconstructed objects. Every failure returns no state, so the
caller cannot accidentally publish a partially replayed engine or directory.

`TransactionalRestart::restore_journal` reconstructs fresh ownership without a
snapshot. Runtime use requires the first committed global journal sequence to
be exactly zero; this proves that the retained journal is a complete history
rather than an unknown suffix. An empty journal is accepted as fresh
`Initializing` state.

The transaction performs these ordered gates:

1. open the existing journal as a regular, close-on-exec file and acquire a
   non-blocking shared `flock`;
2. restore and fully validate snapshot v3 into fresh ownership;
3. scan the complete journal without applying events;
4. validate source identity, global cut-over compatibility, and closed-state
   semantics;
5. scan the journal again and replay only post-snapshot events into the fresh
   engine and directory;
6. require the second scan result to exactly match the first scan result;
7. compute the final logical state digest and run deep engine consistency plus
   exact engine/directory bijection checks;
8. expose the fresh ownership only after every gate succeeds.

The shared lease remains held throughout all eight gates. It excludes the
cooperating `JournalFileWriter`, whose exclusive lease is acquired with the same
advisory-lock mechanism. A writer already holding the journal causes restart to
fail immediately. A non-cooperating process that ignores advisory locks is not
made safe by this contract; the unchanged second-scan check remains an
additional detection barrier, not a replacement for writer cooperation.

Unsupported platforms fail closed because the POSIX lease and file guarantees
are not implemented there.

Version 0.9.6 adds a separate segmented composition entry point. Its caller
supplies a catalog identity already selected by the retained authority layer.
The entry point restores snapshot format 3 privately, requires exact manifest
binding, and delegates baseline validation, ordered replay, and final validation
to one all-segment lease set. Events at or before the snapshot checkpoint are
counted as skipped; only the contiguous extension may mutate the private state.
The existing single-file entry point continues to reject segmented manifests.

Version 0.9.7 wraps the segmented entry point with bounded retained authority.
Manifest priority controls fallback order, but every selected snapshot and
catalog must match the manifest cryptographically. Lightweight snapshot
inspection never replaces the complete structural restore performed before
replay.

## Artifact compatibility

The journal must exist, be a regular file, fit configured limits, and scan as
`Complete`. An incomplete tail is not repaired during restart. Recovery and
truncation belong to an explicitly opened `JournalFileWriter` before restart is
attempted. Corruption, unsupported records, I/O errors, limit violations, and
visitor rejection are fatal.

An empty journal is valid and returns the complete snapshot state. For a
non-empty journal with snapshot global sequence `S`:

- the journal's final sequence must be at least `S`;
- the journal's first sequence must be no later than `S + 1`;
- retained history at or before `S` is scanned but skipped during replay;
- only events with global sequence greater than `S` are applied;
- sequence continuity within and across journal batches is already mandatory
  in `JournalFileScanner`.

These rules accept either retained history spanning the snapshot boundary or a
journal beginning exactly at the first post-snapshot event. They reject a gap
after the snapshot and a stale non-empty journal that ends before it. Sequence
overflow is rejected by the journal codecs and scanner.

Snapshot and journal source identities must match when both artifacts declare
one. Journal batches already require one stable source identity for the whole
file. A snapshot restored as `Closed` cannot accept post-snapshot events.

## Replay semantics

Every post-cut-over `NormalizedEvent` is decoded again from the committed
journal and passed through the authoritative `LobEngine::apply` boundary. A
transition is accepted only when its status is `Applied`. `AdapterExtension` is
the sole exception: its intentionally non-mutating `Ignored` result is accepted
and counted separately. Any other ignored, rejected, recovery-required,
quarantined, or capacity-exhausted transition aborts the transaction.

Directory reconstruction occurs beside engine replay:

- each `InstrumentDirectoryEvent` must carry a matching venue locate in its
  source context;
- symbols and round lots must fit the runtime directory representation;
- duplicate directory events must preserve the existing dense internal ID and
  static metadata;
- newly announced instruments must receive the exact dense ID encoded by the
  normalized event;
- instrument-scoped events carrying a venue locate must agree with the restored
  locate-to-internal-ID mapping;
- `TradingStatusEvent` updates the directory's compact trading state only after
  the mapping and status value are validated.

Order-reference events such as execute, cancel, delete, and replace do not carry
an instrument ID. Their ownership and validity are checked by the engine's
bounded order and match registries during authoritative apply.

## Final validation

Before ownership is released, restart requires:

- a computable canonical logical state digest;
- a valid deep consistency report for orders, books, FIFO links, instruments,
  auxiliary state, positions, and matches;
- equal engine instrument and directory entry counts;
- exact dense internal ID, ticker, round-lot, and trading-state agreement for
  every known venue locate.

The result reports the snapshot cut-over sequence, final global journal
sequence, skipped/applied/ignored event counts, final digest, effective source
identity, and the complete first scan result. On apply or directory failure it
also reports the failing global journal sequence; apply rejection includes the
domain transition error.

`RestartStatus` distinguishes snapshot invalidity, journal invalidity, cut-over,
source or manifest incompatibility, directory mismatch, rejected apply, and
final validation failure. These statuses are diagnostic classifications, not
permission to continue with degraded authoritative state.

## Deliberate limitations

The normalized-event commit boundary is active in the explicit portable runtime
from version 0.8.0. The restart path still does not provide:

- journal segments, rotation, or cross-segment continuity;
- feed-sequence continuity checks beyond the journal's global sequence and
  stable source identity;
- multi-source journals or one atomic manifest spanning multiple channels;
- schema migration beyond the explicitly supported snapshot-v3/journal-v2 pair;
- measured startup latency or memory budgets for production-sized artifacts;
- real sync failures or physical power-loss evidence. Deterministic process
  crashes are covered from version 0.8.1 and returned-operation failures from
  version 0.8.2;
- forced-crash and returned-I/O-failure campaigns inside format-1 manifest
  publication. Version 0.8.4 binds one snapshot generation to one exact journal
  prefix under the restart lease.

The runtime does not derive the portable journal from the `BookEvent`
publication stream because that stream does not carry the complete normalized
event vocabulary or source context required for exact restart.
