# Interpretation Delivery Segment Catalog Format 1

## Purpose and activation state

Format 1 is the portable authority artifact for a future segmented delivery
file set. Version 0.10.39 provides the pure codec, structural validation, and
artifact identity. Version 0.10.40 adds the isolated publication protocol
documented in
[`INTERPRETATION_DELIVERY_CATALOG_PUBLICATION.md`](INTERPRETATION_DELIVERY_CATALOG_PUBLICATION.md).
Neither version selects runtime authority, rotates delivery segments, or
alters runtime configuration.

All integers are canonical little-endian values. No host ABI layout, padding,
filesystem path, or platform-specific timestamp appears in the artifact.

## Envelope

The 48-byte header contains:

- magic `LOBDSEG1`;
- format version `1`;
- header size `48`;
- exact total artifact length;
- catalog generation;
- descriptor count;
- descriptor size `160`;
- eight zero reserved bytes.

Exactly `count` fixed-size descriptors follow. The final 32 bytes are SHA-256
over the header and descriptor region. Extra bytes, every truncated prefix,
unknown magic/version, non-zero reserved data, inconsistent sizes, excessive
resource declarations, and digest mismatch are rejected.

## Descriptor

Each 160-byte descriptor contains the segment index, sealed/active state,
presence and snapshot-anchor flags, committed bytes, record and transaction
counts, first and last Kinetic sequences, first and last source identities,
content SHA-256, and predecessor SHA-256. Reserved bytes must be zero.

An empty descriptor encodes no source or sequence fields and cannot set the
snapshot flag. The decoded catalog then passes the same complete structural,
resource, chain, source, and sequence validation used by direct in-memory
catalogs. Encoding invalid authority is impossible through the codec API.

## Artifact identity

The catalog identity is SHA-256 over the complete encoded artifact, including
its internal digest footer. A later manifest or restart-authority record can
therefore bind the exact catalog generation and bytes rather than only its
logical descriptor values.

## Publication and next durability boundary

Catalog publication now uses a synchronized temporary file, retained old
authority, atomic primary replacement, and parent-directory synchronization.
Runtime rotation remains blocked until returned-I/O and abrupt-exit tests prove
that every interruption selects either the complete old artifact or the
complete new artifact and never a mixed segment topology.
