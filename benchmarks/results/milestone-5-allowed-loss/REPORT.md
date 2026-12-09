# Step 5.6 allowed-loss results

**Topology qualification:** this historical nanomsg control multiplexes both input tags over one socket pair/IPC connection. Its two-input case also doubles total messages, while Angaria adds a real Queue and Source-selection work. These measurements describe that offered workload and do not isolate independent-input scaling. The [fixed-total follow-up](../milestone-5-matched-inputs/README.md) specifies separate nanomsg input connections and longer runs. Original measurements and figures below remain unchanged.

Configured allowed loss works with both acknowledgment modes and all four selection policies, without deleting accepted records or certifying skipped processing. The local qualification also exposed performance costs. Routing and completion refinements reduced delayed-consumer catch-up time by **31–38% on Linux ARM64** against the first implementation. They did not make live loss-mode delivery faster than recover-from-log. Existing one-input None delivery retains a latency concern on Linux and a repeatable latency regression on Mac.

The final measured runtime is **`f733e6666ec026e543b613d934f8391a645285e4`**, framework **0.5.7**. The [scope and metric definitions](README.md) describe the matched staging control, source overlays, hosts, workload and limitations. [Measurements](measurements.json), [comparison table](comparison.csv), [source/build provenance](provenance.json) and [archive restoration](ARCHIVE.md) preserve the evidence. Report-only commits after this measured revision do not change the runtime.

All **656 timed attempts** and **five functional preflight profiles** are retained. This includes three separate 192-attempt broad campaigns and 80 confirmation/pilot attempts. Every attempted trial completed and passed raw reconstruction. Confirmation populations are separate from the final broad tables and plots.

## Linux latency and completed-message throughput

These are medians of three final runs on Linux ARM64, using separate producer and consumer processes pinned to CPUs 2 and 3. Each input offers 4,096 messages of 64 bytes, with a 64-message Angaria window. A two-input case shares one producer log. The consumer starts without a deliberate pause. Throughput uses actual producer/consumer activity through consumer completion; all messages counted as delivered have verified payloads. Required mode includes successful processing acknowledgment.

| Inputs | Profile | Delivered / accepted | Delivered M/s | Input delivery p50 (µs) |
| ---: | --- | ---: | ---: | ---: |
| 1 | RecoverFromLog, None | 4,096 / 4,096 | 0.410 | 108.24 |
| 1 | RecoverFromLog, Required | 4,096 / 4,096 | 0.289 | 141.76 |
| 1 | AllowLoss, None | 1,283 / 4,096 | 0.131 | 146.48 |
| 1 | AllowLoss, Required | 761 / 4,096 | 0.077 | 149.28 |
| 1 | nanomsg | 4,096 / 4,096 | 0.303 | 8.88 |
| 2 | RecoverFromLog, None | 8,192 / 8,192 | 0.488 | 186.20 / 186.60 |
| 2 | RecoverFromLog, Required | 8,192 / 8,192 | 0.307 | 313.32 / 313.68 |
| 2 | AllowLoss, None | 1,695 / 8,192 | 0.109 | 250.80 / 247.88 |
| 2 | AllowLoss, Required | 974 / 8,192 | 0.066 | 257.64 / 256.16 |
| 2 | nanomsg | 8,192 / 8,192 | 0.542 | 7.80 / 7.76 |

Delivered counts and rates are medians of their respective run values, rather than a synthetic run assembled from medians. Loss profiles deliver different populations; accepted minus delivered is explicitly accounted for by gap ranges. Nanomsg has different buffering and no recording, processing ACK or gap protocol. Its latency advantage here is substantial, even where Angaria's aggregate completed throughput is higher.

The CSV records how many runs support each p99 value. A loss input can deliver fewer than 1,000 messages in some rotations; its p99 column then summarizes only the qualifying runs, which can be one of three. The plots and headline tables use each run's p50 instead.

[Archived figure · Linux per-input latency and delivered throughput](../HISTORICAL-FIGURES.md#milestone-5-allowed-loss)

Live loss-mode delivery remains expensive in these unpaced bursts. Consumers still discover accepted tails under finite cuts, scan shared-log routes and commit explicit gaps/anchors. A fast producer can force repeated discovery and gap work. This feature is a bounded freshness/replay policy, not a demonstrated transport speedup. It also does not reclaim a full producer log.

## Existing-policy comparison and regressions

The final source-alternating broad comparison against staging produced these live recover-from-log throughput changes:

| Host | Inputs | None | Required |
| --- | ---: | ---: | ---: |
| Linux ARM64 | 1 | −7.19% | +1.14% |
| Linux ARM64 | 2 | +1.58% | +0.63% |
| macOS ARM64 | 1 | −15.49% | −2.71% |
| macOS ARM64 | 2 | −4.41% | −5.21% |

Linux one-input None p50 increased from **7.20 to 108.24 µs**. The baseline's individual p50 values were **2.40 / 7.20 / 29.56 µs**, compared with **93.16 / 123.40 / 108.24 µs** in the candidate. Candidate throughput ranged **0.405–0.472 M/s**, versus staging's median **0.442 M/s**. The colocated nanomsg one-input rate also fell **10.24%**, but its median latency stayed near 9 µs. That control movement does not explain away Angaria's latency increase.

A separate five-pair alternating confirmation did **not** reproduce the throughput deficit: median completed rate was **414,895 to 413,686 messages/s (−0.29%)**, with paired changes **+34.85 / +1.75 / −8.19 / −2.59 / −1.34%**. The baseline's p50 values were **139.04 / 2.52 / 122.56 / 2.36 / 99.08 µs**; the candidate's were **79.24 / 105.16 / 156.60 / 158.04 / 101.80 µs**. Candidate latency was higher in four pairs, but the large variation in baseline queueing prevents attributing the broad comparison's full latency difference to this change. Keep the latency concern open; these runs establish neither a consistent throughput regression nor unchanged latency. The [80-trial confirmation summary](confirmation-metrics.json) binds every run to its original manifest/raw hash and retains per-input tails, CPU, actor skew and an explicitly approximate backlog proxy.

Earlier routing-revision Linux two-input Required measurements suggested a throughput deficit. Five additional alternating source pairs did not reproduce it: all five improved, with median completed-pair rate **0.354 to 0.363 M/s**. The final broad population also has a small positive change for this case. Keep that confirmation separate from the final three-run comparison.

macOS ARM64 one-input None delivery p50 increased from **7 to 22 µs** in the final broad comparison. Its delivered throughput was **0.995 M/s**, with a **0.861–1.232 M/s** range, compared with staging's median **1.177 M/s**. Five earlier alternating routing-only pairs all had higher median latency; the final narrow handoff/credit refinement reduced the separate pilot median from roughly 24 to 14 µs, still above that pilot's 7 µs baseline. The final full campaign did not retain that entire pilot benefit. The remaining macOS ARM64 latency regression is a tradeoff of this feature PR and remains in the performance backlog.

macOS ARM64 wakeup asymmetry materially affects short-burst throughput. For example, the final one-input nanomsg rate ranged **0.316–0.979 M/s** while per-message p50 remained 2 µs. Its median rate fell much more than Angaria's. Original planned-start, actual activity, CPU and actor-skew measurements remain retained. These noisy controls limit attribution; they do not justify discarding low results or claiming the latency regression is fixed.

![macOS ARM64 per-input latency and delivered throughput](mac-latency-throughput.png)

## Delayed-consumer refinement

After a deliberate 50 ms consumer pause, every loss run delivers the newest **64 messages per input** and reports **4,032 skipped sequences per input**. Both revisions therefore deliver the same count in this comparison. The Source is already open; this measures warm resumption, not cold recovery. The interval starts at actual consumer activation and may include producer feeding still in progress.

| Host | Inputs | None, initial → final (ms) | Required, initial → final (ms) |
| --- | ---: | ---: | ---: |
| Linux ARM64 | 1 | 6.868 → 4.274 | 7.054 → 4.348 |
| Linux ARM64 | 2 | 15.663 → 10.831 | 16.510 → 11.024 |
| macOS ARM64 | 1 | 2.098 → 1.385 | 2.161 → 1.513 |
| macOS ARM64 | 2 | 6.352 → 3.332 | 6.822 → 3.659 |

[Archived figure · Initial and final warm-Source catch-up time](../HISTORICAL-FIGURES.md#milestone-5-allowed-loss)

The first implementation repeatedly decoded records already validated by the retained producer reader. The refinement reuses their record boundaries, cached Queue sequences and immutable destination identity while discovering tails or locating anchors. A selected message still gets full record and schema validation, and newly encountered records are always fully validated. Both discovery and positioning share the existing 32-record probe budget. No persistent index or per-Queue copy was added. The plotted initial-to-final comparison also includes the completion/credit/layout refinements below; it does not isolate the contribution of routing reuse alone.

This optimization relies on the supported invariant that committed records remain immutable in their retained inode. External overwrite/truncation is unsupported. The [recorded Queue contract](../../../docs/recorded-queue.md) states that assessment. Further narrow changes avoid a second MessageView handoff copy, reuse the sole consumer's validated credit cache, and retain the former private Connection layout. Exact live 64-byte receipt comparison and every recovery checkpoint remain intact.

## Correctness and bounded work

Strict local Release builds passed **1,119/1,119 ordinary tests** and **1,116/1,116 diagnostics-enabled tests**. The loss collector's schema checks passed **15/15**. The optional nanomsg comparison builds on both local hosts. New tests cover exact gap ranges, repeated notifications, protected issued/released messages, conservative certified prefixes, both acknowledgment modes, mixed delivery policies, finite full logs, all-input repair and incompatible-format rejection. Actual process-interruption coverage adds **100 parameterized SIGKILL cases** plus repeated recovery and live uncertain-result scenarios.

Focused performance guards require no hot allocations, native metadata operations or Session gate, a shared maximum of 32 route probes per Source attempt, and zero redundant warmed credit refreshes with a positive cold-open control. Linux also checks direct PID calls. These are deterministic work checks, not noisy wall-clock pass thresholds.

[Primer lesson 20](../../../examples/primer/20_allowed_loss.cpp) runs both acknowledgment modes through public calls and explicit TOML/error handling. It demonstrates repeated gap notification after reopening, a protected resume message, later acknowledgment that cannot cross skipped processing, and all six original messages still available for replay.

The runtime requires fresh native-format **5.0** Sessions, connection **5.0** and Source progress **3.0**. Earlier formats are rejected before access. Producer-log header **3.0**, Publication encoding **1** and synchronization revision **2** remain unchanged. The framework version is independent of those format versions.
