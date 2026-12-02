# Interpretation Delivery Catalog Chain Publication

## Scope

Version 0.10.62 adds durable retained-file publication and bounded restoration
for the format-1 delivery catalog chain. The publisher does not select runtime
authority, migrate a standalone catalog, seal an epoch, or change any segment
or catalog artifact.

## Publication protocol

The complete chain is encoded and validated before filesystem mutation. The
publisher then:

1. opens or truncates `<chain>.tmp` with private `0600` permissions;
2. writes and synchronizes every encoded byte;
3. closes the temporary file;
4. rotates retained `.bak.N` files from oldest to newest;
5. copies the current primary to `.bak.1` and synchronizes the backup;
6. atomically renames the temporary file over the primary; and
7. synchronizes the parent directory.

The explicit retention count must be between one and 64. A stale temporary
file is overwritten. Success is returned only after parent-directory
synchronization. The test observer is not reachable through production
configuration.

## Restoration

Restoration accepts only a non-empty, null-free path naming a regular file.
File size is checked against `maximum_chain_bytes` before allocation. Short
reads, concurrent extension, format errors, digest mismatch, structural or
continuity violations, and configured resource limits fail closed.

Identity restoration returns both the decoded chain and SHA-256 of the exact
artifact bytes. Primary and retained files use the same validation path and
receive no trust from their filename.

## Activation boundary

Version 0.10.63 qualifies this primitive through eight abrupt-exit boundaries
and ten returned I/O failures. The evidence is documented in
[`INTERPRETATION_DELIVERY_CATALOG_CHAIN_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_CATALOG_CHAIN_FAILURE_CAMPAIGN.md).

The runtime still does not read or write a chain. Explicit authority selection
and the epoch-seal transaction must be qualified before runtime opt-in.
