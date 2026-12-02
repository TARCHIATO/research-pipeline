# Segmented catalog compaction

## Scope

Version 0.9.15 adds an isolated authority transaction that compacts a segmented
journal catalog to the snapshot checkpoint boundary. It publishes a new
catalog containing only the checkpoint segment and the active successor, then
switches authority by publishing a binding manifest last.

No snapshot is rewritten and no journal segment is deleted. Portable runtime
rotation remains disabled.

## Why the compact root is sufficient

The complete snapshot already represents engine and directory state through
the manifest checkpoint sequence. The checkpoint descriptor provides the exact
sealed journal extent, source identity, sequence endpoint, content digest, and
predecessor digest anchoring the omitted history. The final active descriptor
retains continuity from that checkpoint and may contain a validated extension
beyond its catalogued empty prefix.

A compact catalog therefore contains exactly:

1. the non-empty sealed checkpoint descriptor; and
2. the final active descriptor owned by the committer.

The existing catalog codec permits a non-zero first segment ID only when its
predecessor digest is non-zero. No schema or file-format change is required.

## Preconditions

Compaction requires a ready committer with the topology guard and active writer,
at least three selected catalog descriptors, a generation that can advance,
and at least two retained backups. The supplied snapshot, catalog, and manifest
must be the exact selected primary paths and must not alias one another, the
guard, or any canonical segment path.

The primary snapshot identity, catalog identity, and manifest are restored
before publication. Their sequence, source, artifact digests, checkpoint
descriptor, active descriptor, and cryptographic bindings must match the
selected in-memory authority exactly. A mismatch is sticky because the running
engine has lost evidence for its claimed persistence authority.

## Publication transaction

While the topology guard remains held:

1. the final checkpoint and active descriptors are copied into a two-entry
   catalog with generation incremented by one;
2. the complete catalog artifact digest is recomputed and validated;
3. the compact catalog is published with retained backups and restored for an
   exact identity comparison;
4. a manifest preserving the snapshot and checkpoint fields but binding the
   new catalog generation and digest is published last; and
5. the manifest is restored and validated against the compact catalog.

The manifest rename is the sole authority switch. Before it, the old primary
manifest joins the previous full catalog moved to a retained backup. After it,
the new primary manifest joins the compact primary catalog. The unchanged
snapshot can satisfy either manifest because the checkpoint state is unchanged.

## Post-publication verification

After the manifest switch, the active writer is closed while the topology guard
remains held. `TransactionalRestart::restore_segmented` reconstructs the compact
authority and replays any active extension. Its final sequence, source identity,
and state digest must match the live engine.

The active writer is then reopened and sequence continuity is checked. Only
after both operations succeed are the committer diagnostics advanced to the
compact catalog and the committer returned to `Ready`.

## Failure semantics

Configuration errors detected before publication do not alter the committer.
Authority mismatch and every catalog, manifest, reconstruction, or writer-
reopen failure are sticky and require restart.

At least two retained backups are mandatory. An interrupted catalog-first
publication must not evict the full catalog still referenced by the old
manifest. The same process must not repeatedly retry a failed transaction.

## Evidence

The segmented restart suite proves:

- `NotNeeded` for an already minimal two-entry catalog;
- two successful rotations followed by compaction from four descriptors to two;
- generation increment and exact checkpoint/active IDs;
- continued accepted-event commit on the active segment;
- primary restart through the compact catalog and active extension;
- independent retained restart through the previous four-entry catalog;
- preservation of every historical segment file; and
- manifest-publish-rename failure selecting the retained full catalog.

Version 0.9.16 adds the complete composed campaign described in
[`SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md`](SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md):

- process termination at all 16 catalog/manifest durability boundaries;
- returned failure at all 20 injectable catalog/manifest operations;
- retained complete authority before the manifest rename;
- compact authority after the manifest rename, including returned directory
  synchronization failures; and
- physical preservation of every segment in every case.

## Remaining gates

The composed logical crash and returned-failure campaign is complete. Physical
segment reclamation remains disabled. Version 0.9.17 adds the guarded read-only
dependency planner described in
[`SEGMENTED_RECLAMATION_PLAN.md`](SEGMENTED_RECLAMATION_PLAN.md); a later
single-candidate executor in version 0.9.18 revalidates, synchronizes the parent
directory, and proves restart afterward. Version 0.9.19 completes its logical
crash and returned-failure campaign. Version 0.9.20 adds bounded repeated
reclamation with an explicit policy contract. Runtime activation still requires
deployment policy values, lifecycle integration, and physical power-loss
evidence.

Portable runtime lifecycle integration and target-device physical power-loss
evidence remain required before non-zero portable rotation can be enabled.
