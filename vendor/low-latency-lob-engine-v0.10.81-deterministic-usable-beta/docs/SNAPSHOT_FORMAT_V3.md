# Complete snapshot format 3

## Scope and compatibility

Format 3 is the portable complete-state checkpoint format exposed by
`core::CompleteSnapshotFile`. It persists every authoritative reconstruction
component represented by the engine and the complete stock-locate directory.

The format-3 reader accepts format 3 only. Legacy format 2 remains behind
`core::BookSnapshotFile`; no implicit upgrade or fallback is performed. The
explicit `portable_v3_v2` runtime backend integrates format 3 with journal
format 2. Legacy snapshot format 2 remains isolated behind the legacy backend.
Version 0.8.4 exports the already-verified snapshot artifact digest as checkpoint
identity and binds it through persistence manifest format 1. Snapshot validity
alone no longer authorizes a runtime snapshot-plus-journal restart.

All integers are unsigned little-endian values unless stated otherwise. The
file contains a fixed 130-byte header followed by a self-framed record stream.

## Header

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | Magic: `LOBSNP3` followed by one zero byte |
| 8 | 4 | Format version: `3` |
| 12 | 4 | Header size: `130` |
| 16 | 8 | Journal sequence represented by the checkpoint |
| 24 | 8 | Record count |
| 32 | 8 | Payload byte count |
| 40 | 4 | Logical state-digest schema version |
| 44 | 1 | Final engine validity (`Valid` or `Closed`) |
| 45 | 1 | Flags; bit 0 indicates a source identity |
| 46 | 2 | Reserved; must be zero |
| 48 | 32 | SHA-256 logical engine state digest |
| 80 | 18 | Fixed source identity slot; zero-filled when absent |
| 98 | 32 | SHA-256 artifact digest |
| 130 | variable | Record payload |

The source identity slot uses the portable binary representation of venue,
channel and ten-byte session. When retained stamped events are present, they
must all have the same source identity and it must match this header field.

## Integrity boundaries

The artifact SHA-256 covers header bytes `[0, 98)` followed by the entire
payload. It therefore binds the journal sequence, sizes, record count, digest
schema, validity, source metadata, logical state digest, and every record byte.
The artifact digest field itself is excluded from that calculation.

The logical state digest is recomputed after restoration and must match the
header exactly. This second check verifies canonical reconstructed engine state,
including order FIFO and auxiliary state, independently of file framing.

SHA-256 provides strong accidental-corruption and artifact-identity detection;
it is not authentication. A hostile writer that can replace the artifact can
also recompute both digests. Artifact authenticity requires a separately
managed keyed MAC or digital signature.

## Canonical record order

The payload contains self-framed records in this order:

1. instruments in internal-instrument ID order;
2. active orders in price-ladder and FIFO traversal order;
3. stock-directory entries in internal-instrument ID order;
4. per-instrument auxiliary stamped events in fixed field order;
5. market-wide auxiliary stamped events in fixed field order;
6. participant positions sorted by `(instrument, MPID)`;
7. match-registry entries sorted by match ID.

Each record is encoded as `kind + payload_size + payload` by the portable
snapshot record codec. Unknown kinds, malformed fields, duplicate state,
oversized records, truncation, and trailing bytes are rejected.

The directory and engine must form an exact dense bijection by internal ID,
ticker, round lot, and trading state. Snapshot writing refuses inconsistent
input rather than publishing a partial representation.

## Publication and restoration

On POSIX systems, publication writes the complete artifact to `<path>.tmp`,
syncs and closes that file, rotates the configured retained backups, copies and
syncs the previous primary as `.bak.1`, atomically renames the temporary
artifact to the requested path, and syncs the parent directory. A failure is
reported if any required durability operation fails. Version 0.8.1 validates
these boundaries with deterministic process-crash campaigns documented in
[`PROCESS_CRASH_EVIDENCE.md`](PROCESS_CRASH_EVIDENCE.md).
Deterministic write, sync, backup, rename, and close failures are covered in
[`PERSISTENCE_IO_FAILURE_EVIDENCE.md`](PERSISTENCE_IO_FAILURE_EVIDENCE.md).

Restoration checks the configured maximum file size before allocating state,
then validates the header, exact file length, artifact digest, record count,
record framing, capacities, source identity, directory bijection, engine
consistency, and logical state digest. It builds a fresh `LobEngine` and
`StockDirectory`; callers receive their ownership only after every check passes.
The caller's existing state is never partially mutated.

Restore limits independently bound active orders, participant positions,
matches, and total file bytes. A zero participant or match limit selects the
active-order capacity for that category.
