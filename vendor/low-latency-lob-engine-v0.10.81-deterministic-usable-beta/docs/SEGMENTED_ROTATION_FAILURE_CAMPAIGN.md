# Segmented rotation failure campaign

## Scope

Version 0.9.12 adds a composed failure campaign for the complete segmented
rotation transaction introduced through versions 0.9.10 and 0.9.11. It does
not change production persistence behavior or activate runtime rotation.

The campaign forces assertions to remain active in Release builds and creates
a fresh retained old authority for every case. Each case prepares a sealed
segment and empty successor, then injects exactly one abrupt process exit or
one returned persistence-operation failure while publishing the replacement
snapshot, catalog, and manifest.

## Process-crash matrix

Twenty-four abrupt-exit boundaries are covered:

- eight snapshot boundaries from temporary write through directory sync;
- eight catalog boundaries from temporary write through directory sync; and
- eight manifest boundaries from temporary write through directory sync.

Every exit before `ManifestPublished` must restore the old manifest authority.
Depending on how far snapshot and catalog publication progressed, that old
manifest joins either their primaries or their retained backups by exact
sequence, source, and artifact digest. Exits at `ManifestPublished` and
`ManifestDirectorySynced` restore the new authority and its empty successor.

## Returned-failure matrix

Thirty operation failures are covered: temporary write/sync/close, backup
rotation/copy/sync/close, publish rename, and directory sync/close for each of
snapshot, catalog, and manifest.

Snapshot and catalog failures always leave the old manifest authoritative.
Manifest failures before publish rename also restore the old authority.
Directory sync or close failures occur after the manifest rename is visible;
restart therefore validates and selects the new authority instead of trusting
the failed return value.

## Required postcondition

After each of the 54 injected cases, `SegmentedRuntimeHandoff` must select one
complete cryptographically coherent generation. The reconstructed engine must
end at global sequence 103 with the expected order state. Old-authority cases
own segment 8 with checkpoint 100; new-authority cases own the empty segment 9
with checkpoint 103. Mixed-generation startup and partial state exposure are
never accepted.

Temporary files and empty orphan successors are removed only after the restart
postcondition is proven. This keeps cleanup outside the authority decision.

## Remaining activation gates

The composed logical crash and returned-failure matrix is complete. Version
0.9.13 adds the isolated topology-owned cleanup policy. Physical power-loss
testing on the target filesystem/device and explicit runtime lifecycle
integration remain required. Version 0.9.14 adds retained-backup pruning;
catalog compaction and journal-segment reclamation remain open before non-zero
portable rotation can be enabled.
