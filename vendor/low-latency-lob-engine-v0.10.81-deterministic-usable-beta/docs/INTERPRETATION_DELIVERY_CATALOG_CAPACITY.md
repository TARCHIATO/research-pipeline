# Interpretation Delivery Catalog Capacity

Version 0.10.56 makes the finite capacity of a format-1 delivery segment
catalog explicit. This is an operational guard, not a retention mechanism.
No segment or historical record is deleted.

## Effective capacity

`InterpretationDeliverySegmentCatalogCodec::maximum_segment_count()` returns
the strictest of:

- the configured segmented-delivery segment limit;
- the number of fixed-size descriptors that fit within the catalog byte
  limit;
- the format's 32-bit descriptor-count field;
- the platform `size_t` range.

With current defaults, the configured structural limit of 4096 segments is
stricter than the one-megabyte encoded-file limit.

## Pre-handoff refusal

Every asynchronous rotation restores the primary catalog before closing
producer admission. It refreshes the observed segment count and effective
capacity from that authority. If the catalog already contains the maximum
number of segments, rotation returns `CatalogCapacityExhausted` while the
existing writer, worker, and admission gate remain intact. The client treats
this non-retryable configuration boundary as delivery exit code 4, avoiding a
writer release followed by an inevitably failed catalog publication.

## Metrics

The client exports two unlabeled gauges:

- `lob_interpretation_client_delivery_catalog_segments`
- `lob_interpretation_client_delivery_catalog_capacity_remaining`

Segmented startup initializes them from the selected or bootstrapped primary.
A successful rotation increments the observed segment count. Flat delivery and
disabled delivery report zero.

## Long-term archival direction

The product requirement is to retain complete internal output. Consequently,
capacity must not be solved by pruning referenced segments. Before the current
limit becomes operationally relevant, a versioned chained-catalog or catalog-
epoch format must preserve an immutable digest-linked historical prefix while
bounding startup metadata and keeping one explicit active authority. That
format requires its own codec, migration rules, crash campaign, and restore
contract; it is intentionally not inferred by this guard.
