# Inspect a native Session

Run `angaria_inspect --session DIRECTORY` on the host that can attach to the Session's native format. The report uses one tab-delimited line per entity with named fields. A Task identity names a configured participant. Its *incarnation* identifies one attachment of that Task.

The tool reads a coherent Registry snapshot of configured Tasks, Queues, Source Queue Sets, Publishing Queue Sets, Fields, and schema versions. It samples live Task ownership separately. Each sample can become stale as soon as a process exits or is replaced. A live claim shows who holds an identity. Use application monitoring to determine whether the owner is responding. For a detached Task, the PID, thread ID, and incarnation identify its last attachment when available.

Queue rows describe the configured ring size, delivery policy, and whether the profile records accepted messages. A reliable recorded Queue's credit limit bounds how far its producer can advance ahead of the receiver. An allowed-loss Queue's ring size bounds its freshness window. An ephemeral Queue's ring size and payload bound reserve its live shared-memory slots. Live occupancy, actual recorded bytes, and retained sequence bounds are separate observations. A recorded profile can have an empty log or expired history. [Recorded retention](producer-log.md#recorded-retention-and-reclamation) · [Ephemeral Queues](ephemeral-queue.md)

The command does not claim Tasks, open endpoints, receive messages, return Queue credit, or record processing acknowledgments. Native Session attachment and Registry reads can recover interrupted administrative state. They require normal native attach access to Session files. [Registry API](../include/angaria/registry.h)

To inspect the payloads in a completed portable capture using the matching Session catalog, use `angaria_inspect SESSION_DIRECTORY CAPTURE_FILE`. The capture reader's size limits apply to that form. [Capture lesson](primer.md#12-capture-and-inspect-multiple-message-types) · [Replay example](primer.md#18-replay-accepted-messages-and-export-a-capture)
