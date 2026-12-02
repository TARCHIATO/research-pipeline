# Segmented compaction failure campaign

## Scope

Version 0.9.16 composes the catalog and manifest retained-file publishers under
the checkpoint-rooted compaction transaction introduced in version 0.9.15. The
campaign verifies process termination at every durable boundary and one-shot
returned failure for every injectable persistence operation.

No production runtime path is enabled and no journal segment is deleted.

## Authority rule

The existing manifest rename remains the sole authority switch:

- before `ManifestPublished`, the primary old manifest must resolve to the
  retained complete catalog;
- at and after `ManifestPublished`, the new manifest must resolve to the compact
  primary catalog; and
- a returned directory-sync or directory-close failure after the manifest
  rename reports failure to the caller even though restart selects the new
  compact authority.

This distinction prevents a returned durability error from being mistaken for
proof that the old authority is still selected.

## Process-crash matrix

Each case creates an independently restartable three-entry authority, forks a
child that starts compaction, and terminates that child at exactly one reached
boundary. The parent then acquires the topology guard and performs a complete
segmented restart over primary and retained candidates.

The 16 boundaries cover temporary write, temporary sync, temporary close,
backup rotation, previous-artifact copy, backup sync, publish rename, and parent
directory sync for both the catalog and the manifest.

## Returned-failure matrix

The 20 returned-failure cases cover the same two publishers plus injectable
backup close and parent-directory close operations. Every operation is proven
to trigger exactly once, compaction returns the publisher-specific sticky
failure status, and a fresh restart independently determines the selected
authority.

## Restart invariants

Every crash and returned-failure case proves:

- successful guarded restart rather than selection by filename suffix;
- journal sequence 103 and exact reconstructed order quantities;
- active segment 9 and catalog generation 11 before the authority switch;
- active segment 9 and compact generation 12 after the authority switch;
- three descriptors for retained complete authority or two for compact
  authority; and
- continued physical existence of segments 7, 8, and 9.

## Remaining gates

This campaign closes the composed logical crash/failure gate for isolated
catalog compaction. It does not prove physical power-loss behavior on a target
filesystem or authorize journal-segment reclamation.

Version 0.9.17 supplies the guarded read-only dependency analysis over every
primary and retained manifest/catalog pair. Fail-closed deletion ordering,
parent-directory synchronization, and full post-reclamation restart evidence
remain open. Runtime lifecycle integration and target-device power-loss testing
remain separate activation gates.
