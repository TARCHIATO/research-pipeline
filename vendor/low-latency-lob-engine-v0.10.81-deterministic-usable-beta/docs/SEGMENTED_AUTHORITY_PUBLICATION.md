# Segmented rotation authority publication

## Scope

Version 0.9.11 adds the authority switch that completes a prepared rotation.
It publishes a complete snapshot and the prepared catalog before publishing a
manifest that cryptographically binds both. The manifest rename is the only
logical authority switch.

This remains an isolated library path. Portable runtime rotation is still
rejected and retention deletion is not performed. Version 0.9.12 supplies the
exhaustive composed crash and returned-failure campaign.

## Preconditions

Publication requires a committer in `RotationPrepared`, a valid proposed
catalog, an exclusively owned empty successor, and the exact next global
sequence. The proposed penultimate descriptor must be the non-empty sealed
checkpoint ending at `next_sequence - 1`; the final descriptor must be the
owned empty active successor.

Snapshot, catalog, and manifest paths must be distinct from each other, every
segment path, and the topology guard. At least two retained generations are
mandatory so the previous manifest can still join its exact previous snapshot
and catalog if publication stops before the authority switch.

## Publication order

While the topology guard remains held, publication performs:

1. atomic retained snapshot publication at the sealed checkpoint sequence;
2. fixed-memory snapshot identity inspection;
3. atomic retained publication of the prepared catalog generation;
4. catalog identity restoration and exact digest comparison;
5. construction of a segmented manifest binding the snapshot digest, sealed
   checkpoint metadata, catalog generation, checkpoint segment ID, and catalog
   digest;
6. manifest validation against the catalog;
7. atomic retained manifest publication as the authority switch; and
8. manifest restoration and exact comparison.

The successor accepts no events during these steps.

## Post-publication verification

After the manifest is durable, the empty successor writer is closed while the
topology guard stays held. `TransactionalRestart::restore_segmented` then fully
restores the newly published snapshot/catalog/manifest authority and verifies
all sealed segments, the empty successor, source identity, sequence cut, engine
consistency, directory consistency, and final state digest.

Only after that independent reconstruction matches the live state is the
successor writer reopened and the committer returned to `Ready`. The selected
authority diagnostics are advanced to the new generation, allowing a later
rotation to build from the new catalog rather than the startup catalog.

## Failure semantics

Configuration errors detected before publication leave the prepared committer
unchanged. Any snapshot, catalog, manifest, reconstruction, or successor-reopen
failure is sticky and requires process restart. The same process must not retry
the transaction repeatedly because repeated backup rotation could evict the
older artifacts still referenced by the old manifest.

Before the manifest switch, the old primary manifest joins the retained old
snapshot and catalog. After the switch, the new primary manifest joins the new
primary artifacts. A returned failure after a rename or directory-sync boundary
is intentionally treated as uncertain and forces restart selection rather than
guessing which generation is durable.

## Evidence and remaining gates

The segmented restart suite proves successful publish, full reconstructed-state
verification, resumed append on the successor, and restart through the new
authority. It also injects failure at the manifest publish rename and proves
fallback to the exact old snapshot/catalog backups. Existing artifact-level
campaigns cover every snapshot, catalog, and manifest write boundary.

Version 0.9.12 completes the composed process-crash and returned-failure matrix
across the whole rotation transaction. See
[`SEGMENTED_ROTATION_FAILURE_CAMPAIGN.md`](SEGMENTED_ROTATION_FAILURE_CAMPAIGN.md).
Version 0.9.13 adds the isolated guarded cleanup policy described in
[`SEGMENTED_ARTIFACT_CLEANUP.md`](SEGMENTED_ARTIFACT_CLEANUP.md).
Version 0.9.14 adds restart-gated retained-backup pruning described in
[`SEGMENTED_RETENTION_PRUNING.md`](SEGMENTED_RETENTION_PRUNING.md).
Version 0.9.15 adds checkpoint-rooted catalog compaction described in
[`SEGMENTED_CATALOG_COMPACTION.md`](SEGMENTED_CATALOG_COMPACTION.md). Physical
Version 0.9.16 completes its composed logical failure campaign; see
[`SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md`](SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md).
Physical power-loss evidence, runtime adoption, and journal-segment reclamation
remain disabled.
Version 0.9.17 adds read-only dependency planning without authorizing deletion;
see [`SEGMENTED_RECLAMATION_PLAN.md`](SEGMENTED_RECLAMATION_PLAN.md).
Version 0.9.18 adds a disconnected single-candidate executor with restart proof
on both sides of locked unlink; see
[`SEGMENTED_RECLAMATION_EXECUTOR.md`](SEGMENTED_RECLAMATION_EXECUTOR.md).
Version 0.9.19 completes its logical crash and returned-failure campaign; see
[`SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md`](SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md).
Version 0.9.20 adds the disconnected bounded policy described in
[`SEGMENTED_RECLAMATION_POLICY.md`](SEGMENTED_RECLAMATION_POLICY.md).
