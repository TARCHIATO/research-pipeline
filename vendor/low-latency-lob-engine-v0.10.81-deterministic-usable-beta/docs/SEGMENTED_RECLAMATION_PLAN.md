# Segmented journal reclamation plan

## Scope

Version 0.9.17 adds a read-only, fail-closed planner for physical journal
segment reclamation. It observes the stable segmented topology while a ready
committer retains the ownership guard and active writer.

The planner does not unlink, rename, truncate, open for writing, synchronize,
or otherwise mutate any artifact. A successful result is an ephemeral
dependency report, not deletion authority.

## Bounded authority inventory

The planner examines the primary path and all 64 supported `.bak.N` positions
for both manifests and catalogs. Every present artifact must be a regular file
and decode completely. Every observed manifest must be segmented and must bind
cryptographically to at least one observed catalog.

The supplied primary manifest and catalog paths must be the exact authority
selected by the committer. The primary manifest must authorize the selected
catalog identity, and the selected active descriptor must match the guarded
writer and canonical segment layout.

A valid catalog that is not currently bound by an observed manifest remains
conservatively protective. This handles publication remnants without treating
filename suffixes as generations or deleting their dependencies prematurely.

## Canonical segment discovery

The journal base is normalized and its parent directory is scanned once.
Canonical segment names contain the exact base filename, `.segment.`, and 20
decimal digits. Every canonical entry must regenerate to the same normalized
layout path and be a regular non-symlink file.

Discovery is bounded to 65,536 canonical segment files. Directory errors,
unsafe canonical entries, duplicate IDs, or a catalog reference to an absent
segment fail the complete plan and expose no candidate records.

## Classification

Each observed canonical segment receives exactly one disposition:

- `SelectedAuthority`: referenced by the currently selected catalog;
- `RetainedAuthority`: referenced by another manifest-bound catalog;
- `ConservativeCatalog`: referenced only by a valid unbound catalog artifact;
- `Reclaimable`: absent from every decoded catalog artifact.

Selected protection has priority over retained protection, which has priority
over conservative protection. Each record includes its canonical path, observed
size, and total number of catalog references.

`Reclaimable` means only "unreferenced in this guarded observation." It does not
mean safe to delete later. A mutating executor must repeat the entire authority
and filesystem validation immediately before each deletion.

## Failure semantics

Configuration and committer failures distinguish an invalid invocation from an
unavailable topology owner. Primary mismatch, ambiguous authority artifacts,
directory scan errors, unsafe segment entries, missing referenced segments, and
the discovery limit are explicit fail-closed statuses.

Every failed result contains an empty segment vector and zero actionable
counts. Planning never makes the committer sticky because it performs no
authority transition or persistence mutation.

## Evidence

The planner suite proves:

- exact selected, retained, conservative, and unreferenced classification;
- cross-generation reference counts for compact and complete catalogs;
- deterministic idempotence under an unchanged guarded topology;
- preservation of all files, including unreferenced candidates;
- rejection of malformed and cryptographically unmatched retained artifacts;
- rejection of missing referenced segments and non-regular canonical entries;
  and
- rejection of a non-selected primary path.

## Remaining gates

Version 0.9.18 adds the isolated single-candidate executor described in
[`SEGMENTED_RECLAMATION_EXECUTOR.md`](SEGMENTED_RECLAMATION_EXECUTOR.md). Runtime
deletion remains disabled. Version 0.9.19 completes the executor's logical
process-crash and returned-failure campaign. Version 0.9.20 adds bounded
multi-candidate and policy evidence. Target-filesystem power-loss testing,
deployment policy values, lifecycle/observability integration, and portable
runtime adoption remain separate release gates.
