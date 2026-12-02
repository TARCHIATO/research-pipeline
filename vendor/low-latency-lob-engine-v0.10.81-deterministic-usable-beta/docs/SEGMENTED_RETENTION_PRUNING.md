# Segmented retained-authority pruning

## Scope

Version 0.9.14 adds bounded pruning for segmented snapshot, catalog, and
manifest backup files. Pruning is an isolated library maintenance transaction;
it is not invoked by the portable runtime and does not reclaim journal segments.

The operation accepts a retained-backup count between 2 and 64. It considers
only `.bak.N` paths above that count and never removes a primary, temporary
file, topology guard, or catalog-authorized journal segment.

## Primary-authority gate

Pruning requires a ready `SegmentedJournalEventCommitter` whose selected
snapshot, catalog, and manifest paths are exactly the supplied primary paths.
The selected catalog must end in the active segment owned by the committer.

Before any unlink, the primary manifest and catalog are restored and their
cryptographic binding is checked. The active writer is then closed while the
topology guard remains held. `TransactionalRestart::restore_segmented` fully
reconstructs the primary snapshot/catalog/manifest authority and its active
extension. Its sequence, source identity, and state digest must match the live
engine exactly.

The active writer is reopened and its sequence continuity is checked before
pruning begins. Verification or reopen failure is sticky and makes the
committer unavailable: deleting fallback data after an unproven restart would
be unsafe.

## Cross-suffix dependency rule

Backup suffixes are not treated as generation identities. An interrupted
three-file publication can leave a retained manifest at one suffix whose exact
snapshot or catalog is available only at another suffix.

The pruner therefore:

1. restores every valid manifest from the primary through the configured
   retained-backup count;
2. inspects bounded snapshot and catalog candidates from the primary through
   `.bak.64`;
3. removes excess manifests first;
4. retains the dependencies of any excess manifest whose removal was refused
   or durably uncertain;
5. for each protected manifest, checks whether a matching snapshot and catalog
   remain inside the configured bound; and
6. when no in-bound match exists, protects one exact cryptographic match above
   the bound.

`RequiredByRetainedAuthority` is a successful, explicit disposition. It can
temporarily leave a snapshot or catalog above the nominal suffix bound because
removing it would destroy a retained restart authority. A later successful
publication can move equivalent authority back inside the bound and make that
copy removable.

## Removal and failure semantics

Every removable artifact uses the version 0.9.13 regular-file, no-follow,
device/inode, exclusive-lock, unlink-under-lock, and parent-directory-sync
protocol. Manifests are handled before their data dependencies.

Missing files are idempotent success. Symlinks, non-regular files, competing
locks, I/O failures, and uncertain directory synchronization produce a
`Partial` result with per-artifact diagnostics. A failed or unparseable excess
manifest conservatively blocks data-file deletion for that invocation.

Once the primary restart gate and writer reopen have succeeded, a partial
unlink result does not fail the committer. Primary authority remains valid and
the operation can be retried after the reported filesystem condition is
resolved.

## Evidence

The segmented restart suite performs four successive authority publications,
creating four backup levels. It moves the only snapshot/catalog matches for a
retained `.bak.2` manifest to `.bak.3`, then proves that pruning:

- removes excess manifests and redundant `.bak.4` data;
- preserves the required cross-suffix `.bak.3` snapshot and catalog;
- rejects a symbolic-link backup without failing the committer;
- rejects an aliased primary configuration before closing the writer;
- permits a subsequent accepted-event commit;
- restarts the current primary authority at the exact live sequence; and
- independently restarts the retained cross-suffix authority.

## Remaining gates

Version 0.9.15 adds checkpoint-rooted catalog compaction without deleting
segments; see
[`SEGMENTED_CATALOG_COMPACTION.md`](SEGMENTED_CATALOG_COMPACTION.md). Its
composed failure campaign is complete in version 0.9.16. Deletion of journal
segments remains disabled; version 0.9.17 only adds the read-only dependency
planner described in
[`SEGMENTED_RECLAMATION_PLAN.md`](SEGMENTED_RECLAMATION_PLAN.md). Portable
runtime lifecycle integration and target-device physical power-loss evidence
are also required.
