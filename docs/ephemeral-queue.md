# Ephemeral Queues

Step 8.2 adds an opt-in, same-host transport for live data such as telemetry. An ephemeral Queue keeps its payload slots, sequence counters, and receive credit in bounded shared memory. Acceptance places the frame in that memory for a live reader. The Queue has no payload log, backing file, or progress file. The Registry still records the topology, and Task claims still control which process can open each endpoint.

## Configure and open

Set `delivery = "ephemeral"` on the Queue and set a positive `ephemeral_payload_bytes` limit. `ring_capacity` sets the number of slots. Each slot reserves the maximum payload plus a 64-byte slot header, rounded up to 64 bytes. The Queue adds a 256-byte control area and the mapping rounds to a host page. A mapping is limited to 64 MiB and 65,536 slots. The payload must also match its registered Binary or bounded-byte schema.

Each ephemeral Queue has one producer Task and a dedicated Source Queue Set with one input. Configure that Source for `acknowledgment = "none"`, `wait = "spin"`, and `selection = "strict"`. Its single input is FIFO. Use distinct producer Tasks for ephemeral and recorded output. A Session can contain both types. Publishing, processing acknowledgment, and producer credit waits require a recorded profile.

Attach each Task through the normal Session and call `Task::open_ephemeral_writer` or `Task::open_ephemeral_source` with the configured name or ID. Either endpoint can open first. A Task claim can open each of its endpoints once at a time. The first messaging admission still seals the catalog. [Runnable lesson](primer.md#27-send-live-telemetry-through-an-ephemeral-queue) · [TOML settings](configuration.md#queues)

## Send, receive, and retry

1. Call `writer.next_publication_id()` and keep the returned ID with the bytes until the result is known.
2. Call `writer.send(id, view)`. It returns the accepted Queue sequence, or an error. When every slot is occupied, `QueueFull` leaves the queued frames intact. Retry the same ID and bytes after the Source frees a slot.
3. Call `source.receive()` to poll, or provide a timeout and stop token to spin until a frame, a timeout, or cancellation. The successful result is a borrowed `MessageView`. The next receive releases the previous slot, including when that receive times out or is canceled. Closing the Source also ends its borrow. Use `copy_message()` before either operation when the bytes must survive longer.

The writer remembers its most recent acceptance and its newest issued ID within its live generation. An exact retry of that acceptance returns the same Queue sequence. A changed schema, payload, format or flags returns `Conflict` for a retry that fits the Queue limit. `publication_status(id)` returns the retained accepted sequence or `NotFound` for the newest issued ID when no send for it has committed. Older IDs and IDs from a retired generation return `HistoryUnavailable`. Issuing another ID can age out the earlier unaccepted ID. A send with an expired ID cannot enqueue it again. Queue sequence numbers begin at one within each generation. Operator pressure samples include an opaque generation ID. Compare that ID before using changes in the sequence counters to calculate rates. Publication IDs use the producer Task's claim and a sequence unique among that claim's ephemeral writers.

An archive still exposes the Registry topology. Unfiltered replay contains recorded publications, and an explicit ephemeral Queue or producer filter returns `HistoryUnavailable`. An application can separately capture an owned copy of an ephemeral message through the portable capture API.

## Close, crash, and replacement

A generation is one physical memory mapping and the two endpoints that share it. The generation identity is part of the live shared-memory ABI. Stop and reopen both endpoints with matching builds when upgrading across an ABI revision. Either endpoint's close retires it. If a peer crashes, the survivor can continue under the old generation's bounded credit or receive timeout until an endpoint is replaced. Replacement retires the old generation, whose unread frames may be lost. A stale endpoint then returns `QueueReset`. Reopen both endpoints to continue. A borrow already returned from the old mapping is valid until the Source's next receive or close.

After copying payload bytes to a free slot, the writer publishes the new tail with one atomic operation. That same word marks retirement. If publishing wins, the send was accepted in the old generation and can be lost on reset. If retirement wins, the send returns `QueueReset` before acceptance. Replacement uses a different mapping so it cannot overwrite bytes borrowed in the old one.

On Linux, the runtime allocates an anonymous memory object and reserves its configured extent. On macOS it creates POSIX shared memory and removes its temporary name before sizing and publishing the object. Each open endpoint can pass the descriptor to its peer over a local Unix socket. The sockets carry control and descriptors. The Session gate serializes cold endpoint setup, and Task claims, peer credentials, and the mapping header establish identity. Established send and receive use the shared memory without taking that gate. Normal close removes the endpoint socket. After a crash, replacement can reclaim the refused socket pathname. The kernel releases the shared memory after the last mapping and descriptor close.
