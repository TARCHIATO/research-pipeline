# Journal file commit and recovery

## Status

Version 0.7.7 provides the POSIX file layer for journal batch format 2 through
`core::journal::JournalFileWriter` and `JournalFileScanner`. It is a standalone
library boundary used by the explicit `portable_v3_v2` runtime backend from
version 0.8.0. The legacy backend still writes and replays `LOBEVT1`; no
automatic format selection, conversion, or fallback occurs.

Version 0.7.8 composes this file layer with snapshot v3 through the separate
transactional library API documented in
[`TRANSACTIONAL_RESTART.md`](TRANSACTIONAL_RESTART.md). Version 0.7.9 adds the
accepted-event writer boundary documented in
[`NORMALIZED_EVENT_COMMIT.md`](NORMALIZED_EVENT_COMMIT.md), and version 0.8.0
activates both through explicit runtime configuration. Version 0.8.1 adds
deterministic process-crash evidence at every append boundary. Segment rotation,
group commit, real filesystem faults, and physical power-loss certification
remain open. Version 0.8.2 adds deterministic returned write and synchronization
failures.

Version 0.8.4 computes a cumulative SHA-256 over every scanner-authorized frame.
An optional requested byte boundary reports a digest only when that offset is
an exact committed batch boundary, together with the sequence ending there.
Manifest validation uses this under the shared restart lease, so journal bytes
appended after a checkpoint remain legal without weakening prefix identity.

Versions 0.8.6 and 0.8.7 define and validate the isolated segment-catalog model.
`JournalFileWriter` and `JournalFileScanner` remain single-file components in
these versions; they do not publish, seal, traverse, or retain segments yet.

Version 0.9.2 adds a separate read-only metadata scanner for catalog-authorized
files. Version 0.9.3 adds ordered replay with exact per-file comparison and a
final unchanged-topology pass. They leave this single-file scanner and writer
unchanged and never repair a segmented topology.

Version 0.9.4 introduces `JournalFileReadLease`, a move-only read-side owner.
It opens one regular file, acquires a non-blocking shared `flock`, records its
device/inode identity, and keeps that descriptor open until destruction. Its
`scan` method and the path scanner call the same descriptor-based implementation.
The lease is an isolated primitive in this version; segmented replay does not
yet acquire a complete set.

Version 0.9.5 composes one lease per catalog descriptor before any segmented
file validation. The set remains alive through baseline validation, ordered
replay, and final validation. This does not change the single-file API or permit
tail repair through a read lease.

## Writer ownership and file policy

The writer accepts regular files only. Descriptors are non-blocking and
close-on-exec. A non-blocking exclusive `flock` prevents a second cooperating
writer from opening the same journal simultaneously. Unsupported platforms keep
the writer closed rather than falling back to an unverified implementation.

A read lease uses the corresponding non-blocking shared lock. Multiple readers
may coexist, while a cooperating writer cannot acquire ownership until every
reader releases its descriptor. The lock is advisory: direct writes that ignore
`flock` are outside the cooperative ownership protocol and still require
before/after validation at higher layers.

For a newly created durable journal, the writer synchronizes the empty file and
its parent directory before accepting events. This makes file-name creation part
of the declared durability boundary.

## Append transaction

One append receives a non-empty event batch and its first global journal
sequence. Before I/O, the writer requires:

- exact continuation after the previously committed global sequence;
- one source identity for the whole file and batch;
- successful bounded canonical batch encoding;
- room within the configured file and batch limits.

It then performs four ordered operations:

1. `pwrite` the header, event payload, digest, and repeated total length;
2. synchronize those pre-commit bytes;
3. `pwrite` the final eight-byte `LOBCMT2` marker;
4. synchronize again.

The in-memory committed offset and last sequence advance only after the second
synchronization succeeds. Any write or synchronization failure makes the writer
sticky-failed and the append returns false. If the marker reached storage but
the second synchronization failed, durability is uncertain and the current
process still fails closed; a later scanner decides solely from bytes that
actually survived.

## Synchronization modes

| Mode | Linux and other POSIX | macOS | Guarantee |
| --- | --- | --- | --- |
| `None` | no sync | no sync | development only; no crash-durability claim |
| `Data` | `fdatasync` | `fsync` | default staged durability |
| `Full` | `fsync` | `F_FULLFSYNC` | strongest requested platform flush |

The writer does not silently downgrade a failed synchronization request.

## Streaming scan

The scanner first bounds the regular file's physical size. It reads one fixed
header, validates the declared frame size before allocation, reads exactly one
bounded frame, and delegates complete validation to `JournalBatchCodec`. It
does not map or load the entire journal.

Across committed batches it additionally requires:

- exact global journal-sequence continuation without overflow;
- one stable source identity;
- bounded event and batch counts;
- successful optional visitor processing.

The result reports physical bytes, verified committed bytes, batch and event
counts, first and last journal sequences, source identity, status, and codec
error.

## Recovery policy

`Complete` means every physical byte belongs to a verified committed batch.
`IncompleteTail` means a verified prefix is followed by fewer than a complete
declared batch. On writer reopen, that status may be repaired by truncating to
the reported committed byte count and synchronizing the truncation.

No other status is repairable automatically:

- `Corrupt` covers a complete but invalid frame, digest, marker, event, sequence,
  or source transition;
- `LimitExceeded` prevents unbounded allocation or file traversal;
- `IoError` covers failed open, metadata, or reads;
- `VisitorRejected` preserves explicit consumer refusal.

The writer never scans forward for a later magic value and never discards a
corrupt committed frame. Recovery is prefix-based and fail-closed.

Tests cover normal append, exclusive ownership, reopen and continuation, gap and
source rejection, visitor refusal, complete corruption, a missing marker, every
possible byte prefix of a second batch, shared-reader writer exclusion,
hard-link identity, descriptor stability after path replacement, move ownership,
and abrupt child-process exit after each write or synchronization boundary. See
[`PROCESS_CRASH_EVIDENCE.md`](PROCESS_CRASH_EVIDENCE.md). Injected
operation failures are documented in
[`PERSISTENCE_IO_FAILURE_EVIDENCE.md`](PERSISTENCE_IO_FAILURE_EVIDENCE.md).
Real kernel/filesystem failures and power-loss testing remain Phase 7 evidence
requirements.
