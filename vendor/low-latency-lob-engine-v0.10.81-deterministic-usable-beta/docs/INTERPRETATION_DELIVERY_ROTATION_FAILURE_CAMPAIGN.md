# Interpretation Delivery Rotation Failure Campaign

## Scope

Version 0.10.43 verifies the complete offline delivery rotation transaction,
including successor durability and the nested retained-catalog publication.
It also closes the active-segment lifecycle rule required for repeated
rotation: a published active descriptor is an immutable committed prefix, not
a promise that the file will remain at that length.

This is deterministic process-crash and returned-I/O evidence. It does not
replace filesystem, kernel, controller, or physical-device power-loss testing
on the production host.

## Active prefix verification

Every sealed descriptor must still match its complete file exactly. The final
active file may have grown after its catalog generation was published. Before
rotation, the implementation:

- validates the complete current file through the transaction-aware scanner;
- requires its byte, record, and transaction counts not to regress;
- hashes exactly the previously published byte length and requires equality
  with the published content digest;
- preserves first-record source, sequence, and snapshot semantics when the
  published prefix was non-empty;
- uses the complete observed descriptor, rather than the stale prefix
  descriptor, when sealing the segment.

This permits repeated append/rotate cycles without weakening immutability of
already authoritative bytes. Prefix mutation, truncation, malformed appended
records, writer contention, or sealed-file disagreement fails closed.

## Abrupt-exit matrix

A child process exits immediately at each of 14 reached boundaries:

- successor creation, file synchronization, close, and directory sync;
- catalog temporary write, sync, and close;
- backup rotation, previous-primary copy, and backup sync;
- catalog primary publication and catalog directory sync;
- composed rotation publication and final verification.

The parent observes generation 1 before the atomic catalog replacement and
generation 2 from publication onward. It verifies the complete selected
topology. Old authority is then successfully retried, including reuse of an
empty orphan successor; new authority rejects another rotation because its
active successor is still empty.

## Returned-I/O matrix

The observer rejects each of 15 operations once:

- successor create, sync, close, directory sync, and directory close;
- catalog temporary write, sync, and close;
- retained-backup rename, primary copy, backup sync, and backup close;
- catalog publish rename, directory sync, and directory close.

Every operation reports failure. The visible primary remains generation 1
through publish-rename rejection and is generation 2 when only post-rename
directory handling reports failure. In every case the selected catalog and all
referenced files verify, stale temporary state is removed by retry, and the
transaction converges to the expected generation.

## Remaining gate

The offline primitive still requires quiescence supplied by its caller. Runtime
activation must stop producer admission, drain and synchronize the asynchronous
worker, destroy its current exclusive writer, perform rotation, reopen the
published active segment, and resume in strict order. The rotation lease alone
does not coordinate with the current asynchronous writer.
