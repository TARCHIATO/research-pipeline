# Interpretation-delivery catalog-chain bootstrap failure campaign

Version 0.10.75 qualifies fresh initialization and offline standalone
migration across every observable bootstrap persistence stage.

## Crash evidence

Thirty-six child-process cases terminate immediately after durable segment,
catalog, chain-file, and bootstrap transaction boundaries. Before the chain
rename, restart observes no chained authority and the same bootstrap request
converges. At and after the chain rename, restart selects generation 1 and an
idempotent bootstrap returns `ExistingAuthority`.

Fresh mode additionally covers all four durable empty-segment boundaries.
Migration begins from a non-empty standalone authority and proves after every
crash that the legacy catalog identity and active delivery contents remain
unchanged.

## Returned-I/O evidence

Twenty-nine deterministic failures cover every operation exercised while
creating the fresh segment and publishing the first catalog and chain. A
failure before the chain rename leaves no chained primary; directory sync or
close failure after that rename leaves generation 1 authoritative even though
the initiating call reports failure.

Every case then retries through the public bootstrap API, selects the exact
generation-qualified catalog and active segment, rejects partial temporary
artifacts as authority, and removes retryable temporary residue through normal
publication. The campaign does not promote retained backups implicitly and
does not alter the standalone migration source.
