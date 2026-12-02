# Interpretation client chained delivery

Version 0.10.77 activates catalog-chain output as an explicit client opt-in.
Flat output and the existing standalone segmented mode retain their defaults
and behavior.

## Configuration

Chained mode requires the segment base plus both authority paths:

```ini
[output]
delivery_segment_base_path = /var/lib/lob/interpretation
delivery_catalog_base_path = /var/lib/lob/interpretation.catalogs
delivery_catalog_chain_path = /var/lib/lob/interpretation.chain
delivery_catalog_chain_retention = 2
delivery_segment_catalog_maximum_segments = 4096
```

`delivery_segment_catalog_path` and `delivery_file_path` must be empty. To
perform the one-way offline migration, set
`delivery_catalog_chain_legacy_catalog_path` to the distinct standalone
catalog. Leaving it configured after migration is safe because an existing
valid chain is selected first. Operators must still ensure that no standalone
writer is running during or after the authority switch.

All segmented durability, active-tail repair, hard file-size, queue, and
rotation-threshold constraints continue to apply. Chain retention is bounded
from 2 through 64. `delivery_segment_catalog_maximum_segments` bounds one
catalog from 2 through the format's effective byte-limited capacity. Reaching
that bound routes the next rotation through an epoch transition.

## Runtime behavior

Startup first performs exclusive chained recovery. A missing chain invokes the
chain-last bootstrap in fresh or migration mode; every other recovery failure
is fatal and cannot silently replace authority. The asynchronous sink opens
only the selected active segment and receives capacity telemetry for the active
catalog.

Automatic rotation uses the chain-aware handoff. It advances the active
catalog copy-on-write while capacity remains and performs an epoch transition
when that catalog is full. The chain rename remains the sole authority commit
point. Retryable admission races preserve the existing policy behavior;
storage, graph, reopen, and configuration failures remain fatal.

## Verification

The end-to-end client test covers fresh chain bootstrap, persisted live records,
automatic within-epoch rotation followed by an epoch transition at configured
capacity, explicit runtime migration from a non-empty standalone authority
without legacy mutation, and rejection of partial, mixed, migration-only, or
excessive-retention configuration.
