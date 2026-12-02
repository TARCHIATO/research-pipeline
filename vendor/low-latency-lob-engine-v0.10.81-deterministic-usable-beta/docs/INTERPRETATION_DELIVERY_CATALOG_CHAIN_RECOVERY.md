# Interpretation-delivery catalog-chain recovery

Version 0.10.76 adds exclusive startup recovery for an existing chained
delivery authority. It is a library primitive; client configuration remains
unchanged in this version.

## Contract

Recovery acquires the same topology lease used by bootstrap and rotation, then
selects the explicitly named primary chain and generation-qualified catalogs.
Both complete and repairable authorities must acquire the named active file
without creation through the bounded delivery writer. A complete active closes
without mutation; an invalid active topology is considered for repair only
after all sealed topology has been verified.

That writer may truncate only a scanner-classified incomplete terminal
transaction. It never creates a missing active segment and refuses corruption,
invalid records, writer contention, and limit violations. The complete chain
authority is selected again after the writer closes, and its chain identity,
catalog identities, and active path must exactly match the pre-repair evidence.

Retained chain or catalog backups are never promoted. Historical catalogs and
sealed segments are read-only, and no catalog or chain generation changes
during recovery.

## Verification

Tests cover mutation-free complete selection, repair of an incomplete snapshot
transaction after a valid live prefix, missing-active and concurrent-writer
refusal, sealed-segment corruption refusal after a chained rotation,
missing-chain handling, and path alias rejection.
