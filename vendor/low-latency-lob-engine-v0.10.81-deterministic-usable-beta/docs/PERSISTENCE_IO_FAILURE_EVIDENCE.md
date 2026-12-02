# Deterministic persistence I/O-failure evidence

## Scope

Version 0.8.2 complements the abrupt process-exit campaign with deterministic
I/O error returns. Tests execute the real journal and snapshot algorithms while
the default-null persistence observer rejects one named operation before its
system call. The writer receives a normal failure result and must fail closed.

The production runtime cannot configure or discover this observer. With a null
observer every operation proceeds directly to the same POSIX call as before.
This seam is deterministic software evidence, not a replacement for filesystem,
kernel, controller, or physical power-loss certification.

## Journal failure matrix

Each case begins with committed global sequence 0 and injects one failure while
appending sequence 1:

| Failed operation | Writer result | Restart authority |
|---|---|---|
| body `pwrite` | sticky failure | complete sequence 0 |
| body sync | sticky failure | incomplete tail repaired to sequence 0 |
| commit-marker `pwrite` | sticky failure | incomplete tail repaired to sequence 0 |
| commit-marker sync | sticky failure | visible complete marker authorizes sequence 1 |

The last case is intentionally conservative. The process that received the sync
failure cannot know whether durability was achieved, so it quarantines and
stops. On restart, the validated on-disk marker is authoritative. An incomplete
or corrupt marker is never accepted.

Every case restarts through `PortableRuntimePersistence`, verifies the exact
sequence and tail-repair flag, closes the resumed writer, and requires a final
`Complete` journal scan.

## Snapshot failure matrix

The campaign creates a primary and retained backup at quantity 100, attempts a
quantity-90 generation, and rejects each operation in turn:

- temporary-file write, sync, and close;
- retained-backup rename;
- previous-primary copy;
- backup sync and close;
- temporary-to-primary rename;
- parent-directory sync and close.

Every failure before the publication rename leaves the quantity-100 primary
authoritative. Directory sync or close failure occurs after rename, so the
quantity-90 primary is already visible and must validate completely even though
the checkpoint call returned failure. In all cases, a later normal checkpoint
publishes successfully and removes any stale temporary artifact.

Close failures are modeled without leaking descriptors: the test seam records a
failed close result while the implementation still closes the real descriptor.
This preserves deterministic resource hygiene while exercising caller-visible
failure semantics.

## Manifest failure matrix

Version 0.8.5 rejects temporary write/sync/close, retained-backup rename,
previous-primary copy, backup sync/close, publication rename, and parent
directory sync/close. Failures before publication preserve the old manifest,
which selects the retained snapshot and replays the journal extension. Directory
sync or close failure occurs after rename, so the fully validated new manifest
and primary snapshot are authoritative. Every case then completes another
normal checkpoint successfully.

## Evidence boundary

Version 0.8.2 now covers deterministic returned failures for the named
operations and version 0.8.1 covers abrupt process exit after durability
boundaries. Still open:

- short or partial writes after a successful prefix;
- real `ENOSPC`, quota, read-only remount, and device-removal campaigns;
- delayed writeback and controller-cache behavior;
- sudden power loss on production Linux filesystems and target storage;
- journal rotation;
- cross-host artifact replay.
