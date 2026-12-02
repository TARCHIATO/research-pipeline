# Segmented runtime ownership handoff

## Scope

Version 0.9.8 adds an isolated ownership boundary between retained segmented
restart and an exclusive writer for the selected active segment. Version 0.9.9
adds the isolated non-rotating accepted-event committer that owns this result.
Neither version activates non-zero runtime rotation, seals a segment, publishes
new catalog/manifest generations, or deletes retention.

## Topology guard

Every cooperating segmented owner uses the deterministic guard path
`<journal-base>.ownership.lock`. Handoff opens a regular close-on-exec file and
acquires a non-blocking exclusive `flock` before candidate selection or journal
replay. Symbolic-link following is disabled where `O_NOFOLLOW` is available.

The guard remains locked while:

1. retained manifest/snapshot/catalog authority is selected;
2. snapshot and journal are reconstructed privately under the all-segment read
   lease set;
3. those read leases are released;
4. `JournalFileWriter` acquires the active segment's exclusive file lock;
5. the returned active-writer ownership remains alive.

This closes the release/acquire window for participants that obey the segmented
ownership protocol. The active writer is destroyed before the topology guard is
unlocked.

The guard lock is advisory and inode-based. Operators and cooperating tools
must never unlink, rename, replace, or independently recreate the guard file
while an engine may be running. File permissions must prevent untrusted direct
writers. A raw `JournalFileWriter` does not acquire the topology guard and is
outside this handoff guarantee, although its active-file lock conflicts after
handoff completes.

## Continuity gates

The selected authority reports the active segment ID and checkpoint sequence.
Handoff derives the canonical segment path and opens it with incomplete-tail
repair disabled. Before returning ownership it requires:

- successful non-blocking exclusive writer acquisition;
- an active writer sequence equal to the privately restored final sequence; or
- for a still-empty active segment, a restored final sequence exactly equal to
  the selected checkpoint sequence.

Any mismatch closes the writer and guard and exposes no usable ownership.

## Result and lifetime

`SegmentedRuntimeHandoffResult` retains the complete authority and restart
diagnostic plus a `SegmentedActiveWriterOwnership` on success. The latter owns
both the guard and active writer and exposes their paths and active segment ID.
Competing handoffs fail immediately with `OwnershipUnavailable`.

The returned writer remains a low-level persistence primitive. Callers that
need ingestion ordering use `SegmentedJournalEventCommitter`, which owns the
handoff and composes with `LobEngine::apply_with_commit`. Checkpoint
coordination and rotation remain future composition work.

## Remaining activation gates

The accepted-event committer gate is complete in version 0.9.9. The next gate
begins in version 0.9.10 with fail-closed sealing and durable empty-successor
preparation. Crash-safe snapshot/catalog/manifest publication must still
authorize that successor before commits resume or rotation can be enabled.
