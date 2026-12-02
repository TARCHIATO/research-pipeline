# Interpretation-delivery catalog epoch transaction

Version 0.10.67 turns the pure epoch plan into an exclusive, crash-consistent
filesystem transaction. It remains an offline/quiescent primitive: callers
must stop delivery admission, drain the persistence worker, and release the
active segment writer before invoking it.

## Commit protocol

The transaction acquires the same non-blocking advisory guard as ordinary
segment rotation and then reselects primary chain authority under that lease.
It refuses stale, incomplete, non-capacity-full, or physically inconsistent
authority before creating anything.

For a valid plan it performs these ordered steps:

1. create or reopen the exact empty successor segment, lock it exclusively,
   synchronize the file, close it, and synchronize its parent directory;
2. publish and restore the generation-qualified sealed replacement catalog;
3. publish and restore the generation-qualified next active catalog;
4. verify the complete proposed in-memory artifact graph;
5. publish the retained chain file;
6. restore the exact chain identity and reselect the complete filesystem
   authority graph.

The chain publication in step 5 is the sole authority switch. A process crash
before it leaves the old chain authoritative; the prepared successor and
catalogs are harmless unreachable artifacts. A crash after it leaves the new
graph authoritative because every referenced artifact was already durable.

## Immutability and retries

Generation-qualified paths are never deliberately overwritten by the epoch
transaction. An existing path is accepted only when its restored canonical
identity exactly matches the plan; any mismatch is a `CatalogConflict` and the
chain remains unchanged. The process-wide rotation guard closes the
check/publication race between cooperating engine processes.

The empty successor preparation is retry-safe. An existing regular zero-byte
file is re-locked, permission-normalized, synchronized, and accepted. A
non-empty file, symlink, non-regular object, or currently locked file is
rejected.

## Failure semantics

Returned failures before chain publication preserve old primary authority,
although unreachable prepared artifacts may remain. A failure reported after
the chain publisher's rename may already expose new authority; callers must
reselect the primary chain instead of inferring authority from the return
value. This is the standard uncertain-outcome rule for durable commit APIs.

Production configuration cannot install the persistence observer. Tests use
the observer only to prove ordering. Version 0.10.68 uses it for the dedicated
six-boundary process-crash and twenty-seven-case returned-I/O campaign
documented in
`INTERPRETATION_DELIVERY_CATALOG_EPOCH_TRANSACTION_FAILURE_CAMPAIGN.md`.
