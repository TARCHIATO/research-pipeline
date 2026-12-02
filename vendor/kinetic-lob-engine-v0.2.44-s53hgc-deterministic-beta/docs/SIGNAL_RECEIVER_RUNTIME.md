# Signal Receiver Runtime

## Scope

`UnixDatagramSignalReceiver` is the bounded receiving counterpart of the local
Unix-datagram signal endpoint. It belongs to the Kinetic output boundary, not
to market-data ingestion. The runtime still owns socket creation, addressing,
filesystem permissions, peer identity and supervision; the receiver only
duplicates a pre-connected `AF_UNIX/SOCK_DGRAM` descriptor.

## Poll transaction

One `pollOne()` call performs at most one nonblocking receive and commits no
state before all applicable checks pass:

1. reject polling unless the receiver is running;
2. if an epoch reset is pending, return `ResetPending` without consuming a
   datagram;
3. receive at most one datagram into fixed stack storage of 105 bytes;
4. reject any size other than the exact 104-byte wire frame;
5. decode header, payload, checksum and canonical native record;
6. apply output-epoch, publication-sequence and kinetic-sequence continuity;
7. return an accepted record, or retain the first next-epoch record until an
   exact reset acknowledgement.

There is no allocation, lock, blocking syscall, retry loop, clock read or
callback from the poll path.

When the host exposes `SO_RXQ_OVFL` and accepts it on the supplied socket, the
receiver uses `recvmsg` to read the cumulative 32-bit kernel-drop counter from
ancillary data. Counter wrap is handled by unsigned subtraction and the
lifetime total saturates at `uint64_t` maximum. Capability is explicit: an
unsupported host or socket increments `kernel_drop_capability_unavailable` and
must never be interpreted as proof of zero loss.

## Dispositions

- `Empty`: `EAGAIN` or `EWOULDBLOCK`; no state advances.
- `Interrupted`: `EINTR`; the owner may poll again.
- `InvalidDatagramSize`: the datagram is consumed and discarded; continuity
  state does not advance.
- `DecodeRejected`: malformed header, unsupported schema/flags, checksum error
  or invalid native semantics; continuity state does not advance.
- `Accepted`: decode and continuity both committed.
- `ResetRequired`: the first record in exactly the next epoch is retained and
  returned, but is not committed until the dependent consumer resets and calls
  `acknowledgeReset()` with that exact epoch.
- `ResetPending`: no socket receive occurs.
- `ContinuityRejected`: sequence or epoch violation latches the continuity gate
  faulted.
- `TransportFaulted`: an unexpected receive error stops and faults transport.
- `KernelOverflowObserved`: ancillary telemetry proves that one or more
  datagrams were dropped before delivery; the current datagram is not decoded,
  the receiver stops and the boundary latches fail-closed.

An invalid frame is observable independently from a continuity fault. If the
sender advances past a discarded frame, the next valid frame necessarily
causes a publication discontinuity and fails closed.

## Recovery ownership

The receiver owner must stop polling before descriptor replacement or
continuity seeding. Descriptor replacement clears only transport fault state;
it never rewrites continuity. `seedContinuityQuiescent()` clears continuity
fault state only with an explicit nonzero epoch and a valid empty or complete
sequence seed. The same successful operation clears a latched kernel-overflow
fault and resets only the 32-bit observation baseline; lifetime drop totals are
retained. Descriptor replacement alone cannot authorize continuation after a
proven loss.

After `ResetRequired`, the downstream owner must reset every stateful consumer
derived from the old epoch before acknowledging the exact pending epoch. The
acknowledgement returns the retained record as accepted. Later datagrams remain
queued in the kernel and are not consumed while reset is pending.

## Operational limits

- Kernel receipt is not evidence that an application consumed the signal.
- There is no acknowledgement, resend window, replay journal or fan-out.
- A corrupt datagram is discarded; continuity detects a subsequent gap.
- Kernel receive-buffer sizing remains a runtime concern. Overflow telemetry is
  consumed when `SO_RXQ_OVFL` is supported; unsupported deployments require an
  external loss detector and cannot claim this qualification.
- Peer credentials and path authorization remain outside this component.
- The implementation is Unix-only and does not define a portable ABI.
