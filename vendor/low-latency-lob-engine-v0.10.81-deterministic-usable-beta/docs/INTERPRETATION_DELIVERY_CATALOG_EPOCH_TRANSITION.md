# Interpretation Delivery Catalog Epoch Transition Planning

## Scope

Version 0.10.66 adds a pure copy-on-write planner for a capacity-triggered
catalog epoch transition. It performs no filesystem I/O and cannot change the
selected authority.

## Preconditions

Planning requires a completely selected chain authority, a valid current
artifact graph, an active catalog exactly at its effective descriptor
capacity, and a non-empty observed active segment. Chain generation, catalog
generation, epoch index, and segment index must all be able to advance.

The observed active descriptor must preserve the selected catalog's segment
identity, predecessor digest, committed prefix counters, first source,
first sequence, and snapshot-start property. The authority selector remains
responsible for proving the published byte prefix against the actual file.

## Proposal

The deterministic plan creates:

1. a copy-on-write replacement for the current active catalog, with its
   observed active descriptor changed to `Sealed` and generation incremented;
2. a generation-1 catalog for the next epoch containing one empty active
   successor chained to the sealed segment digest; and
3. a next-generation chain that appends the sealed epoch and binds the new
   active epoch.

All three artifacts receive canonical codec digests. The planner reconstructs
the complete proposed catalog graph and runs the normal cross-catalog verifier
before returning success. Repeated planning from the same authority produces
identical objects and identities.

## Mutation boundary

No proposed artifact is authoritative in version 0.10.66. The filesystem
transaction must durably create the empty successor and both copy-on-write
catalogs before publishing the proposed chain last. Crash qualification and
orphan convergence remain separate gates.
