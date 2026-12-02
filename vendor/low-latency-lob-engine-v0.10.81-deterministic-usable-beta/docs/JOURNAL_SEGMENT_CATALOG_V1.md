# Journal segment catalog format 1

## Scope

Version 0.8.6 defines the portable in-memory model and canonical codec for a
future journal segment catalog. Version 0.8.7 adds exhaustive local evidence for
corruption, truncation, structural invariants, continuity, and configured
limits. Version 0.8.8 adds an isolated retained-file publisher and bounded file
restore. None of these versions rotates the active journal, changes runtime
paths, or relaxes the portable runtime's rotation rejection.

The catalog identifies an ordered retained window of immutable sealed segments
and at most one final active segment. SHA-256 provides content identity and
accidental-corruption detection, not keyed authenticity.

## Canonical envelope

All integers are unsigned little-endian. Total bytes are
`48 + segment_count * 136 + 32`.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | `LOBSEG1\0` magic |
| 8 | 4 | format version, `1` |
| 12 | 4 | header size, `48` |
| 16 | 8 | total catalog bytes |
| 24 | 8 | catalog generation |
| 32 | 4 | segment count |
| 36 | 4 | descriptor size, `136` |
| 40 | 8 | zero reserved bytes |

The final 32 bytes are SHA-256 of the complete header and descriptor stream.
Trailing bytes are forbidden.

## Segment descriptor

| Relative offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | monotonic segment ID |
| 8 | 1 | state: sealed `1` or active `2` |
| 9 | 1 | bit 0: segment contains events |
| 10 | 6 | zero reserved bytes |
| 16 | 8 | committed journal bytes |
| 24 | 8 | event count |
| 32 | 8 | first global journal sequence, or zero when empty |
| 40 | 8 | last global journal sequence, or zero when empty |
| 48 | 18 | complete source identity, or zero when empty |
| 66 | 6 | zero reserved bytes |
| 72 | 32 | SHA-256 of the exact committed segment bytes |
| 104 | 32 | predecessor segment content SHA-256 |

## Invariants

- the catalog is non-empty and bounded before allocation;
- segment IDs are exactly contiguous without overflow;
- only the final descriptor may be active;
- a sealed segment is non-empty;
- event count exactly defines the inclusive global sequence range;
- non-empty ranges are contiguous across segments without overflow;
- one complete source identity is stable across every non-empty segment;
- each descriptor links to the preceding retained content digest;
- segment zero has a zero predecessor; a retained window beginning later has a
  non-zero predecessor anchor;
- only the final active segment may be empty, with zero bytes, absent sequence
  and source, and the canonical SHA-256 of empty content.

The predecessor anchor allows future retention to preserve a cryptographic link
to the removed history. It does not prove that removed bytes remain available.
An external checkpoint authority must eventually bind the selected catalog
generation and digest before retention can delete recovery data safely.

## Evidence and remaining work

Version 0.8.7 tests every truncation and single-byte corruption, valid retained
and empty-active catalogs, invalid state placement, ID/range/source/digest
continuity, and segment/byte limits.

Version 0.8.8 writes canonical bytes to `<path>.tmp`, synchronizes and closes
that file, rotates at most 64 retained generations, copies and synchronizes the
previous primary as `<path>.bak.1`, atomically renames the temporary over the
primary, and synchronizes the parent directory. Restore rejects an artifact
larger than its configured byte limit before allocation. Production callers do
not install the deterministic boundary observer.

Still open are abrupt-exit and returned-I/O-failure campaigns for publication,
binding from the persistence manifest, segmented scanning and replay,
active-segment sealing, retention safety, and runtime rotation.

Version 0.8.9 closes the deterministic publication campaign. Forked processes
exit at all eight observable boundaries, and returned failures cover all ten
write, sync, close, copy, rotation-rename, publish-rename, and directory
operations. Before primary rename, generation 1 remains visible; after rename,
generation 2 is visible even when directory durability reports failure. Every
case then publishes and restores generation 3 and removes a stale temporary.

Physical storage faults, power-loss evidence, persistence-manifest binding,
segmented scanning and replay, active-segment sealing, retention safety, and
runtime rotation remain open.

Version 0.9.0 defines the format 2 manifest fields needed to name one catalog
generation, one catalog artifact digest, and the segment containing the
checkpoint. Semantic catalog validation and runtime selection remain inactive.

Version 0.9.1 validates the complete catalog artifact SHA-256 and every
checkpoint descriptor field against that manifest. A bounded selector can find
the exact authorized retained generation while ignoring valid but unrelated
candidates. The result is still isolated from runtime replay.

Version 0.9.2 validates the files named by that catalog through a deterministic
path layout. Version 0.9.3 visits their batches in order between complete
unchanged-topology checks. Versions 0.9.4 and 0.9.5 add shared descriptor
ownership and compose it into one ordered all-segment lease set with duplicate
inode rejection. Versions 0.9.6 through 0.9.11 compose retained restart,
writer ownership, accepted-event commits, rotation preparation, and isolated
authority publication. Runtime adoption and retention deletion remain open.

Versions 0.9.12 through 0.9.14 add composed rotation-failure evidence, guarded
temporary/orphan cleanup, and restart-gated retained-backup pruning. Catalog
compaction and journal-segment reclamation remain open.

Version 0.9.15 publishes a compact checkpoint-rooted catalog and switches its
binding manifest last. The retained complete catalog remains restartable and no
segment file is deleted.
Version 0.9.16 proves catalog/manifest composition at every logical crash
boundary and returned persistence failure. Physical reclamation remains
forbidden.
