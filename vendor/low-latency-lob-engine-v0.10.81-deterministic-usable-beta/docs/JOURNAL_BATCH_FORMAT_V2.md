# Journal batch format 2

## Scope

Format 2 defines one portable, self-contained and committed journal batch. It
wraps the complete normalized-event payloads defined in
[`JOURNAL_EVENT_SCHEMA.md`](JOURNAL_EVENT_SCHEMA.md). Multiple batches may be
concatenated without separators.

`core::journal::JournalBatchCodec` remains the independent in-memory codec.
Version 0.7.7 adds `JournalFileWriter` and `JournalFileScanner`, which implement
the staged append and committed-prefix recovery contract described below. The
explicit `portable_v3_v2` runtime backend consumes this format from version
0.8.0. The isolated legacy backend continues to use `LOBEVT1`. Rotation and
segment manifests remain separate work.

Version 0.8.6 defines the separate journal segment catalog format 1 foundation,
and version 0.8.7 validates its local invariants exhaustively. Batch format 2 is
unchanged, and no runtime writer consumes the catalog yet.

All integers are unsigned little-endian values. One batch is an 80-byte header,
a variable payload, and a 48-byte footer.

## Header

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 8 | Magic: `LOBJNL2` followed by one zero byte |
| 8 | 4 | Format version: `2` |
| 12 | 4 | Header size: `80` |
| 16 | 8 | Total batch bytes, including header and footer |
| 24 | 8 | Payload bytes |
| 32 | 8 | First global journal sequence |
| 40 | 8 | Last global journal sequence |
| 48 | 4 | Event count |
| 52 | 4 | Reserved; must be zero |
| 56 | 18 | Source identity |
| 74 | 6 | Reserved; must be zero |

The event count must be positive. The sequence range must be exact and
contiguous: `last = first + event_count - 1`, without integer overflow. Every
event context must contain the same source identity as the header. Feed
sequences remain in the individual source contexts and are not replaced by the
global journal sequence.

## Payload

The payload contains exactly `event_count` entries:

```text
event_payload_bytes : u32
event_payload       : event_payload_bytes bytes
```

Every event payload must decode through `JournalEventCodec` and consume its
frame exactly. Zero-length, truncated, oversized, unknown, invalid, or trailing
event data is rejected. No padding appears between events.

## Footer and integrity

| Relative footer offset | Size | Field |
| ---: | ---: | --- |
| 0 | 32 | SHA-256 of the complete header and payload |
| 32 | 8 | Repeated total batch bytes |
| 40 | 8 | Commit magic: `LOBCMT2` followed by one zero byte |

The repeated length must equal the header value. The commit magic occupies the
last eight bytes of the batch and is deliberately outside the digest. Its role
is to be the final publication write, not to authenticate the artifact.

SHA-256 detects accidental corruption and identifies exact content. It is not
a keyed authenticity mechanism; an attacker able to replace the journal can
recompute it.

## Required staged-write protocol

A conforming durable writer, including `JournalFileWriter`, must not copy the
returned complete frame once and call that operation committed. It must:

1. reserve or extend bounded file capacity without publishing logical length;
2. write the header, payload, digest, and repeated total length;
3. synchronize those pre-commit bytes according to the configured durability
   policy;
4. write the terminal eight-byte commit magic last;
5. synchronize the commit marker and required file metadata;
6. advance persisted logical length only after the committed frame verifies.

The exact POSIX mechanism may use `pwrite` plus `fdatasync`, or carefully scoped
shared mappings plus `msync` and `fdatasync`. Merely storing bytes into a mapping
does not satisfy this protocol.

## Recovery classification

For one candidate batch at a known offset:

- fewer than 80 bytes, or fewer bytes than the bounded declared total, is an
  incomplete tail;
- a complete frame with missing commit magic, inconsistent metadata, an invalid
  digest, malformed events, or source mismatch is corruption;
- a valid frame reports its exact consumed length so the next batch can be
  decoded immediately after it.

The future scanner may discard an incomplete final tail only after every prior
batch has verified and sequence continuity across those batches is exact. It
must fail closed on corruption inside the committed prefix. Zero-filled
preallocated capacity is never a valid batch and must not define logical length.
