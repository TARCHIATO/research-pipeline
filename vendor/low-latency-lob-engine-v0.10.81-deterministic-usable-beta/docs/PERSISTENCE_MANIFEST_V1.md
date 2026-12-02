# Persistence manifest format 1

Format 1 remains the exact 160-byte authority written by the single-journal
runtime. Version 0.9.0 adds a separate backward-compatible format 2 envelope for
future segmented authority; it does not alter any format 1 byte or invariant.

## Purpose

Version 0.8.3 defines the isolated codec and atomic publisher. Version 0.8.4
introduces the resulting durable authority record into the portable runtime.
A valid snapshot and a valid journal are no longer assumed to belong together.
The manifest binds one snapshot generation to the exact committed journal
prefix at its cut-over and to the complete feed identity that produced both.

The manifest path is derived as `<snapshot_path>.manifest`. Retained manifests
use `.bak.N`, matching the snapshot retention convention. Paths are operational
configuration and are deliberately not serialized into the identity record.

## Canonical layout

All integers use canonical little-endian encoding. The file is exactly 160
bytes and has no variable-length fields.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | `LOBMNF1\0` magic |
| 8 | 4 | format version, `1` |
| 12 | 4 | total file size, `160` |
| 16 | 8 | snapshot journal sequence |
| 24 | 8 | authorized next journal sequence |
| 32 | 8 | committed journal-prefix bytes |
| 40 | 18 | feed, channel, session, and trading-day identity |
| 58 | 6 | zero reserved bytes |
| 64 | 32 | snapshot artifact SHA-256 |
| 96 | 32 | committed journal-prefix SHA-256 |
| 128 | 32 | SHA-256 of bytes `[0, 128)` |

The next sequence must equal the snapshot sequence plus one. A maximum snapshot
sequence and a zero-byte journal prefix are not representable authorities.
Unknown versions, non-zero reserved bytes, invalid relationships, truncation,
trailing bytes, or any digest mismatch fail closed.

## Checkpoint transaction

The owner thread validates and hashes the complete committed journal, publishes
snapshot v3, and then publishes the manifest. Both snapshot and manifest use a
synced temporary file, retained backup copy, atomic rename, and parent-directory
sync. The manifest is published last and is therefore the authority switch.

During the interval between the two publications, the previous manifest still
binds the previous snapshot, which snapshot publication retained as `.bak.1`.
Startup searches primary and first-backup candidates by cryptographic identity;
it does not trust matching filename suffixes.

## Restart validation

Under the shared journal lease, restart requires all of the following:

- the snapshot sequence and artifact digest equal the manifest;
- snapshot, journal, and manifest source identities agree exactly;
- the manifest byte offset is an exact committed batch boundary;
- the batch ending at that boundary ends at the snapshot sequence;
- SHA-256 of that exact journal prefix equals the manifest;
- the journal may only extend contiguously after the bound prefix;
- replay and the second unchanged-journal scan retain all existing checks.

A pre-0.8.4 snapshot without a runtime manifest is never trusted. If its journal is a
complete history beginning at global sequence zero, startup safely ignores the
snapshot and reconstructs from the journal. Otherwise startup refuses recovery.
A manifest without any snapshot, or any persistence artifact without its
journal, is an incomplete artifact set.

## Deterministic publication-failure evidence

Version 0.8.5 covers eight abrupt process exits after temporary write, temporary
sync, temporary close, backup rotation, previous-primary copy, backup sync,
publication rename, and directory sync. It also covers ten returned failures by
adding temporary and backup close plus directory close to the corresponding
write, sync, copy, and rename operations.

Every pre-rename case restarts through the old manifest and retained snapshot,
then replays the journal extension. Every post-rename case validates the new
manifest and primary snapshot. All cases publish a later normal checkpoint and
remove stale temporary state. The observer remains default-null and unavailable
through runtime configuration.

## Remaining evidence

The format, logical restart matrix, process exits, and returned-operation
failures are deterministic local evidence. Physical power-loss testing, real
filesystem/device faults, journal segments and rotation, resource exhaustion,
and cross-host artifact replay remain separate Phase 5 closure gates.
