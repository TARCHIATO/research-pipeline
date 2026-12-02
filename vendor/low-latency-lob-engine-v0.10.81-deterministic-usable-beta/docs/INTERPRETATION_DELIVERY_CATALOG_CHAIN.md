# Interpretation Delivery Catalog Chain Format 1

## Status and scope

Version 0.10.59 introduces a pure, bounded binary format for describing an
ordered chain of immutable interpretation-delivery catalog epochs plus one
active catalog. The codec performs no filesystem I/O and is not selected by
the runtime in this version.

The format is a prerequisite for retaining complete historical delivery
output after a format-1 segment catalog reaches its descriptor capacity. It
does not delete, compact, rename, migrate, or rewrite any existing catalog or
segment.

## Model

A chain contains:

- a non-zero chain generation;
- zero or more sealed epoch descriptors;
- exactly one active epoch descriptor embedded in the header; and
- a SHA-256 footer covering every preceding byte of the artifact.

Each sealed epoch binds an epoch index, a contiguous global segment range, a
non-zero catalog generation, the digest of that catalog artifact, and the
digest of the preceding catalog. The active epoch carries the same identity
and range information but remains eligible to receive new segment
descriptors.

Catalog bytes and segment bytes remain separate immutable artifacts. A chain
digest identifies this manifest only; it does not replace verification of the
referenced catalog and segment artifacts.

## Binary layout

All integers use unsigned little-endian encoding.

| Region | Size | Contents |
| --- | ---: | --- |
| Header | 144 bytes | Magic `LOBDCHN1`, format/version sizes, total bytes, chain generation, sealed-epoch count, active epoch identity and range, active catalog generation and digests, reserved zero bytes |
| Sealed epoch descriptors | 96 bytes each | Epoch index, first global segment index, segment count, catalog generation, catalog digest, previous-catalog digest |
| Footer | 32 bytes | SHA-256 of the header and all descriptors |

Format 1 is deterministic: the same logical chain produces the same bytes and
artifact digest. Non-zero reserved bytes, unsupported sizes or versions,
trailing bytes, truncation, and digest mismatches are rejected.

## Structural invariants

The codec accepts a chain only when all of the following hold:

- chain and catalog generations are non-zero;
- catalog digests are non-zero;
- sealed epoch indices are exactly `0..N-1`;
- the active epoch index is exactly `N`;
- segment ranges start at zero, are non-empty, and are contiguous without
  overflow;
- the first sealed epoch has a zero previous-catalog digest;
- every later epoch names the immediately preceding catalog digest;
- the active epoch names the final sealed catalog digest, or zero when no
  sealed epoch exists; and
- configured epoch-count, total-segment, and encoded-byte limits are obeyed.

The default bounds are 4,096 sealed epochs, 2^32 total segments, and one MiB
of encoded chain data. Decode validates byte and descriptor limits before
allocating descriptor storage.

## Failure posture

Decode is fail-closed and distinguishes truncation, unsupported formats,
invalid structure, configured limit violations, range-continuity violations,
digest-chain violations, artifact-digest mismatches, and trailing bytes.
Allocation failure is reported as a limit violation. Encoding refuses any
object that violates the same invariants.

The tests exercise deterministic round trips, the active-only initial state,
every possible truncation, one-bit corruption at every byte position,
unsupported and trailing data, invariant violations, and all resource limits.

## Activation boundary

Version 0.10.59 deliberately does not provide:

- a chain filesystem publisher or authority selector;
- an epoch-seal transaction;
- cross-artifact verification of referenced catalogs and segments;
- startup migration from a standalone format-1 catalog;
- crash-boundary qualification for chain publication; or
- runtime configuration that enables chained catalogs.

Version 0.10.60 adds the first of these deferred layers: a pure cross-catalog
verifier. It recomputes every canonical catalog digest, binds catalog
generations and ranges to the chain, requires sealed versus active epoch
states, checks segment-digest and source-sequence continuity across catalog
boundaries, and applies a global byte bound. It still performs no filesystem
I/O and does not activate the chain.

Version 0.10.61 adds exact read-only segment-file verification after the
artifact graph passes. Every segment is scanned, hashed before and after the
scan, reconstructed as a descriptor, and compared with its catalog entry. The
operation is intended for a quiescent boundary: an active file that has grown
beyond its descriptor fails as a mismatch instead of being accepted by the
append-prefix rule used by the existing live authority selector.

Version 0.10.62 adds atomic retained-file publication and bounded identity
restoration for the chain artifact. The publication protocol synchronizes its
temporary file, retained predecessor, atomic rename, and parent directory, but
is not yet selected by runtime startup.

Version 0.10.63 qualifies chain publication at eight abrupt-exit boundaries
and ten returned I/O failures. Every case proves deterministic old-or-new
primary visibility and convergence through a later successful generation.

Version 0.10.64 adds read-only primary authority selection. It restores
deterministically named epoch catalogs, verifies the complete graph and sealed
history exactly, and applies the existing append-prefix rule only to the final
active segment. Retained backups are never promoted implicitly.

Version 0.10.65 qualifies those catalog names with both epoch and catalog
generation. This copy-on-write correction lets the old active catalog, its
sealed replacement, and the next active catalog coexist until the chain is
atomically switched; no authoritative artifact must be overwritten in place.

Version 0.10.66 adds a pure deterministic transition planner. It requires the
active catalog to be at capacity, seals the observed active descriptor into a
new catalog generation, creates a one-segment next active catalog, advances
the chain, computes every canonical identity, and verifies the complete
proposed graph without filesystem mutation.

Version 0.10.67 adds the exclusive epoch-seal transaction. It durably prepares
the empty successor and both generation-qualified catalogs, verifies that
prepared graph, publishes the chain last as the sole authority switch, and
then reselects exact final authority. Conflicting pre-existing artifacts fail
closed without changing the chain.

Version 0.10.69 adds the complementary pure plan for ordinary rotations inside
an epoch. Because generation-qualified active catalogs are immutable, every
such rotation must publish a new catalog generation and advance the chain;
the standalone in-place catalog rotation cannot be reused in chain mode.

The remaining implementation order is the restart and crash campaign, then
explicit runtime opt-in. Until those steps are complete, the existing
format-1 catalog remains the only runtime authority.
