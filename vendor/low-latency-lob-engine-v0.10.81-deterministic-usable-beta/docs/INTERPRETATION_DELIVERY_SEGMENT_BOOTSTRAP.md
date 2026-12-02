# Interpretation Delivery Segment Bootstrap

## Scope

Version 0.10.47 provides the first-authority transaction required before a
segmented interpretation-delivery runtime can start. It creates a durable empty
segment 0 and publishes catalog generation 1. The API remains library-only;
client configuration and automatic rotation are not enabled by this version.

## Serialized initialization

Bootstrap and rotation use the same `<base>.delivery-rotation.lock` exclusive
non-blocking lease. Two cooperating processes therefore cannot initialize or
rotate the same topology concurrently.

The accepted initial states are deliberately narrow:

- no catalog and no canonical segment;
- no catalog and one regular, empty canonical segment 0 left by an interrupted
  bootstrap;
- an existing primary catalog whose complete topology passes primary-authority
  selection.

The third case returns `ExistingAuthority` without rewriting any artifact.
This makes successful startup idempotent.

## Fail-closed artifact policy

Bootstrap refuses to create a new authority when it observes any retained
catalog without a primary, a non-regular catalog or temporary artifact, a
corrupt primary, a non-empty segment 0, any later canonical segment, malformed
canonical-looking names, or an unavailable topology lease. These states may
contain prior authority or user data and cannot safely be interpreted as a new
deployment.

A regular catalog temporary file is retryable because publication rewrites it
completely under the topology lease. Segment 0 is created with no-follow,
exclusive-create, regular-file, zero-length, mode, and exclusive-lock checks.
The file and parent directory are synchronized before catalog publication.

## Publication and verification

The initial descriptor is obtained by the normal transaction-aware segment
inspector, including the SHA-256 digest of the empty segment. Catalog generation
1 is then published through the retained catalog transaction. Before success is
returned, bootstrap selects the named primary again and requires the exact
catalog and active path.

Deterministic boundaries exist for segment creation, segment and directory
synchronization, catalog publication, and final verification. Version 0.10.47
covers fresh creation, idempotence, retryable residues, ambiguity rejection,
guard contention, resumed output, and subsequent rotation. Version 0.10.48
adds the complete process-crash and returned-I/O campaign documented in
[`INTERPRETATION_DELIVERY_BOOTSTRAP_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_BOOTSTRAP_FAILURE_CAMPAIGN.md).
