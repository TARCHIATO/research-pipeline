# Persistence manifest format 2

## Scope

Version 0.9.0 extends the persistence-manifest family with an explicit binding
for a future segmented journal topology. The existing single-journal runtime
continues to write byte-identical format 1 files. It rejects format 2 during
restart until catalog selection, validation, and multi-segment replay are
integrated.

Format 2 authorizes one snapshot, one checkpoint position within a journal
segment, and exactly one catalog generation and artifact digest. SHA-256 is an
identity and accidental-corruption mechanism, not keyed authenticity.

## Canonical layout

All integers are unsigned little-endian. The file is exactly 216 bytes.

| Offset | Bytes | Field |
|---:|---:|---|
| 0 | 8 | `LOBMNF2\0` magic |
| 8 | 4 | format version, `2` |
| 12 | 4 | total file size, `216` |
| 16 | 8 | snapshot journal sequence |
| 24 | 8 | authorized next journal sequence |
| 32 | 8 | committed bytes in the checkpoint segment |
| 40 | 18 | complete source identity |
| 58 | 6 | zero reserved bytes |
| 64 | 32 | snapshot artifact SHA-256 |
| 96 | 32 | checkpoint-segment committed-prefix SHA-256 |
| 128 | 1 | segmented topology, `2` |
| 129 | 1 | catalog-binding flags, exactly `1` |
| 130 | 6 | zero reserved bytes |
| 136 | 8 | catalog generation |
| 144 | 8 | segment ID containing the checkpoint |
| 152 | 32 | complete catalog artifact SHA-256 |
| 184 | 32 | SHA-256 of bytes `[0, 184)` |

The next sequence equals the snapshot sequence plus one. The snapshot sequence
cannot be the maximum 64-bit value, and committed checkpoint-segment bytes are
non-zero. Snapshot, checkpoint-prefix, and catalog artifact digests must all be
non-zero. Unknown topology, flags, reserved bytes, sizes, magic, versions,
truncation, trailing bytes, and digest mismatches fail closed.

## Compatibility and activation boundary

The writer selects format 1 when no segment-catalog binding is present and
format 2 only when the binding is complete. Restore accepts both exact sizes
and returns an absent or present binding accordingly. Format 1 corruption and
publication semantics are unchanged.

Version 0.9.0 deliberately stops at the envelope boundary. Version 0.9.1 adds
the isolated semantic authority layer. It computes SHA-256 over the complete
catalog artifact and requires exact agreement on catalog generation and digest,
checkpoint segment ID, committed bytes, final checkpoint sequence, source
identity, and committed-prefix digest. No non-empty descriptor may follow the
checkpoint descriptor; a final empty active segment is allowed.

Selection examines at most 65 caller-supplied primary/retained candidates and
returns the first exact cryptographic match. Candidate order cannot authorize a
different generation or merely valid catalog. A syntactically and semantically
valid format 2 manifest still cannot enter `TransactionalRestart` through the
single-file journal path. Segmented leases, scanning, and replay remain required
before operational activation.

Versions 0.9.2 and 0.9.3 provide isolated metadata scanning and ordered replay
for an authorized catalog. Version 0.9.4 provides stable ownership of one open
journal descriptor. Version 0.9.5 acquires every authorized segment before
validation and holds the complete set through replay and final comparison. The
single-file runtime rejection remains. Version 0.9.6 composes private snapshot
restore with the authorized replay API, but runtime candidate selection, writer
ownership handoff, and rotation publication remain explicit activation gates.

Version 0.9.7 selects among at most 65 manifests, snapshots, and catalogs per
candidate family. A manifest can authorize a restart attempt only when one
snapshot sequence/source/digest and one complete catalog identity match it
exactly. Candidate ordering never relaxes those bindings.

Version 0.9.8 carries the selected active segment and checkpoint sequence into
a topology-guarded writer handoff. It does not create or publish a newer format
2 manifest.

Versions 0.9.9 and 0.9.10 add the accepted-event committer and prepare a sealed
checkpoint plus empty successor. Version 0.9.11 publishes the new snapshot and
catalog first, writes their binding format 2 manifest last, and fully verifies
the switched authority before successor commits resume. Runtime adoption and
the composed rotation failure campaign remain separate gates.
