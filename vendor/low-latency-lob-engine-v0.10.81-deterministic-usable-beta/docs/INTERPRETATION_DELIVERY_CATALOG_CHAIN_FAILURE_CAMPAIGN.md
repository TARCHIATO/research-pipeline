# Interpretation Delivery Catalog Chain Failure Campaign

## Scope

Version 0.10.63 qualifies the retained chain publisher against abrupt process
exit and returned filesystem failures. The campaign exercises the production
publication path through a call-only observer that cannot be enabled by
runtime configuration.

## Initial state and acceptance rule

Every case begins with generation 1 as both primary authority and retained
predecessor. Publication attempts generation 2. After the injected event, the
test restores only the named primary and requires exactly one of these states:

- generation 1 before the atomic publish rename; or
- generation 2 after the atomic publish rename.

It then publishes generation 3, restores it, and verifies that no stale
temporary artifact remains. This convergence step proves the interrupted or
failed attempt does not permanently poison later publication.

## Abrupt-exit boundaries

The process exits immediately after each of eight reached boundaries:

1. temporary bytes written;
2. temporary file synchronized;
3. temporary file closed;
4. retained backups rotated;
5. previous primary copied;
6. retained predecessor synchronized;
7. new primary published; and
8. parent directory synchronized.

The first six preserve generation 1 as primary. The last two expose generation
2. All eight subsequently converge to generation 3.

## Returned failures

The campaign injects one failure into each of ten operations: temporary
write, sync, and close; backup rotation rename; previous-primary copy; backup
sync and close; primary publish rename; and directory sync and close.

The write call returns failure in every case. Failures before the publish
rename preserve generation 1. Directory sync or close failure occurs after
the rename, so generation 2 is process-visible even though durability could
not be confirmed to the caller. Both cases are deliberately represented: a
false return never authorizes a blind retry that assumes the old generation.

## Result

The primary is always decodable as the expected old-or-new chain and every
case supports a later successful publication. This qualifies the publisher
primitive; it does not yet qualify multi-artifact epoch sealing or runtime
authority selection.
