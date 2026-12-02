# Interpretation Delivery Catalog Publication

## Scope

Version 0.10.40 adds durable file publication and bounded restoration for the
format-1 interpretation delivery segment catalog. Version 0.10.42 composes this
publisher into an offline, quiescent segment-rotation transaction. Runtime
delivery rotation and configuration remain unchanged.

## Publication protocol

The publisher first encodes and validates the complete catalog in memory. It
then performs the following ordered operations:

1. open or truncate `<catalog>.tmp` and force private `0600` permissions;
2. write every encoded byte and synchronize the temporary file;
3. close the temporary file;
4. rotate retained `.bak.N` files from oldest to newest;
5. copy the current primary to `.bak.1` and synchronize that backup;
6. atomically rename the temporary file over the primary;
7. synchronize the parent directory.

Forcing the mode after `open` is intentional. A stale temporary file may have
been created with broader permissions, and truncation alone does not replace
its inode mode.

The retention count is explicit, non-zero, and bounded to 64. A stale
temporary file is safely overwritten on the next publication. Every
filesystem operation returns failure; no caller is told that publication
succeeded before the parent-directory synchronization completes.

## Restoration

Restoration accepts only a non-empty, null-free path naming a regular file.
The file size is checked against the configured catalog bound before memory is
allocated. Short reads, concurrent extension, codec failure, digest mismatch,
invalid descriptors, and resource-limit violations all fail closed.

Successful identity restoration returns both the decoded logical catalog and
SHA-256 over the complete artifact. Primary and retained files use the same
restoration path and receive no trust based on their filename.

## Verification evidence

The publisher exposes test-only boundaries for temporary write/sync/close,
backup rotation/copy/sync, primary publication, and directory synchronization.
It also exposes returned-failure operations for those boundaries. Production
configuration has no mechanism to install an observer.

The returned-I/O and abrupt-process-exit evidence is documented in
[`INTERPRETATION_DELIVERY_CATALOG_FAILURE_CAMPAIGN.md`](INTERPRETATION_DELIVERY_CATALOG_FAILURE_CAMPAIGN.md).
It proves deterministic old-or-new process-visible authority followed by a
successful subsequent publication. The offline composition with segment
sealing and successor creation is documented in
[`INTERPRETATION_DELIVERY_SEGMENT_ROTATION.md`](INTERPRETATION_DELIVERY_SEGMENT_ROTATION.md).
