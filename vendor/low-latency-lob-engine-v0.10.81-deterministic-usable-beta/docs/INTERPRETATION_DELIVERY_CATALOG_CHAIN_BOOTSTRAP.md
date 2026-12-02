# Interpretation-delivery catalog-chain bootstrap

Version 0.10.74 establishes the first chained delivery authority through an
exclusive, chain-last transaction. The API remains library-only; client
configuration does not select it yet.

## Modes

The operation has three successful outcomes:

- `Initialized` creates a durable empty segment 0, catalog generation 1 at its
  generation-qualified path, and chain generation 1;
- `Migrated` copies an explicitly supplied, distinct standalone catalog into
  epoch 0 without rewriting the standalone primary or any segment; and
- `ExistingAuthority` verifies and returns an already published chain without
  changing storage.

Migration is an offline one-way authority switch. The standalone catalog is
retained as immutable rollback evidence, but callers must not run standalone
and chained writers concurrently.

## Commit protocol

Bootstrap uses the same exclusive topology lease as every rotation. It
prepares or exact-verifies the generation-qualified catalog, verifies the
complete one-catalog graph, publishes the retained chain last, and reselects
the exact final authority. The chain rename is the sole commit point.

Fresh initialization accepts only an absent topology or an empty regular
segment-0 residue. Migration requires complete standalone primary selection.
Unexpected generation-qualified catalogs, retained chain files without a
primary, unsafe files, path aliasing, and conflicting prepared identities fail
closed.

## Verification

Tests cover fresh initialization, idempotent selection, the successful
transaction-boundary sequence, copy-on-write migration of a two-segment
standalone authority with an append-only active suffix, preservation of the
legacy catalog identity, subsequent asynchronous chain rotation, and conflict
rejection before chain publication.
