# Interpretation client chained rotation failure campaign

Version 0.10.79 validates both catalog-chain rotation routes through the public
`run_interpretation_client` lifecycle. This composes client startup recovery,
the asynchronous writer handoff, durable chain transactions, fail-closed exit
behavior, and an uninstrumented restart.

## Seeded authorities

The within-epoch route starts from chain generation 1 with one non-empty active
segment in a two-segment catalog. The epoch-transition route first performs a
normal within-epoch transaction, appends to its successor, and starts from
chain generation 2 with the active catalog at capacity. Both use full file
synchronization and the production chain-selection path.

## Abrupt process exits

Twenty-one child processes terminate at the asynchronous admission, drain,
writer-release, route-specific preparation and verification, chain commit,
authority verification, successor reopen, and worker restart boundaries. The
parent requires generation 1 or 2 before a within-epoch commit and generation 2
or 3 before an epoch-transition commit, respectively. No heuristic backup
promotion is permitted.

## Returned I/O failures

Forty-eight cases inject one returned failure across successor creation and
durability, one or both catalog publications, retained-chain publication, and
directory durability. The runtime must return delivery exit code 4 and stop
rather than continuing through an authority-sensitive failure.

## Restart and convergence

Every case restarts the client without instrumentation. An old authority must
retry the interrupted route; a new authority must be selected exactly. The
test then appends another live record and starts the client again, forcing the
opposite route: within-epoch cases cross an epoch, while epoch-transition cases
rotate inside the new epoch. Final authority selection requires the expected
generation, epoch, catalog count, active segment, empty successor, and complete
cryptographic artifact graph.

The observer remains a test-only runtime hook. No configuration, environment,
transport, or control-plane input can install it in production.
