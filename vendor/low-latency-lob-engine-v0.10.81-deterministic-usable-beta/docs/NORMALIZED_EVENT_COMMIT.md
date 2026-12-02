# Normalized-event commit boundary

## Status and purpose

Version 0.7.9 introduced the write-side architectural seam required by portable
journal format 2. The boundary is available through
`LobEngine::apply_with_commit`, `core::INormalizedEventCommitter`,
`core::JournalEventCommitter`, and the optional
`IngestionPipeline::ProfilingConfig::normalized_event_committer` pointer.

Version 0.8.0 activates the feature when the runtime explicitly selects
`persistence.backend = portable_v3_v2`. The publisher then runs without its
legacy archive sink, so only journal format 2 owns durability. Selecting
`legacy_lobevt1` preserves the historical path. Neither backend silently
migrates or dual-writes existing artifacts.

## Ordering contract

The commit-aware apply path solves two unsafe orderings:

- committing before authoritative apply could persist an event that the engine
  subsequently rejects;
- publishing after apply but before persistence could expose an event that
  restart cannot recover.

For one normalized event, the owner thread performs:

1. enable bounded local staging for official `BookEvent` publications;
2. call the normal authoritative `LobEngine::apply` implementation;
3. discard staged publications immediately if the transition is not accepted;
4. synchronously invoke the configured committer for an accepted event;
5. on success, release staged publications to the normal publication channel;
6. on failure, discard staged publications and quarantine the engine with
   `ErrorCode::PersistenceFailure`.

An `Applied` transition is accepted. `AdapterExtension` is the only accepted
`Ignored` transition because it is a complete, intentionally non-mutating
diagnostic record. Rejected, recovery-required, quarantined, and
capacity-exhausted transitions are never offered to the committer.

Once the engine is `Quarantined` or `Closed`, commit-aware apply refuses further
events. This also prevents ignored diagnostics from advancing the journal after
a durability failure.

## Failure semantics

The engine mutation necessarily precedes commit so that only accepted events
enter the journal. If commit fails, the current in-memory engine may contain the
uncommitted mutation, but it is immediately quarantined and its staged official
publication is discarded. The process must stop using that state as
authoritative and restart from the last committed snapshot/journal boundary.

This is a fail-stop transaction, not an in-memory rollback mechanism. It is
safe for external state because the uncommitted mutation is never officially
published. If storage returned an uncertain result after writing a commit
marker, the later journal scanner remains the authority on which bytes survived.

The API assumes the existing single-owner engine model. Committers must be
bounded, non-reentrant, and must not call back into the same engine. Their
`commit` method is `noexcept`; `JournalEventCommitter` catches internal
exceptions and converts them into a sticky failure.

## JournalEventCommitter

`JournalEventCommitter` adapts one accepted normalized event to
`JournalFileWriter`. Construction requires the exact expected next global
journal sequence. For an existing non-empty file, readiness requires:

```text
existing_last_sequence + 1 == expected_next_sequence
```

Sequence exhaustion at `UINT64_MAX`, writer lock failure, corrupt or incompatible
existing content, limits, source changes, encoding failures, writes, and sync
failures all fail closed. The committer exposes readiness, sticky failure,
tail-repair status, current-process committed count, last committed sequence,
and next sequence.

`JournalCommitterStatus` distinguishes `Ready`, `WriterUnavailable`,
`SequenceMismatch`, `SequenceExhausted`, and sticky `Failed`. A caller must not
start ingestion unless the status is `Ready`.

Version 0.7.9 writes one event per journal batch. With `Data` or `Full` sync mode,
this intentionally requests a durability boundary for every accepted event. It
is the simplest correct policy, but it is not a throughput claim. Future group
commit must retain publications for the whole group until the terminal batch
commit is durable.

## Pipeline integration

When `normalized_event_committer` is null, `IngestionPipeline` keeps its previous
behavior and calls `LobEngine::apply`. When configured, every successfully
decoded normalized event uses `apply_with_commit` instead. The pointer is
non-owning and the committer must outlive the pipeline.

The pipeline reports:

- `normalized_events_committed`;
- `persistence_failures`;
- the existing rejected-transition and quarantine counters.

Prometheus rendering adds:

- `lob_normalized_events_committed_total`;
- `lob_normalized_event_persistence_failures_total`.

A persistence failure makes the delivery handler fail, marks the pipeline state
blocked through the normal quarantine path, and prevents later messages from
being applied.

## Deliberate limitations

Version 0.8.4 still does not provide:

- one atomic authority spanning multiple journals or channels;
- group commit or measured production latency for synchronous per-event sync;
- segment rotation and cross-segment continuity for journal format 2;
- rollback of the quarantined in-memory mutation after commit failure;
- multi-source or multi-channel commit coordination;
- real storage failures and physical power-loss evidence. Deterministic
  process-crash boundaries are covered from version 0.8.1 and returned-operation
  failures from version 0.8.2.

The portable runtime constructs the committer only after validating the
complete startup transaction, begins at exactly the returned next global
sequence, disables the legacy `LOBEVT1` writer for that role, and treats any
persistence failure as a terminal readiness failure.
