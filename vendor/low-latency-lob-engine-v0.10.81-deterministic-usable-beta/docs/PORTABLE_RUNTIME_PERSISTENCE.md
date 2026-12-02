# Portable runtime persistence

## Runtime contract

Version 0.8.0 activates complete snapshot format 3 and normalized-event journal
format 2 in `lob-live`, `lob-replay`, and the compatibility executable. The
backend is selected explicitly:

```ini
[persistence]
backend = portable_v3_v2
sync_mode = data
journal_path = /var/lib/lob-engine/events.journal
snapshot_path = /var/lib/lob-engine/book.snapshot
journal_rotate_bytes = 0
```

`legacy_lobevt1` remains available for existing deployments and is the default
for old configuration files. A configured path belongs to exactly one backend.
The runtime performs no format probing, conversion, dual writing, or fallback
from portable artifacts to legacy artifacts.

`sync_mode` is `none`, `data`, or `full`. `none` is intended for tests and
controlled replay. `data` is the normal durability policy. `full` additionally
requests metadata synchronization where the host supports it. The current
correctness-first writer commits and synchronizes one accepted normalized event
per batch.

## Startup matrix

With `engine.resume_state = true`, portable startup accepts:

| Artifacts | Result |
|---|---|
| no snapshot, no journal | fresh state and a new journal |
| journal only, beginning at global sequence 0 | replay the complete history |
| manifest v1, matching snapshot v3, and journal v2 | restore the bound snapshot and replay the journal extension |
| matching retained manifest/snapshot generation and journal | restore the authorized backup and replay |
| pre-manifest snapshot and complete journal from sequence 0 | ignore the snapshot and migrate by full journal replay |

Startup refuses a snapshot without its journal, a journal-only history whose
first global sequence is not zero, a source mismatch, a cut-over gap, committed
corruption, incompatible formats, exhausted sequence space, or artifacts when
`resume_state = false`. It also refuses a manifest without a snapshot, an
invalid manifest set, or any valid manifest for which no snapshot/journal-prefix
pair matches. An empty journal is valid and represents a fresh state.

The restart transaction acquires a shared journal lease, validates it twice,
replays into fresh engine and directory ownership, and exposes that ownership
only after digest, consistency, and exact directory-bijection checks pass. The
runtime then acquires the exclusive writer lease and continues at exactly the
next global journal sequence.

## Ingestion and publication ordering

Portable runtime ingestion uses `LobEngine::apply_with_commit`:

1. official book publications are staged;
2. the authoritative normalized event is applied;
3. an accepted event is committed to journal v2;
4. staged publications are released only after commit succeeds.

Commit failure discards staged publication, quarantines the in-memory state,
sets health and readiness to failure, and terminates ingestion. The UDP
publication worker runs in publication-only mode for this backend and never
opens or writes a legacy LOBEVT1 file.

## Checkpoints

Periodic checkpoints are triggered by newly committed normalized events, not by
the derived publication count. Shutdown writes a snapshot when at least one
committed global sequence exists. A checkpoint captures the pipeline's active
engine and stock directory, which keeps the boundary correct after a future
authorized state adoption. Snapshot publication retains the configured backup
count and uses the journal's last committed global sequence as its exact
cut-over. It then publishes `<snapshot_path>.manifest` as the authority switch.
Manifest format 1 binds the snapshot artifact SHA-256, the exact committed
journal byte-prefix SHA-256 and batch boundary, the authorized next sequence,
and the complete source identity. Manifest backups follow the same `.bak.N`
retention convention. Startup compares identities across primary and retained
backup candidates instead of trusting filename suffixes.

Journal-v2 rotation is not implemented in 0.8.5. Configuration therefore
rejects non-zero `journal_rotate_bytes` with `portable_v3_v2`. Rotation,
cross-segment continuity, group commit, real storage failures, and physical
power-loss certification remain Phase 5 work. Deterministic journal/snapshot
process-crash boundaries are covered in version 0.8.1, their returned-operation
failures in version 0.8.2, the manifest foundation in version 0.8.3, runtime
artifact binding in version 0.8.4, and manifest publication failures in version
0.8.5.

The segment catalog codec introduced in versions 0.8.6 and 0.8.7 is deliberately
inactive here. Non-zero `journal_rotate_bytes` remains a configuration error
even though versions 0.8.8 and 0.8.9 provide isolated crash-safe publication
evidence and version 0.9.0 defines manifest format 2. The active single-journal
restart path rejects segmented manifests. Version 0.9.1 provides isolated
catalog artifact validation and retained selection. Versions 0.9.2 and 0.9.3
provide isolated read-only scanning and ordered replay. Version 0.9.4 adds the
single-file shared read-lease primitive, and version 0.9.5 holds one verified
set across segmented validation and replay. Snapshot composition, writer
ownership handoff, and retention ordering are not integrated.

Version 0.9.6 provides snapshot/segmented-replay composition as an isolated
library entry point. The active runtime still rejects manifest format 2 because
startup candidate selection, exclusive writer handoff, sealing, publication,
and retention ordering are not yet composed.

Version 0.9.7 provides bounded retained manifest/snapshot/catalog selection as
another isolated library boundary. The active runtime deliberately does not
call it yet; exclusive writer handoff and the complete rotated checkpoint
publication transaction remain unresolved activation gates.

Version 0.9.8 adds the isolated topology-guarded handoff to an exclusive active
writer. At that version boundary, `PortableRuntimePersistence` does not consume
it because the segmented accepted-event committer, sealing, checkpoint
publication, and retention ownership are not implemented.

Version 0.9.9 adds that accepted-event committer as an isolated non-rotating
library component. `PortableRuntimePersistence` still does not consume it:
active-segment sealing, successor catalog publication, checkpoint/manifest
ordering, retention ownership, and their failure campaigns remain unresolved.

Version 0.9.10 adds isolated active sealing and durable empty-successor
preparation. The old catalog remains authoritative and successor commits are
blocked. Runtime adoption still waits for the crash-safe snapshot/catalog/
manifest authority switch and its returned-failure and process-crash campaigns.

Version 0.9.11 adds the isolated snapshot/catalog-first, manifest-last authority
switch and full post-publication reconstruction. Runtime adoption still waits
for the composed rotation crash/failure campaign, cleanup policy, and explicit
retention ownership.

Version 0.9.12 completes the composed logical process-crash and returned-
failure campaign. Runtime adoption still waits for lifecycle integration,
cleanup and retention ownership, and target-device physical power-loss tests.

Version 0.9.13 adds isolated topology-owned cleanup for the three publisher
temporary files and an empty canonical orphan successor. The portable runtime
does not invoke it yet. Runtime adoption still waits for lifecycle integration,
bounded retention deletion, and target-device physical power-loss tests.

Version 0.9.14 adds isolated backup pruning after a complete primary restart
proof, with cross-suffix dependency protection for retained manifests. The
portable runtime does not invoke it yet. Runtime adoption still waits for
lifecycle integration, journal catalog compaction/segment reclamation, and
target-device physical power-loss tests.

Version 0.9.15 adds isolated checkpoint-rooted catalog compaction with a
catalog-first, manifest-last authority switch and retained full-catalog
fallback. It deletes no segment and is not invoked by the portable runtime.
Version 0.9.16 completes the composed logical compaction crash/failure matrix.
Version 0.9.17 adds a disconnected read-only segment reclamation planner.
Version 0.9.18 adds a disconnected single-candidate POSIX executor with pre/post
restart proof. Version 0.9.19 completes its seven-boundary/seven-operation
logical failure campaign. Version 0.9.20 adds bounded repeated reclamation and
an explicit policy contract. Version 0.9.21 adds a non-destructive qualification
record and post-reboot verifier, but not a hardware arm mechanism. Runtime
adoption still waits for deployment policy values, lifecycle/observability
integration, and completed target-device power-loss tests.

## Operator migration rule

Do not point `portable_v3_v2` at a legacy journal or snapshot. Stop the legacy
runtime, preserve its artifacts, configure new empty paths, and begin the
portable stream from an operationally authorized feed boundary. Historical
conversion requires a separately specified and verified migration tool; it is
not a startup behavior.

Portable snapshots produced before version 0.8.4 have no runtime manifest. They are
never selected as restart authorities. A retained format-2 journal beginning at
global sequence zero can reconstruct the state and the next successful
checkpoint creates the first manifest. A truncated journal that depends on an
unbound snapshot cannot be migrated automatically.
