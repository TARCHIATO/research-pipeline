# Asynchronous Interpretation Delivery Rotation Failure Campaign

## Scope

Version 0.10.46 verifies the complete asynchronous rotation handoff across
process crashes and returned storage failures. The campaign composes the
runtime quiescence protocol, the durable storage transaction, primary-authority
selection, process-level sink restart, resumed output, and a subsequent clean
rotation.

The observer remains a library-only verification seam. No runtime
configuration can install it and production behavior is unchanged when the
observer is null.

## Runtime boundaries

Five boundaries make the asynchronous part of the transaction observable:

1. producer admission is closed and in-flight callbacks are quiescent;
2. the worker has drained, synchronized, and terminated;
3. the old exclusive writer has been released;
4. the catalog-selected successor has been reopened and validated as empty;
5. the worker has restarted and producer admission is open.

The process-crash campaign combines these boundaries with all 14 durable
successor/catalog boundaries. Nineteen child processes therefore terminate at
every meaningful stage from admission closure through resumed service.

## Returned failures

The returned-failure campaign injects each of the 15 successor and catalog
operations. Once the old writer has been released, every failure leaves the
sink sticky-failed and admission closed. The test destroys that sink instead
of trying to infer authority in-process.

For both campaigns, restart performs the same sequence:

1. select and cryptographically verify the named primary catalog;
2. assert that authority is exactly the old generation before publication or
   the new generation after publication;
3. open a new asynchronous sink on the selected active path;
4. append and durably drain the next live event;
5. reselect authority and verify append-only active growth;
6. complete another rotation and verify the resulting segment topology.

This proves process-level convergence for the modeled filesystem contract. It
does not claim storage-device power-loss qualification, thread-creation fault
injection, or automatic rotation policy.
