# Inspect a native Session

Run `angaria_inspect --session DIRECTORY` on the Session's host with a compatible build. [Native formats and platform compatibility](milestones/milestone-10-native-qualification.md#reusing-a-session) The report uses one tab-delimited line per entity with named fields. A Task identity names a configured participant. Its *incarnation* identifies one attachment of that Task.

The tool reads a coherent Registry snapshot of configured Tasks, Queues, Source Queue Sets, Publishing Queue Sets, Fields, and schema versions. It samples live Task ownership separately. Each sample can become stale as soon as a process exits or is replaced. A live claim shows who holds an identity. Use application monitoring to determine whether the owner is responding. For a detached Task, the PID, thread ID, and incarnation identify its last attachment when available.

Task rows report the configured recording profile the topology would admit. A recorded producer reports its effective reservation or disk-limited mode. An ephemeral-only producer reports `none`. A Task without outgoing Queues reports `id_only` and has no message recording budget. An invalid topology mixing recorded and ephemeral output on one Task reports `unsupported_mixed`.

Queue rows describe the configured ring size, delivery policy, and whether the profile records accepted messages. A reliable recorded Queue's credit limit bounds how far its producer can advance ahead of the receiver. An allowed-loss Queue's ring size bounds its freshness window. An ephemeral Queue's ring size and payload bound reserve its live shared-memory slots. Use the targeted commands below to sample live occupancy, actual recorded bytes, and retained sequence bounds. A recorded profile can have an empty log or expired history. [Recorded retention](producer-log.md#recorded-retention-and-reclamation) · [Ephemeral Queues](ephemeral-queue.md)

The command does not claim Tasks, open endpoints, receive messages, return Queue credit, or record processing acknowledgments. Native Session attachment and Registry reads can recover interrupted administrative state. They require normal native attach access to Session files. [Registry API](../include/angaria/registry.h)

To inspect the payloads in a completed portable capture using the matching Session catalog, use `angaria_inspect SESSION_DIRECTORY CAPTURE_FILE`. The capture reader's size limits apply to that form. [Capture lesson](primer.md#12-capture-and-inspect-multiple-message-types) · [Replay example](primer.md#18-replay-accepted-messages-and-export-a-capture)

## Observe a producer or Queue

```sh
angaria_inspect --producer-status SESSION_DIRECTORY TASK_NAME
angaria_inspect --queue-pressure SESSION_DIRECTORY QUEUE_NAME
```

Producer status reports committed physical records, bytes, bounded reservations when applicable, and the first and last retained publication IDs and Queue sequences. Successful retries take up physical records and can add Queue sequences to an older original publication. For a disk-limited producer, available filesystem bytes describe a shared volume at the time of the query. They are independent of the committed cut and can change before the next write.

Queue pressure compares accepted and returned transport sequences. For a reliable recorded Queue, the difference is outstanding transport credit. For an allowed-loss Queue, the difference is lag. Its producer can continue past the ring's freshness window. For an ephemeral Queue, a borrowed payload still holds its slot until the next receive or close. Its counters apply to the current live mapping and reset when that mapping ends. Save the `generation` value with each ephemeral sample and compute counter deltas only across equal generations. Queue pressure returns `NotActive` when the generation is retired and `OperationBusy` when credit changes too quickly to capture a stable sample. A transport observation gives no processing acknowledgment.

The commands use native resource readers without taking an endpoint or Task claim. An observation may finish while either peer is making progress. If an ephemeral generation is unavailable or a sample cannot be established, the command reports an error. Recorded reads validate a bounded committed range and can take longer as retained history grows. Each command samples one resource. To bound the cost in an application, use the `ResourceScanLimits` argument of the public Session query. [Runtime API](api.md#frozen-accepted-logs-and-replay)

## Replay an accepted sequence range

```sh
angaria_inspect --replay SESSION_DIRECTORY QUEUE_NAME FIRST_SEQUENCE [LAST_SEQUENCE]
```

Replay freezes the selected Queue's producer, then prints accepted records in Queue sequence order. Both limits are inclusive. Omit the last sequence to read through the captured cut. A later acceptance of an older publication appears at the Queue sequence assigned to that acceptance. The report identifies the original Session, producer, incarnation and publication sequence and renders values using the exact schema. The public archive cursor returns the original owning message bytes. The CLI uses the default archive scan and rendered-output budgets unless you supply overrides. C++ callers can supply `ArchiveLimits`.

`--producer-status`, `--queue-pressure`, and `--replay` accept `--max-scan-bytes N` and `--max-records N` after the positional arguments. The defaults are 1 GiB and 1,048,576 records. A bounded producer is checked against its reservation even when a replay asks for one sequence. Replay also accepts `--max-record-bytes N` for the largest encoded record and `--max-text-bytes N` for aggregate rendered output. [Archive limits](../include/angaria/log.h)

Requesting an expired prefix or asking to replay an ephemeral Queue returns `HistoryUnavailable`. An explicit range beyond the cut returns `NotFound`. Replay leaves the live application free to continue sending and receiving. A recorded replay cursor can keep a disk-limited retained range pinned until the cursor and archive close. [Replay walkthrough](primer.md#39-replay-a-specific-queue-sequence)
