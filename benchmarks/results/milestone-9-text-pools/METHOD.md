# Step 9.4 benchmark method

Use the exact merge of Step 9.3, `b21e0eb9e8dcf879b7ee917f848f49ce2969c0a7`, as the 0.9.3 baseline. Build each revision on the same host with Release optimizations and performance diagnostics disabled. Run strict diagnostics-enabled CTest for the candidate on the same hosts before timing. Capture thermal and background activity before and after each timed group. Use CPU 2 for focused tests and CPUs 2 and 3 for IPC on Linux ARM64. Use the native scheduler on macOS ARM64.

## Focused operations

- Measure typed `encode_into`, owning `decode`, and raw `validate` for two preinterned values. The fixture uses one 15-byte symbol and one 73-byte UTF-8 string, with a 12-byte encoded payload containing two little-endian ordinals. Each codec measurement uses 200,000 iterations, preceded by 20,000 warm-up calls. The nine attempts rotate codec order and create independent Sessions.
- Measure first-time and duplicate interning separately, with 20,000 calls per operation in each attempt. First-time interning includes synchronized publication and native writes. Duplicate interning uses an already committed set of values. The driver checks the encoded bytes, decoded text, and final occupancy.
- Compare unchanged flat 64-byte Word and Logical fixtures across both revisions. Also time the existing 112-byte Words and Compound fixtures within the candidate as a same-width workload comparison. Each codec lane has nine attempts and alternates operation order. The existing flat fixtures should stay near their baseline. Pool operations have no baseline on 0.9.3.
- Isolate the Linux ARM64 Logical validation loop using the same driver on CPU 2. Link each experimental payload translation unit in front of the unchanged Release library. Compare six alternating pairs with one million operations per attempt. The first variant traverses a span with stable bounds. The second also skips fields whose representation accepts every bit pattern.

## Matched IPC

Use the existing single-Queue, 64-credit workload with prebuilt 64-byte messages and fixed recorded producer logs. For each profile and revision, run six pairs, rotating profile order and alternating revision order. Each run preloads 8,192 messages, warms up with 4,096, and verifies 16,384 measured deliveries. The Required profile also verifies consumer acknowledgment. Delivery p99 is measured from actual offer to receive return. The unchanged fixed-Binary path should keep similar throughput and latency. nanomsg 1.3.0 is run twice per round as a host/workload control. The focused timings above measure the costs specific to pooled Fields.

The original commands, source archives, build settings, runtime snapshots and attempt files are indexed in the [archive catalogs](ARCHIVE.md). The [report replay instructions](REPORT.md#replay-the-measurements) reproduce the aggregate values from those inputs.
