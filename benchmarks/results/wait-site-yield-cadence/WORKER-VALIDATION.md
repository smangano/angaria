# QueueFull cadence qualification

The comparison worker accepts `--queue-full-yield-after N` for ephemeral sends and both recorded nonblocking send overloads. An omitted setting yields after every `QueueFull` rejection. The counter belongs to the producer loop. The native blocking send path and the nanomsg control keep their existing behavior. [Application retry guidance](../../../docs/direct-publication.md)

On Linux ARM64, every paired round improved throughput at N = 4 for both recorded None overloads. Both used less producer CPU per delivery and had lower delivery p99. The macOS ARM64 throughput increase was largest for ephemeral sends, and recorded None showed smaller gains. Required gains were comparable to the N = 1 controls. The results support testing N = 4 for workloads that repeatedly hit a full Queue.

All timings used one credit, 64-byte payloads, a saturated producer, and eight interleaved rounds per workload on each [dedicated host](ARCHIVE.md#hosts-and-workloads). Each round ran explicit N = 1, N = 4, another explicit N = 1, and an omitted setting using the same binary. Linux worker CPUs were 120 and 121 with the coordinator on 122. macOS used native scheduling. No heavy macOS background activity was observed in the snapshot immediately before collection. Each trial measured 16,384 deliveries after 1,024 warmup deliveries.

The throughput columns give the median completed deliveries per second in thousands. Each change column gives the median of within-round changes against the first explicit N = 1 run. The p99 columns use delivery latency, measured from the producer's offer of the message to its receipt. The CPU column gives producer CPU time per delivered message.

| Host | Immediate send path | N = 1 throughput (thousand/s) | N = 4 throughput (thousand/s) | N = 4 throughput change | N = 1 repeat throughput change | Omitted setting throughput change | N = 4 delivery p99 change (µs) | N = 4 producer CPU change |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Ephemeral None | 2,174.9 | 2,554.4 | +17.9% | −3.3% | +0.8% | 0.00 | −15.2% |
| macOS ARM64 | Recorded None, buffered | 1,173.5 | 1,202.6 | +1.6% | −2.4% | +0.3% | 0.00 | −5.3% |
| macOS ARM64 | Recorded None, owning | 1,163.0 | 1,204.4 | +3.7% | −2.5% | −4.0% | 0.00 | −9.9% |
| macOS ARM64 | Recorded Required, buffered | 962.5 | 980.1 | +2.8% | +1.5% | +2.1% | 0.00 | +0.8% |
| Linux ARM64 | Ephemeral None | 824.7 | 836.0 | +1.5% | 0.0% | 0.0% | −0.08 | −1.5% |
| Linux ARM64 | Recorded None, buffered | 505.9 | 576.3 | +13.3% | 0.0% | 0.0% | −0.24 | −11.8% |
| Linux ARM64 | Recorded None, owning | 469.6 | 561.7 | +20.2% | +1.0% | +0.1% | −0.46 | −16.8% |
| Linux ARM64 | Recorded Required, buffered | 412.6 | 419.8 | +1.1% | +0.8% | +0.9% | −0.08 | −1.1% |

Both builds passed 14 helper tests and rejected invalid cadence settings for zero, nanomsg, and native blocking sends. Raw replay verified 256 timed attempts and 4,194,304 deliveries, plus 32 smoke attempts and 32,768 deliveries. The bundles preserve the exact worker source, build commands, process snapshots, original samples, and stderr. They link the worker to the existing PR #133 runtime.

The `2026-12-09-pr133-yield-worker` cohort follows the same [restore and replay procedure](ARCHIVE.md#restore-and-replay) through the two `smoke` and `full` loops. Its `study.py` verifies original samples and writes per-attempt results to `verified.json`. [Worker archive checksums](worker-evidence.json) · [Earlier sweep graphs and paired tables](REPORT.md)
