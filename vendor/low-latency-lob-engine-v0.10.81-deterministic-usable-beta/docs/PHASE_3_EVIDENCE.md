# Phase 3 evidence

## Status

Phase 3 is in progress. Version `v0.4.0` establishes the bounded opaque-order-ID
index foundation. Version `v0.4.1` adds lifecycle hardening and deep consistency
inspection. Version `v0.4.2` adds deterministic deep state digests and repeated
snapshot-free replay evidence. Version `v0.4.3` retains per-instrument and
market-wide latest-value auxiliary state. Version `v0.4.4` retains displayed-
order attribution. Version `v0.4.5` adds bounded MPID positions. The remaining
state gap is closed by the bounded match and Broken Trade registry in `v0.4.6`.
Phase 3 local implementation is complete; external performance evidence and
Phase 5 persistence upgrades remain separate gates.

## Opaque order index contract

Venue order references are unsigned 64-bit opaque values. Their numeric
magnitude has no relationship to storage capacity. In particular, zero,
`9,000,000,000`, and `UINT64_MAX` are valid lookup keys.

The configured `active_order_capacity` is the maximum number of simultaneously
active orders. The index:

- allocates all slot storage during engine construction;
- never grows, rehashes, or allocates during lookup, insertion, or deletion;
- uses a deterministic 64-bit mixer and cache-local linear probing;
- provisions a power-of-two slot array at no more than 50% configured load;
- rejects duplicate active keys without modifying the original entry;
- uses backward-shift deletion, avoiding permanent tombstones and long-session
  probe degradation;
- reports saturation explicitly without depending on key magnitude.

The order pool is initialized to at least the same active-order capacity as the
index. Therefore an engine using the normalized apply boundary cannot trigger
pool expansion before the index reports bounded capacity exhaustion.

## Configuration migration

`engine.active_order_capacity` is the canonical configuration key. The old
`engine.order_id_capacity` spelling remains accepted as a compatibility alias,
but no longer describes the semantics and is absent from production examples.

## Lifecycle and consistency contract

Compatibility mutation helpers now preserve state for duplicate additions,
invalid sides, zero quantities, over-execution, over-cancellation, replacement
collisions, and active-order saturation. Replacement validation occurs before
the original order is detached, so a rejected replacement cannot orphan it.

The offline `check_consistency()` audit cross-checks every active index entry
against every order reachable from the books. It validates:

- index-key and order identity agreement;
- positive quantities, valid sides, and known instrument ownership;
- strict descending bid and ascending ask ladders;
- non-empty price levels and side/price agreement for each queued order;
- intrusive `prev`/`next`, head, tail, and cycle bounds for every FIFO;
- exact pointer-set equality between indexed and queued orders.

Snapshot writing now refuses inconsistent source state. Snapshot restoration
rejects duplicate instruments, duplicate symbols, invalid order fields, unknown
instrument ownership, capacity exhaustion, and any final deep inconsistency.

## Deterministic digest contract

`state_digest()` first requires a valid deep consistency report, then returns a
schema-versioned SHA-256 over a canonical byte stream. It includes engine
validity, instrument identity and metadata, trading and tape state, active-order
count, sorted price priority, and exact FIFO order. It excludes pointer values,
reserved container capacity, hash buckets, and prior insertion/deletion history.

All integers use explicit big-endian encoding. Symbols use their exact eight
exchange bytes. Domain framing and typed record markers prevent ambiguous field
concatenation. The digest is suitable for deterministic state comparison and
replay evidence; changing its canonical schema requires a schema-version bump.

## Auxiliary latest-value state

The engine now retains the full normalized payload and source context for the
latest directory, trading status, regulatory status, imbalance, reference
price, IPO quoting, auction collar, operational halt, direct-listing, and MWCB
threshold update in each applicable scope. Operational halts remain independent
for Nasdaq, BX, and PSX market codes. Instrument-scoped updates require an
already registered identity and price-bearing updates require the instrument's
declared scale.

This storage is preallocated once at startup. It is not placed in the order hot
layout. Digest schema 2 includes every logical auxiliary value while excluding
source timestamps from state-equivalence comparison; source contexts remain
available through the queryable stamped state.

The `v0.4.3` Release suite passed all 42 registered tests. Five focused
ASan/UBSan tests passed across auxiliary retention, digesting, consistency,
normalized apply, and Nasdaq ingestion.

## Displayed-order attribution

Each active order now owns an allocation-free eight-byte participant field;
Nasdaq attributed adds use four bytes and unattributed orders use all-zero
storage. Replacement copies attribution before recycling the original order,
so venue inheritance semantics are preserved without another lookup table.
The hot `Order` object remains exactly 48 bytes.

Digest schema 3 includes all eight attribution bytes. Snapshot format version 2
also persists them and rejects older versions explicitly until Phase 5 adds
formal migration readers. Focused tests cover attributed add, replacement,
digest change, consistency, and snapshot round trip.
The complete Release suite passed all 43 registered tests; five focused
ASan/UBSan tests passed across attribution, auxiliary state, digest,
consistency, and restart correctness.

## Market-participant positions

Participant positions are keyed by the complete `(instrument, MPID)` identity,
not by either field alone. `engine.participant_position_capacity` sets the
maximum number of distinct retained identities. A preallocated open-addressing
index updates existing positions even when full, rejects new identities at
saturation, and never allocates or rehashes on apply.

The reusable bounded map is tested with a fully colliding wrapped cluster,
in-place update, full-capacity rejection, backward-shift deletion, and capacity
reuse. MPID tests additionally prove source-context replacement, value queries,
digest changes, and non-destructive saturation. Digest schema 4 sorts position
keys before encoding, so bucket history cannot affect state equivalence.
The complete Release suite passed all 44 registered tests. Four focused
ASan/UBSan tests passed for the bounded map, MPID state, digest, and runtime
configuration.

## Match and Broken Trade state

`engine.match_capacity` bounds a preallocated registry covering displayed
executions, priced executions and printability, non-cross trades, and crosses.
Match uniqueness and capacity are checked before book or tape mutation.
Printable executions now update cumulative tape volume using the resting or
explicit execution price; explicitly non-printable executions remain retained
without affecting tape statistics.

A Broken Trade requires a known, not-yet-broken match. It marks the retained
record, subtracts only printable volume, and performs a bounded registry scan
when the broken match may have supplied the last-trade price. It never restores
an executed displayed order. Unknown matches, duplicate breaks, arithmetic
underflow, duplicate match IDs, and capacity exhaustion quarantine without a
partial mutation.

Digest schema 5 includes match identity, type, instrument, side/cross type,
printability, broken state, optional order identity, quantity, and price in
sorted match-ID order. Source sequences and timestamps remain retained for
diagnostics and last-price reconstruction but are excluded from logical-state
equivalence.

The complete `v0.4.6` Release suite passed all 45 registered tests. Five
focused ASan/UBSan tests passed for the bounded map, match registry, normalized
apply path, deterministic digest, and restart correctness.

## Local evidence

The `v0.4.0` foundation was built in Release mode with warnings treated as
errors. All 39 registered tests passed on macOS. Focused ASan/UBSan runs passed
for `order_map`, `engine_apply`, `nasdaq_pipeline`, and `correctness`. The one
socket-emitter test requires permission to bind a loopback UDP socket and was
therefore run outside the restricted test sandbox.

The `v0.4.1` lifecycle lot was built with the same Release policy. All 40
registered tests passed. Focused ASan/UBSan runs passed for `order_map`,
`state_consistency`, `engine_apply`, and `correctness`. Adversarial tests prove
that rejected compatibility mutations preserve the original index entries,
quantities, price levels, and FIFO membership; malformed intrusive links are
detected within an explicit traversal bound.

The `v0.4.2` tests validate SHA-256 against published empty, `abc`, fragmented,
and multi-block known answers. Independently allocated engines with different
temporary index histories produce the same digest for the same logical state.
Quantity, trading-state, tape-state, and FIFO changes produce different
digests. Applying the same normalized event stream to two fresh engines yields
identical consistency reports and SHA-256 digests without using snapshots.
The complete Release suite passed all 41 registered tests; focused ASan/UBSan
validation passed six tests covering the index, consistency audit, digest,
normalized apply path, Nasdaq ingestion, and restart correctness.

The focused `order_map` test covers:

- zero, large, high-bit, and maximum-width identifiers;
- exact active-order saturation;
- duplicate insertion without overwrite;
- a deliberately wrapped collision cluster;
- removal from the middle of that cluster;
- successful lookup after backward shifting;
- capacity reuse after deletion;
- active-entry iteration after lifecycle churn.

Engine-level tests prove that a 64-bit Nasdaq order reference above the former
direct-index range is applied normally. A separate two-order engine proves that
the third active order returns `CapacityExhausted`, quarantines the state, and
does not alter either existing order. The Nasdaq MoldUDP64-to-ITCH ingestion
test now applies order ID `9,000,000,000` without rejection or quarantine.

## Current boundaries

The local Phase 3 state model is complete, with the following boundaries still
tracked as later hardening or release gates:

- public legacy mutation helpers still have weaker result reporting than the
  normalized `apply` boundary;
- order-pool capacity and allocation behavior need dedicated instrumentation;
- snapshot format 2 does not persist auxiliary, MPID, or match registries;
  Phase 5 must introduce a complete versioned snapshot schema before restart
  can claim preservation of the full Phase 3 state;
- Phase 3 performance certification requires isolated production Linux runs.
