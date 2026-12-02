# Segmented accepted-event committer

## Scope

Version 0.9.9 adds the non-rotating commit boundary that owns a successful
`SegmentedRuntimeHandoffResult`. It joins the privately restored engine and
directory, the selected active-segment writer, and the topology guard into one
non-copyable lifetime.

This is an isolated library component. `PortableRuntimePersistence` does not
select it yet, non-zero portable rotation remains rejected, and this version
does not seal segments or publish catalog, manifest, or snapshot generations.

## Startup contract

`SegmentedJournalEventCommitter` accepts ownership only from
`SegmentedRuntimeHandoff`. Before becoming ready it defensively verifies:

- the handoff, restored state, and active writer are all usable;
- a non-empty writer ends at the restored final global sequence;
- an empty active segment begins from the selected checkpoint boundary; and
- the restored sequence can be incremented without overflow.

The first accepted event is assigned `restored_last_journal_sequence + 1`.
Callers cannot provide, skip, or reorder this global journal sequence.

## Commit and publication ordering

The committer implements `INormalizedEventCommitter` and is intended for
`LobEngine::apply_with_commit`:

1. the engine validates and applies the normalized event;
2. official `BookEvent` publications remain staged locally;
3. the committer appends the event at the exact next global sequence;
4. the configured journal sync policy completes; and
5. only then may the engine release the staged publications.

Rejected domain transitions are not journaled. Adapter extensions that are
intentionally ignored by the book are journaled without a book publication.
If append or synchronization fails, the committer enters sticky `Failed`, the
engine quarantines its now-uncertain in-memory state, and all staged
publications are discarded. Restart returns to the last committed event.

Production use must configure `JournalSyncMode::Data`. `None` is used only by
deterministic unit tests and does not provide the production durability claim.

## Ownership and failure rules

The committer owns the handoff result for its entire lifetime. Consequently:

- the active segment retains its exclusive writer lock;
- the deterministic topology guard remains held;
- a cooperating second owner fails immediately;
- no incomplete active tail is repaired at startup; and
- the writer is closed before the topology guard is released.

Any append failure is sticky. The global sequence is advanced only after a
successful append, and sequence exhaustion is explicit. Operators must still
protect the advisory guard and segment files from non-cooperating writers.

The exposed restored engine must only process accepted feed events through
`apply_with_commit(..., committer)`. Calling its unrestricted `apply` method
would bypass persistence and violates this component's contract.

## Proven boundaries

The segmented transactional restart test proves continuation from both an
extended active segment and an empty active segment. It also proves guard
exclusion, exact global sequence advancement, source-mismatch failure,
sticky refusal, engine quarantine, unchanged committed bytes after failure,
and successful reacquisition/replay after owner destruction.

## Rotation preparation

Version 0.9.10 adds a fail-closed transition from `Ready` to
`RotationPrepared`. It seals the exact active contents and owns a durable empty
successor but blocks all further commits because no new authority has been
published. See
[`SEGMENTED_ROTATION_PREPARATION.md`](SEGMENTED_ROTATION_PREPARATION.md).

Version 0.9.11 supplies ordered checkpoint/catalog/manifest publication and
verification. Version 0.9.12 proves the rotation transaction's composed failure
matrix, and version 0.9.16 proves the isolated compaction transaction's matrix.
Retention deletion and runtime adoption remain disabled.
