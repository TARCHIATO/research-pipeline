# Interpretation Delivery Failure Campaign

## Scope

The delivery-file observer is a deterministic verification seam. It is not
available through runtime configuration and must never be used as an
operational fault-injection mechanism. Production callers leave it null.

Version 0.10.36 exercises returned failures at record write, live commit sync,
transaction commit sync, abort truncate/sync, startup tail-repair
truncate/sync, final sync, initial file sync, and parent-directory sync.

## Authority rule

The scanner remains the authority after every failure. A write failure before
bytes are appended leaves the preceding commit boundary. A sync failure after
a complete framed record may leave that record logically visible to a process
restart; the writer therefore fails closed and never guesses whether the
operation reached stable storage. An abort-truncate failure leaves a repairable
incomplete transaction, while an abort-sync failure may already have restored
the preceding complete boundary.

Every repair failure is retryable by a clean writer. Committed-prefix
corruption is never classified as repairable.

These tests establish process-visible filesystem semantics. They do not replace
power-loss qualification on the target filesystem and storage device.

## Abrupt process exits

Version 0.10.37 exits a child process immediately after record writes, live
commit sync, transaction commit sync, abort truncation, abort sync, repair
truncation, and repair sync. Restart either accepts a complete framed commit or
truncates the incomplete transaction to the preceding scanner-authorized
boundary. Repeating a repair after a crash during repair is idempotent.

A crash after a complete record write but before its sync can leave that record
visible to the next process. This is expected process-crash behavior and is
distinct from a storage power-loss guarantee.
