# Deterministic persistence process-crash evidence

## Scope

Version 0.8.1 adds deterministic POSIX process-crash campaigns for portable
journal format 2 and complete snapshot format 3. The campaign executes the real
writer code in a forked child and calls `_exit` at an exact persistence
boundary. Destructors and normal shutdown do not run.

This is process-crash evidence. It is not a claim about sudden power removal,
lying storage hardware, lost device caches, injected kernel errors, or a remote
filesystem. Those require separate platform and hardware certification.

## Opt-in verification seam

`core::IPersistenceBoundaryObserver` is a non-owning, default-null observer.
The production runtime never installs one and there is no configuration key or
environment variable that can activate it. Tests pass an observer directly to
`JournalFileWriter`, `CompleteSnapshotFile::write`, or
`PersistenceManifestFile::write`; the observer exits only when its selected
boundary is reached.

## Journal campaign

Every case begins with one committed batch at global sequence 0. A child then
attempts sequence 1 and exits at one of four boundaries:

| Boundary | Restart authority |
|---|---|
| body written | incomplete tail is truncated; sequence remains 0 |
| body synchronized | incomplete tail is truncated; sequence remains 0 |
| commit marker written | complete marker is authoritative; sequence becomes 1 |
| commit marker synchronized | complete marker is authoritative; sequence becomes 1 |

The parent restarts through `PortableRuntimePersistence`, not only through the
low-level scanner. It verifies tail-repair reporting, transactional journal-only
replay, exact global sequence, and a final `Complete` scan.

The marker-written case intentionally documents the recovery authority after an
abrupt process exit: if a complete valid marker is visible, the scanner accepts
the batch even if the child did not return from the final synchronization call.
The failed process must not continue publishing; restart decides from the bytes
that survived.

## Snapshot campaign

Every case begins with a valid snapshot containing an order with quantity 100.
The child creates a quantity-90 generation and exits at one of eight boundaries:

| Boundary group | Restored generation |
|---|---|
| temporary written, synchronized, or closed | previous snapshot, quantity 100 |
| backups rotated, previous generation copied, or backup synchronized | previous snapshot, quantity 100 |
| temporary renamed to primary | new snapshot, quantity 90 |
| parent directory synchronized | new snapshot, quantity 90 |

The campaign verifies the expected `.tmp` presence, artifact digest, journal
cut-over sequence, and reconstructed engine state. It then writes another
checkpoint and proves that stale temporary files are safely overwritten and a
valid new generation is published.

Version 0.8.1 also synchronizes the newly copied `.bak.1` file before publishing
the replacement primary. The final parent-directory synchronization covers the
backup rotations and primary rename as one directory-update boundary.

## Manifest campaign

Version 0.8.5 adds eight equivalent process-exit boundaries to manifest format
1. Before the manifest publication rename, restart selects the old manifest and
the snapshot retained as `.bak.1`, then replays the journal extension. After the
rename, restart selects the new manifest and primary snapshot. Both paths reach
the same state and global sequence, while `restored_from_backup` proves which
authority path was used. Every case then publishes a normal checkpoint and
proves stale-temporary cleanup.

## Remaining certification work

- short writes and real kernel/filesystem error campaigns beyond the
  deterministic returned failures covered in version 0.8.2;
- kill/power campaigns on production Linux filesystems and target storage;
- device-cache and mount-option documentation;
- cross-host replay of exported artifacts;
- journal segment rotation;
- long-running repeated-crash campaigns under load.
