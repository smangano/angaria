# Matched inputs with a fixed message total

This follow-up measures the **0.5.7** runtime with one or two real input connections, longer exchanges and the same total message count. It changes the benchmark workload and wiring; it does not optimize the framework. The measured source is **`978716be12fd0fda608cc379c42ec8945475d750`**. Framework implementation files are unchanged from `f733e6666ec026e543b613d934f8391a645285e4`.

**The old nanomsg two-input throughput jump does not persist:** its median rate changes only **−0.44% on Linux and −0.57% on macOS ARM64**, with overlapping observed ranges. Angaria's second input lowers throughput and increases delivery latency in both acknowledgment modes on both hosts. On Linux, Angaria None still completes more messages/s than nanomsg; nanomsg has much lower latency. On macOS ARM64, nanomsg leads both throughput and latency in this collection.

The original nanomsg control carried two input tags over one connection and doubled the message count. Its large throughput increase cannot be interpreted as independent-input scaling. The [historical report](../milestone-5-allowed-loss/REPORT.md) now states that qualification while retaining every original number and raw attempt.

## Workload and interpretation

Every timed trial delivers **1,048,576 verified messages**, following **8,192 fully drained warmup messages**. Two inputs split both totals equally. One producer process owns either one/two Angaria Queues sharing a log or one/two nanomsg PUSH sockets with distinct IPC connections into one PULL socket. Six rotations balance profile position and alternate input-count order. The [recorded plan](README.md) specifies 64-byte payloads, RoundRobin selection, K=64 per Queue, explicit nanomsg buffer requests and both acknowledgment modes.

Throughput ends when both peers finish, including the final send return and, for Required, the final successful processing acknowledgment. It starts at the earliest actual actor activation, retaining producer lead and consumer waiting. Delivery latency starts at the producer's original message timestamp and ends when the receiver observes it. Required processing-completion latency extends through the acknowledgment return and is separate in the comparison CSV. Warmup, setup, connection establishment and raw sidecar writes are outside timing. Both actors reach DONE before the coordinator releases sidecar writing.

Angaria uses its implemented Spin wait policy. The nanomsg caller uses nonblocking send/receive and yields when the operation cannot proceed; Angaria's producer also yields on QueueFull. Application payload checking and sample recording occur inside the measured exchange, while writing sample files occurs after it. The results therefore include these calling loops and each library's internal work.

The per-input values below are medians of six individual-run quantiles. They are not quantiles from pooled samples. Each input contributes 1,048,576 or 524,288 measured latency samples per run. Plots retain all six run values and observed ranges. Those ranges describe this collection rather than confidence intervals or hard timing guarantees.

Angaria records accepted messages for replay. Required also records certified processing progress. Nanomsg supplies neither behavior. Its requested byte buffers differ from Angaria's message-credit windows; two inputs also increase aggregate configured capacity. The comparison matches physical input connections and offered traffic, and includes the systems' different buffering, recording and acknowledgment costs. It does not isolate pure selector overhead.

## Linux ARM64 (Linux ARM64)

All 36 Linux trials completed with exact accepted/delivered coverage, no gaps and no validation failures. The native AArch64 adapter uses GCC 11.4, strict Release and diagnostics off. Producer and consumer run on CPUs 2 and 3, with original requested/observed placement retained. Both hosts use the same frozen source; their hardware, compiler and scheduling differ, so compare input counts within each host.

| Inputs | Profile | Completed M/s | Delivery p50 by input (µs) | Delivery p99 by input (µs) |
| ---: | --- | ---: | ---: | ---: |
| 1 | Angaria None | 0.964 | 52.72 | 69.50 |
| 1 | Angaria Required | 0.490 | 129.40 | 168.90 |
| 1 | nanomsg | 0.640 | 6.80 | 23.10 |
| 2 | Angaria None | 0.733 | 172.54 / 172.84 | 188.88 / 189.16 |
| 2 | Angaria Required | 0.412 | 308.22 / 308.54 | 353.62 / 354.00 |
| 2 | nanomsg | 0.637 | 7.48 / 7.46 | 20.86 / 20.52 |

Nanomsg throughput is nearly flat: roughly **−0.44%** with two inputs. Its ranges overlap, **0.637–0.644 M/s** and **0.634–0.642 M/s**. The earlier short-burst increase from 0.303 to 0.542 M/s does not persist in this workload. Several settings changed together, so the new comparison does not isolate which earlier confound contributed how much.

Angaria None throughput falls about **23.94%** from one to two inputs, and Required falls about **15.92%**. None still completes more messages per second than nanomsg in both cases, while nanomsg has much lower delivery latency. Required is slower than nanomsg and also certifies processing.

[Archived figure · Linux latency and completed-message throughput](../HISTORICAL-FIGURES.md#milestone-5-matched-inputs)

These are saturated-pipeline latencies. The original timestamp precedes send retries, so latency includes backpressure before acceptance as well as waiting after acceptance. For Required, a rough window/rate estimate is **64 / 490,180 ≈ 131 µs** with one input and **128 / 412,154 ≈ 311 µs** with two; observed p50 is about **129 and 308 µs**. That is consistent with a nearly full credit window. It does not identify the exact processing bottleneck or measure an unloaded one-message exchange.

## macOS ARM64

All 36 macOS ARM64 trials completed with exact accepted/delivered coverage, no gaps and no validation failures. Each compressed raw trial was independently reconstructed again before generating the figure. The adapter is a native ARM64 executable built with AppleClang in strict Release mode, diagnostics off. macOS ARM64 uses ordinary scheduling.

| Inputs | Profile | Completed M/s | Delivery p50 by input (µs) | Delivery p99 by input (µs) |
| ---: | --- | ---: | ---: | ---: |
| 1 | Angaria None | 1.329 | 7 | 26.5 |
| 1 | Angaria Required | 0.985 | 33 | 168 |
| 1 | nanomsg | 1.618 | 2 | 13 |
| 2 | Angaria None | 1.108 | 21 / 21 | 80 / 70.5 |
| 2 | Angaria Required | 0.911 | 85 / 85 | 512.5 / 512 |
| 2 | nanomsg | 1.609 | 5 / 5 | 15.5 / 15.5 |

Nanomsg throughput is nearly flat: **−0.57%** from one to two inputs. Its observed ranges overlap closely, **1.585–1.646 M/s** and **1.576–1.655 M/s**. Median delivery latency nevertheless rises from 2 to 5 µs. One two-input run reaches roughly 100 µs at p99; all values remain in the plot and compact data.

Angaria None throughput falls **16.64%**, and Required falls **7.50%**, with higher per-input delivery latency in both modes. The second Queue adds selection, progress and traversal through the shared producer log. The aggregate credit window also doubles, so these measurements cannot assign the whole latency increase to selection code.

![macOS ARM64 latency and completed-message throughput](mac-latency-throughput.png)

The earlier short-burst candidate showed a 22 µs one-input None p50. The longer workload here has a 7 µs median. This study contains no matched staging-runtime control, so that difference does not establish that the earlier implementation regression was fixed. Buffering, run length, recording capacity, sidecar fencing and workload conditions changed.

## Evidence and validation

All **72 timed attempts** passed, totaling **75,497,472 measured message deliveries**, with no gaps, failed timed attempts or excluded timing results. Both 36-attempt compressed cohorts were independently reconstructed before plotting, and both use the same frozen source and recorded renderer hash. Complete per-run values are retained in [measurements](measurements.json), [comparison CSV](comparison.csv) and [provenance](provenance.json). Functional preflights and preparation failures remain separate.

The collector checks original commands and READY topology, independent process identities, payload contents/hash, per-input FIFO order, complete accepted/delivered populations, clock bounds, acknowledgment completion and requested placement. It validates original sidecars, then verifies every compressed member before removing only the uncompressed duplicate. Plot generation separately reconstructs compressed raw evidence. [Restoration instructions](ARCHIVE.md) describe the permanent archived copy and strict regeneration.

The added collector schema tests cover malformed topology, changed workload/commands, extra actors/clocks, payload corruption, missing/reordered deliveries, invalid acknowledgment and changed frozen identities. Seven small real process-pair checks cover both input counts, all three profiles, the historical default and the common FINISH sidecar fence. These are correctness checks without speed thresholds. The new Linux comparison-smoke CI job builds the optional nanomsg adapter and runs those checks; ordinary Linux x86_64, Linux ARM64 and macOS ARM64 CI remains in place.

This follow-up adds no public runtime feature. Primer lesson 20 and the existing public examples were reviewed and remain unchanged. Optional waiting policies, log growth and full milestone-5 application qualification retain their roadmap scope.
