# Portable journal event schema

## Status and boundary

Version 0.7.5 defines the portable payload encoding for every normalized input
event. It is the schema foundation for journal format 2; it is not
an outer journal format and does not itself define record lengths, batches,
checksums, commit markers, flushing, segments, or recovery.

The `portable_v3_v2` runtime backend writes this vocabulary inside committed
format-2 batches from version 0.8.0. The explicit legacy backend still writes
host-layout `BookEvent` objects in `LOBEVT1`. Neither format is upgraded or
accepted by the other backend implicitly.

## Primitive encoding

The codec uses the canonical portable binary rules established for snapshot
format 3: little-endian unsigned integers, exact signed bit patterns, one-byte
strict booleans and optional-presence markers, length-prefixed bounded text, and
fixed-point prices encoded as signed 64-bit mantissa plus one-byte scale.

Every event starts with a one-byte stable kind followed by the complete source
context:

1. feed ID, channel ID, fixed ten-byte session, and trading day;
2. feed sequence and exchange timestamp;
3. optional capture and receive timestamps;
4. optional venue instrument ID and tracking number;
5. the event-specific payload fields in domain declaration order.

The decoder consumes one payload from a caller-provided bounded reader. The
outer journal reader is responsible for giving it exactly one framed payload
and requiring exact consumption.

## Stable kinds

| Value | Event |
| ---: | --- |
| 1 | Instrument directory |
| 2 | Trading status |
| 3 | Regulatory status |
| 4 | Imbalance |
| 5 | Reference price |
| 6 | Market participant position |
| 7 | Circuit-breaker thresholds |
| 8 | IPO quoting period |
| 9 | Auction collar |
| 10 | Operational halt |
| 11 | Direct-listing price discovery |
| 12 | Session control |
| 13 | Add order |
| 14 | Execute order |
| 15 | Cancel order |
| 16 | Delete order |
| 17 | Replace order |
| 18 | Trade |
| 19 | Cross trade |
| 20 | Broken trade |
| 21 | Adapter extension |

Kinds 1 through 11 and their complete bytes intentionally match the snapshot
state-event encoding. Their implementation is shared with
`core::snapshot::SnapshotEventCodec`, and compile-time assertions bind every
identifier to prevent accidental drift.

## Event-specific rules

Order and trade identifiers and quantities retain their strong integer widths.
Sides, session codes, cross types, and other enumerations are range checked.
Prices must be non-negative and use a supported scale. Optional execution price,
printability, participant attribution, and order identity have explicit presence
markers. Unknown cross types are rejected.

Adapter extensions contain a 16-bit type code, one-byte payload length, and
exactly that many bytes. The payload is capped at 32 bytes; unused storage is
not serialized.

Unknown kinds, truncated inputs, invalid booleans, invalid text, unsupported
prices, and invalid enum domains fail without producing an event. The future
outer record decoder must additionally reject trailing payload bytes.

## Next persistence lot

The next implementation lot should wrap these payloads in a bounded journal
format with a versioned file identity, segment/source identity, explicit batch
sequence range, payload length and event count, SHA-256 digest, and a durable
commit boundary. Recovery must distinguish a valid committed prefix from a torn
tail without interpreting preallocated zero-filled capacity as records.
