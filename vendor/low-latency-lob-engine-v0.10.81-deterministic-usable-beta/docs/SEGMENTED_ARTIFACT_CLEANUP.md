# Segmented artifact cleanup

## Scope

Version 0.9.13 adds an isolated cleanup transaction for artifacts that can be
left by an interrupted segmented rotation. It removes the three publisher
temporary files and the canonical next segment only when the existing
`SegmentedJournalEventCommitter` still owns the active writer and topology
guard.

This API does not publish authority, rotate a writer, delete retained backups
or catalog-authorized segments, and is not called by the portable runtime.

## Classified artifacts

One invocation classifies exactly four paths:

- `<snapshot-primary>.tmp`;
- `<catalog-primary>.tmp`;
- `<manifest-primary>.tmp`; and
- `<journal-base>.segment.<active-ID + 1>`.

Temporary publisher files are never restart authority and may contain bytes.
The successor is outside the selected catalog and may be removed only when its
locked size is zero. Backups, primaries, the ownership guard, and every segment
named by the selected catalog are protected and never cleanup candidates.

## Preconditions

Cleanup requires a ready segmented committer with an open active writer and a
live topology-guard descriptor. The selected catalog must end in the same
active ID and canonical path owned by the committer. The active ID must be able
to advance, all supplied paths must be valid and distinct where required, and
no temporary or successor candidate may alias a protected path.

Invalid configuration and unavailable committer ownership perform no removal.
The committer remains unchanged.

## Removal protocol

On POSIX systems, every present candidate is processed independently:

1. `lstat` rejects symbolic links and non-regular files;
2. `open` uses close-on-exec, non-blocking, and no-follow semantics where
   available;
3. `fstat` must match the observed device and inode;
4. a non-blocking exclusive `flock` excludes cooperating users;
5. identity and size are rechecked while the lock is held;
6. the successor is refused unless its locked size is zero;
7. the path is unlinked while the descriptor remains locked; and
8. the parent directory is synchronized before durable removal is reported.

An already absent artifact is a successful idempotent result. Each record
reports its kind, path, observed size, and disposition.
`RemovedDirectorySyncFailed` means the name was unlinked but durable removal is
uncertain. Any refusal or I/O uncertainty makes the aggregate result `Partial`
without hiding the other records.

## Failure semantics

Cleanup is best-effort maintenance, not an authority switch. A partial result
does not make the committer sticky-failed and does not quarantine the engine;
the selected manifest/catalog/snapshot authority and active writer remain
valid. A later rotation may still fail until the refused artifact is resolved
under the same ownership policy.

The API never retries destructive operations internally. Callers must retain
and expose every record rather than treating a partial result as success.

## Threat model

The topology guard and `flock` protocol coordinate cooperating engine
processes. They are advisory. Controlled service credentials, directory
ownership, and permissions remain mandatory. A hostile process that can ignore
locks or replace parent path components during cleanup is outside this
guarantee.

The Windows fallback is provided for source portability, but operational
segmented ownership is POSIX-only at this version boundary.

## Evidence and remaining gates

The segmented transactional restart suite proves four-artifact removal,
idempotence, symbolic-link refusal, non-empty-successor refusal, competing-lock
refusal, configuration alias rejection, continued accepted-event commit, held
topology ownership, and restart through the unchanged old authority.

Version 0.9.14 adds bounded retained-backup pruning; see
[`SEGMENTED_RETENTION_PRUNING.md`](SEGMENTED_RETENTION_PRUNING.md). Portable
runtime lifecycle integration, journal-segment reclamation, and target-device
physical power-loss evidence remain required before non-zero portable rotation
can be enabled.
