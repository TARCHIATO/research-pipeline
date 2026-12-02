# Interpretation-delivery chain-aware rotation transaction

Version 0.10.70 executes an ordinary within-epoch rotation without mutating
the authoritative catalog in place. It shares the same hardened lease, path,
empty-successor, and create-or-verify catalog primitives as the epoch
transition transaction.

Under the exclusive rotation lease it reselects authority, prepares the pure
version-0.10.69 plan, durably creates the empty successor, publishes and
restores the new generation-qualified active catalog, verifies the proposed
graph, and publishes the retained chain last. Exact final authority is then
reselected from disk.

The chain rename is the sole commit point. Before it, the old chain remains
authoritative and any prepared files are unreachable. After it, every
referenced artifact already exists durably. A capacity-full catalog is
rejected before filesystem mutation and must be routed to the epoch
transaction instead.

The crash and returned-I/O qualification matrix is documented in
`INTERPRETATION_DELIVERY_CATALOG_CHAIN_ROTATION_TRANSACTION_FAILURE_CAMPAIGN.md`.
