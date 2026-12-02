# Local interpretation transport

Version `v0.10.6-phase-6-unix-interpretation-transport` adds the first real
inter-process boundary for the interpretation stream. It is a private
Unix-domain `SOCK_STREAM` endpoint that carries the versioned frames from
`core/InterpretationProtocol.h`; it does not expose the in-process C++ layout.

## Separation of responsibilities

`core::interpretation::InterpretationStreamDecoder` accepts arbitrary byte
chunks and retains incomplete frames until the next read. Complete frames are
validated by `ProtocolCodec` and then passed to `InterpretationConsumer`. A
syntactically valid but semantically rejected frame is consumed exactly once;
malformed bytes fail closed and remain a transport error.

`net::UnixInterpretationPublisher` owns only the listening socket, one local
client session, and a bounded non-blocking output queue. `publish()` accepts
one complete valid frame and never waits for socket capacity. If the queue is
full, the client is disconnected and must reconnect and obtain a fresh
snapshot. Frames published while no client is connected are counted as drops;
the authoritative engine is not backpressured.

`net::UnixInterpretationClient` performs non-blocking reads and delegates
stream assembly and state validation to the decoder. A peer close, malformed
frame, or input-buffer exhaustion closes the client session. The client can
inspect the consumer status and the transport error independently.

## Endpoint safety

The publisher refuses an empty or overlong path and never removes an existing
path during startup. It binds only the configured filesystem socket, applies
the configured mode (0600 by default), and unlinks the path only when closing
an endpoint that it successfully created. This avoids deleting an unrelated
file or stale endpoint owned by another process.

The initial implementation deliberately accepts one client. This is a local
transport seam, not the final production fan-out service. Multi-client
sessions, authentication, replay requests, acknowledgements, metrics export,
and TCP/TLS remain subsequent work. The bounded queue and explicit disconnect
semantics are already part of the contract that those transports must preserve.

## Operational contract

The publisher worker should call `service()` regularly and treat a `false`
return as a local transport failure. It should publish a complete authoritative
snapshot to a newly connected client before live events. It must monitor
`no_client_drops`, `backpressure_disconnects`, and `clients_closed`; these are
publication-health signals, not book-state mutations.

The client should treat `ResyncRequired`, `fatal`, and `PeerClosed` as a
recovery boundary. A reconnect starts a new decoder generation, and only a
complete authoritative snapshot can return the consumer to `Live`.
