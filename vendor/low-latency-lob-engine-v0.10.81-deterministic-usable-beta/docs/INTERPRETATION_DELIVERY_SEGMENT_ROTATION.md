# Interpretation Delivery Segment Rotation

## Scope

Version 0.10.42 composes the segmented delivery scanner, portable catalog, and
durable catalog publisher into one offline rotation transaction. The primitive
is deliberately library-only and requires a quiescent delivery writer. The
asynchronous sink does not call it yet.

Version 0.10.43 permits the active file to grow beyond its published
descriptor. That descriptor is treated as an immutable committed prefix: its
exact byte range is rehashed and the complete current file is scanned before
the observed descriptor is sealed. Sealed segments remain exact-file
authorities.

Version 0.10.45 moves this topology and prefix verification into the shared
restart selector documented in
[`INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md`](INTERPRETATION_DELIVERY_SEGMENT_AUTHORITY.md).
Rotation and restart now accept exactly the same pre-rotation authority.

This boundary prepares the storage protocol needed by a later pause/drain/
rotate/resume runtime integration. It must not be invoked concurrently with a
delivery producer merely because it owns the rotation guard: current writers
do not acquire that guard.

## Rotation protocol

`InterpretationDeliverySegmentRotation::rotate` performs these ordered checks
and mutations:

1. validate path, retention, and resource-limit configuration;
2. acquire a non-blocking exclusive lease on
   `<delivery-base>.delivery-rotation.lock`;
3. restore the current catalog together with its complete artifact digest;
4. verify sealed descriptors exactly and verify that the active file is a
   valid append-only extension of its published cryptographic prefix;
5. require a non-empty final active segment, available generation and segment
   identifiers, and capacity for one more descriptor;
6. construct the next catalog by sealing the current descriptor and appending
   an empty active descriptor chained to its SHA-256;
7. create, or safely reuse, the canonical empty successor with private `0600`
   permissions, exclusive locking, file synchronization, close, and parent
   directory synchronization;
8. inspect the successor and require an exact descriptor match;
9. publish the new catalog using the retained atomic publication protocol;
10. restore the new catalog identity and require exact catalog and artifact
    digest equality;
11. verify every segment against the newly published authority before
    reporting success.

An empty successor left by an interrupted attempt is retry-safe. A non-empty,
non-regular, symlinked, or exclusively locked successor is rejected. Path
normalization prevents the catalog, rotation lease, active segment, and
successor from aliasing one another.

## Authority and failure semantics

The catalog is the authority switch. Failures before its atomic rename leave
the old catalog authoritative, although an empty successor may exist. Failures
after rename may return an indeterminate publication result; callers must
restore the catalog instead of inferring authority from the return status.
Segment files are append-only at this layer and the previous active file is not
renamed or rewritten when it becomes sealed.

The result retains the previous catalog identity once restoration succeeds and
returns the published identity only after exact post-publication verification.
Statuses distinguish invalid configuration, unavailable ownership, restore or
topology disagreement, empty active state, exhausted identifiers, resource
limits, successor preparation, catalog publication, catalog identity
verification, and final topology verification.

## Verification boundary

The focused test proves nominal and repeated rotation, published-prefix
immutability, exact sealed/successor descriptors,
catalog generation advance, digest chaining, private successor permissions,
complete post-switch verification, refusal to rotate an empty active segment,
retry over an empty orphan, guard contention, live-writer contention,
generation and segment-count limits, and rejection of a non-empty successor.

The persistence observer exposes successor create/sync/close/directory-sync and
post-publication verification boundaries. The dedicated abrupt-exit and
returned-I/O evidence is documented in
[`INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_ROTATION_FAILURE_CAMPAIGN.md).
Runtime activation remains blocked
until the asynchronous sink can stop admission, drain and synchronize its
worker, release the active writer, rotate, open the published successor, and
resume without record loss or reordering.
