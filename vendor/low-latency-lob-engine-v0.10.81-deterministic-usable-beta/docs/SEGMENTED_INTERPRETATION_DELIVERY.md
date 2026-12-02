# Segmented Interpretation Delivery Foundation

## Scope

Version 0.10.38 introduces read-only segment discovery and verification for
durable interpretation delivery. It does not rotate the active delivery file,
publish a catalog, select restart authority, delete files, or change runtime
configuration. Those write-side operations require their own durable catalog
and crash campaign before activation.

The foundation exists so later rotation can be built against an independently
testable authority model instead of embedding path and continuity assumptions
inside the asynchronous writer.

## Canonical layout

For a configured base path `delivery`, segment index zero is:

```text
delivery.segment.000000000000
```

The decimal suffix is exactly twelve digits and the maximum index is
`999999999999`. Empty paths, embedded null bytes, and larger indexes are
rejected. A verifier derives every path from the base and descriptor index; a
catalog cannot redirect it to an arbitrary file.

## Descriptor authority

Each descriptor binds:

- its canonical index and sealed/active state;
- committed byte, record, and transaction counts;
- first and last source identities;
- first and last Kinetic sequences;
- whether the segment begins with an authoritative snapshot;
- SHA-256 of the complete segment;
- SHA-256 of the preceding segment.

Inspection performs a bounded hash, a full semantic delivery-file scan with a
commit-gated visitor, and a second bounded hash. A changing file, incomplete
transaction, torn record, corrupt committed prefix, lock conflict, limit
violation, or metadata disagreement fails closed. Descriptor equality during
verification is exact.

## Catalog invariants

Indexes are consecutive and digest links form one chain. An active descriptor
may only be final. An empty segment is valid only as the final active segment,
with zero counters, no source or sequence bounds, and the canonical SHA-256 of
an empty file. Sealed empty segments are invalid.

A non-snapshot segment must continue the preceding segment with the same source
identity and exactly the next Kinetic sequence. A snapshot-leading segment is
an explicit re-anchoring boundary and may establish a new source and sequence.
The first retained descriptor may have a non-zero index, but it must then carry
a non-zero predecessor digest to prove that it is not presented as the origin
of the chain.

All segment, per-file, aggregate-byte, and catalog-cardinality limits are
checked before authority is returned.

## Remaining write-side work

The portable self-digested artifact is defined in
[`INTERPRETATION_DELIVERY_SEGMENT_CATALOG.md`](INTERPRETATION_DELIVERY_SEGMENT_CATALOG.md).
The next lots must add its synchronized publication protocol, then compose
rotation with the asynchronous sink. Runtime activation must remain opt-in
until returned-I/O and abrupt-exit campaigns prove old-or-new authority at
every catalog and segment boundary.
