# Interpretation Delivery Segment Recovery

## Scope

Version 0.10.49 adds the exclusive restart boundary for an existing segmented
interpretation-delivery authority. It closes the gap between read-only primary
selection and the delivery-file writer's safe incomplete-tail repair.

The operation remains library-only. Runtime activation follows in a separate
lot so startup can compose bootstrap and recovery without weakening either
contract.

## Recovery protocol

`InterpretationDeliverySegmentRecovery::recover_primary`:

1. acquires the same non-blocking topology lease used by bootstrap and
   rotation;
2. restores and validates the named primary catalog;
3. verifies every sealed segment and descriptor exactly before mutating the
   active file;
4. opens the catalog-selected active segment under its exclusive writer lock,
   with file creation explicitly disabled;
5. lets the delivery scanner truncate and synchronize only an
   `IncompleteTail` or `IncompleteTransaction` to its preceding committed
   boundary;
6. closes the writer and performs complete primary-authority selection again;
7. returns either `Selected` or `RepairedAndSelected` with the exact active
   path and observed descriptor.

Committed corruption, sealed-history mismatch, missing files, symlinks,
concurrent writers, invalid paths, and failed final verification are never
treated as repairable.

## No implicit creation

The delivery writer now exposes a final `create_if_missing` construction flag,
defaulting to the previous behavior for all existing callers. Recovery passes
`false` and the POSIX open omits `O_CREAT`. The writer also uses `O_NOFOLLOW`
where available. A catalog reference to a missing active segment therefore
fails without creating a replacement that could be mistaken for authority.

## Verification

Tests prove selection without mutation, preservation of a committed active
prefix while removing an incomplete transaction, refusal and non-creation of a
missing active file, sealed-segment corruption rejection, writer-lock
contention, missing catalog behavior, and invalid configuration handling.
