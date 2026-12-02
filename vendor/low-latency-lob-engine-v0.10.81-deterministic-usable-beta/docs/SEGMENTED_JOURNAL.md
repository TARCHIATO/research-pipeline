# Segmented journal scanning and replay

## Scope

Version 0.9.2 adds an isolated read-only metadata scanner. Version 0.9.3 adds
ordered batch replay surrounded by complete validation passes. Neither version
acquires a stable multi-file lease, repairs a tail, seals a segment, deletes
history, rotates the writer, or enters the portable runtime.

Version 0.9.4 adds the single-file `JournalFileReadLease` primitive needed by a
future lease set. The segmented scanner intentionally remains unchanged in this
lot: it still opens paths independently for each pass and therefore does not
claim stable topology ownership.

Version 0.9.5 resolves all canonical paths, acquires every shared read lease in
catalog order, rejects repeated device/inode identities, and performs every
scan through those held descriptors. It does not repair a tail, seal or delete
a segment, rotate the writer, compose snapshot recovery, or enter the portable
runtime.

Version 0.9.6 adds an isolated transactional composition API. It restores a
manifest-bound snapshot into private engine and directory objects, revalidates
the caller-selected catalog identity, skips journal history through the exact
checkpoint sequence, and applies only the contiguous extension while the lease
set is held. No state is returned after visitor, transition, directory, source,
cut-over, or final consistency failure.

Version 0.9.7 adds bounded primary/retained authority selection around that
composition API. Snapshot identity is inspected in fixed memory, catalog
identities are restored once, and only exact manifest-bound triplets can enter
private reconstruction. See
[`SEGMENTED_RESTART_AUTHORITY.md`](SEGMENTED_RESTART_AUTHORITY.md).

Version 0.9.8 holds a deterministic topology guard across retained selection,
private replay, lease release, and exclusive active-writer acquisition. The
writer sequence is checked against the restored cut before ownership is exposed.
See [`SEGMENTED_RUNTIME_HANDOFF.md`](SEGMENTED_RUNTIME_HANDOFF.md).

Version 0.9.9 owns that handoff in a non-rotating accepted-event committer. It
continues the exact global sequence and preserves durable append before official
publication with sticky failure and engine quarantine. See
[`SEGMENTED_EVENT_COMMITTER.md`](SEGMENTED_EVENT_COMMITTER.md).

Version 0.9.10 prepares rotation without changing authority: the exact active
contents become a sealed descriptor, an empty successor is synchronized, and
commits remain blocked. See
[`SEGMENTED_ROTATION_PREPARATION.md`](SEGMENTED_ROTATION_PREPARATION.md).

Version 0.9.11 publishes the retained snapshot and catalog before the binding
manifest, reconstructs the new authority, and only then resumes commits on the
successor. See
[`SEGMENTED_AUTHORITY_PUBLICATION.md`](SEGMENTED_AUTHORITY_PUBLICATION.md).

Version 0.9.12 proves that composition at all 24 abrupt-exit boundaries and 30
returned-operation failures. See
[`SEGMENTED_ROTATION_FAILURE_CAMPAIGN.md`](SEGMENTED_ROTATION_FAILURE_CAMPAIGN.md).

Version 0.9.13 adds guarded cleanup of unpublished publisher temporary files
and only the empty canonical successor outside the selected catalog. See
[`SEGMENTED_ARTIFACT_CLEANUP.md`](SEGMENTED_ARTIFACT_CLEANUP.md).

Version 0.9.14 prunes excess retained authority artifacts only after fully
reconstructing the primary authority. Cross-suffix dependencies of kept
manifests remain protected. See
[`SEGMENTED_RETENTION_PRUNING.md`](SEGMENTED_RETENTION_PRUNING.md).

Version 0.9.15 publishes a checkpoint-rooted compact catalog and binding
manifest without deleting historical segments. See
[`SEGMENTED_CATALOG_COMPACTION.md`](SEGMENTED_CATALOG_COMPACTION.md).
Version 0.9.16 proves its complete logical crash/returned-failure matrix; see
[`SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md`](SEGMENTED_COMPACTION_FAILURE_CAMPAIGN.md).
Version 0.9.17 classifies canonical segment dependencies without mutation; see
[`SEGMENTED_RECLAMATION_PLAN.md`](SEGMENTED_RECLAMATION_PLAN.md).
Version 0.9.18 adds isolated deletion of one unreferenced segment with complete
pre/post restart proof; see
[`SEGMENTED_RECLAMATION_EXECUTOR.md`](SEGMENTED_RECLAMATION_EXECUTOR.md).
Version 0.9.19 proves its logical crash and returned-failure matrix; see
[`SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md`](SEGMENTED_RECLAMATION_FAILURE_CAMPAIGN.md).
Version 0.9.20 adds bounded repeated execution and candidate retention; see
[`SEGMENTED_RECLAMATION_POLICY.md`](SEGMENTED_RECLAMATION_POLICY.md).
Version 0.9.21 adds a non-destructive power-loss experiment record and verifier;
see
[`STORAGE_POWER_LOSS_QUALIFICATION.md`](STORAGE_POWER_LOSS_QUALIFICATION.md).

Segment paths derive from an operator-configured base and authorized catalog ID
as `<base>.segment.<20-digit unsigned ID>`. Paths are not serialized from feed
or catalog data. Empty, embedded-null, and paths above 4096 bytes are rejected.

## Metadata validation

The scanner canonically re-encodes the catalog, recomputes its complete artifact
SHA-256, and revalidates manifest format 2 before opening a segment. It requires:

- every sealed file to match descriptor bytes, event count, sequence range,
  source identity, and committed-content SHA-256 exactly;
- the final active file to match the descriptor's exact committed prefix;
- only that active file to contain a contiguous extension after the catalog;
- global source and journal-sequence continuity across every non-empty file;
- aggregate bytes and events to remain bounded;
- every file to be regular, fully committed, and valid journal format 2.

An empty final active descriptor may later contain an extension beginning
immediately after the previous sealed segment. An incomplete active tail is
reported as invalid and is never repaired by this API.

## Ordered replay

Replay first validates the complete topology without invoking the visitor. It
then visits batches in catalog and file order, comparing every replay scan with
its validated observation. A final complete metadata pass must remain identical.
Visitor refusal produces `VisitorRejected`; any observed file change produces
`ChangedDuringReplay`. Callers must apply events only to private disposable
state and expose it only after successful return.

All cooperating writers use the conflicting exclusive `flock`, so none can
open a segment between the baseline, replay, and final pass. Path replacement
does not retarget an already-open descriptor. A repeated inode under different
segment IDs is rejected before validation.

POSIX `flock` is advisory. The final pass still detects tested direct appends
that ignore the ownership protocol, but no finite final scan can exclude a
hostile write occurring after that scan. Operational activation therefore also
requires controlled file permissions and composition with runtime ownership.

## Remaining activation work

Version 0.9.19 completes deterministic logical failure evidence for the
single-candidate executor. Version 0.9.20 completes bounded repeated and policy
evidence. Version 0.9.21 prepares read-only post-reboot verification but does not
arm a destructive experiment. Completed physical evidence, deployment policy
values, lifecycle integration, and runtime adoption remain open.
