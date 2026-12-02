# Segmented rotation preparation

## Scope

Version 0.9.10 adds the first fail-closed rotation transition to
`SegmentedJournalEventCommitter`. It converts the current active segment into a
sealed descriptor and creates its empty successor while retaining the topology
guard. It deliberately does not publish a catalog, snapshot, or manifest and
does not permit events to enter the successor.

The component remains library-only. Portable runtime rotation is still
rejected.

## Preconditions

Preparation is accepted only when:

- the segmented committer is ready and owns the active writer;
- the caller's base path derives the exact owned active path;
- the selected catalog identity retained by restart ends in that active ID;
- the current catalog generation, segment ID, and segment-count limit can
  advance;
- the active file is non-empty; and
- its final sequence is exactly one less than the committer's next sequence.

Configuration, catalog, overflow, and empty-active failures are detected before
the current writer is released, so the committer remains ready. Any failure
after release is sticky and requires process restart.

## Preparation sequence

Under the still-held topology guard, preparation:

1. closes the active writer;
2. scans the complete file with incomplete-tail repair disabled;
3. rechecks bytes, source identity, and final sequence against the captured
   writer state;
4. replaces the old active descriptor with its exact sealed metadata;
5. appends an empty active descriptor with the next segment ID and the sealed
   content digest as its predecessor binding;
6. increments and validates the proposed catalog generation;
7. creates and synchronizes the empty successor and its parent directory; and
8. acquires its exclusive writer while retaining the topology guard.

An already existing successor is reusable only when it is a regular, unlocked,
zero-length file. A non-empty, symbolic-link, non-regular, or exclusively owned
successor is rejected. This permits an interrupted preparation to be retried
without silently accepting unknown journal bytes.

On success the committer enters `RotationPrepared`. Its proposed catalog
identity is available for inspection, but `ready()` and `commit()` remain
false. Writing into the successor before an authority switch is forbidden.

## Crash authority

The durable authority is unchanged throughout version 0.9.10:

- before successor creation, restart selects the old catalog and old active;
- after an empty successor is created, restart still selects the old active and
  ignores the orphan successor;
- after successful in-memory preparation, a process crash has the same result;
- a retry may adopt that empty orphan and rebuild the identical proposal.

No event acknowledged by the old active segment is lost. No event can be
acknowledged in the unauthorised successor.

## Authority publication

Version 0.9.11 implements the retained snapshot/catalog publication and writes
the binding manifest last. It fully reconstructs the new authority before the
successor returns to `Ready`. See
[`SEGMENTED_AUTHORITY_PUBLICATION.md`](SEGMENTED_AUTHORITY_PUBLICATION.md).

The composed crash/failure campaign is complete in version 0.9.12. Runtime
integration remains a future gate. Retention deletion must occur only after a
newer authority is proven restartable.

Version 0.9.13 permits the empty unpublished successor left by an interrupted
preparation to be removed only under retained topology ownership. See
[`SEGMENTED_ARTIFACT_CLEANUP.md`](SEGMENTED_ARTIFACT_CLEANUP.md).
