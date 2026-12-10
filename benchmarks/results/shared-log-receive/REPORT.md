# Cached direct-route filtering in shared-log receive

**macOS ARM64 and Linux ARM64 measurements for the 0.10.9 integration candidate.** On both hosts, the gain grew with the number of balanced inputs sharing one producer log. The eight-input result repeated with the build order reversed. Two shared inputs showed smaller changes, and the macOS ARM64 Required tail varied between repetitions. [Two independent hosted Linux x86-64 comparisons](X86.md)

A Source has a separate read cursor for each input Queue. Several of those cursors can share one producer-log reader and its validated index. Previously, a second cursor decoded an already indexed direct record into a publication view before discovering that it belonged to another Queue. The candidate compares the cached record's two-byte Queue ID early on that path. A foreign direct record consumes one cursor step and skips construction of the view. The reader fully validates a record when it first enters the index, and it still decodes a selected record before handing it to the Source. Publishing and retry records continue through the ordinary decode in this experiment. [Candidate patch](cached-direct-route.patch)

## Balanced shared-log results

Each absolute value is the median of six independent finite trials. The percentage in parentheses is the median change within six stock/candidate pairs. The worst-input p99 is the largest per-Queue delivery p99 in a trial. Latency starts at each message's actual offer and ends when the consumer receives it. Throughput counts verified completions across all inputs, through acknowledgment in Required mode. Saturated queues can accumulate work, so a p99 change describes this offered load and credit configuration.

| Host | Inputs sharing one log | Mode | Completed throughput, stock → candidate (kmsg/s) | Worst-input delivery p99, stock → candidate (µs) | Consumer CPU per completion change |
|---|---:|---|---:|---:|---:|
| Linux ARM64 | 2 | None | 620.8 → 672.6 (+7.1%) | 221.6 → 206.9 (−6.8%) | −6.6% |
| Linux ARM64 | 2 | Required | 383.9 → 407.2 (+5.8%) | 376.1 → 356.7 (−5.2%) | −5.5% |
| Linux ARM64 | 4 | None | 438.8 → 563.2 (+28.3%) | 600.1 → 473.1 (−21.1%) | −22.0% |
| Linux ARM64 | 4 | Required | 298.9 → 357.4 (+19.7%) | 972.7 → 835.9 (−14.6%) | −16.4% |
| Linux ARM64 | 8 | None | 280.5 → 444.5 (+58.0%) | 1,844.1 → 1,172.1 (−36.3%) | −36.7% |
| Linux ARM64 | 8 | Required | 213.3 → 300.9 (+41.0%) | 2,662.4 → 1,970.1 (−26.4%) | −29.1% |
| macOS ARM64 | 2 | None | 1,337.7 → 1,446.2 (+2.2%) | 89.0 → 89.0 (−4.6%) | −2.5% |
| macOS ARM64 | 2 | Required | 985.3 → 971.8 (−1.8%) | 324.0 → 369.5 (+9.4%) | −2.6% |
| macOS ARM64 | 4 | None | 1,246.1 → 1,493.7 (+20.8%) | 224.5 → 179.0 (−21.5%) | −17.3% |
| macOS ARM64 | 4 | Required | 809.6 → 936.5 (+15.7%) | 871.0 → 811.5 (−7.5%) | −15.9% |
| macOS ARM64 | 8 | None | 863.8 → 1,327.9 (+51.5%) | 649.0 → 432.5 (−33.4%) | −34.0% |
| macOS ARM64 | 8 | Required | 625.9 → 825.0 (+31.6%) | 1,929.0 → 1,685.5 (−12.8%) | −26.7% |

![Throughput, delivery p99 and consumer CPU time as multiple inputs share one producer log](shared-scaling.png)

## Independent repeat and controls

The repeat changed which build ran first. The primary skewed workload sends 8,192 messages on the busiest input and 512 on each of the other seven inputs. The busiest input drives this workload without requiring equal offered traffic across the Queue cursors.

| Host | Eight-input workload | Mode | Paired throughput change, main / repeat | Paired worst-input delivery p99 change, main / repeat |
|---|---|---|---:|---:|
| Linux ARM64 | Balanced | None | +58.0% / +57.0% | −36.3% / −35.8% |
| Linux ARM64 | Balanced | Required | +41.0% / +41.3% | −26.4% / −26.5% |
| Linux ARM64 | Skewed | None | +47.3% / +47.6% | −36.1% / −35.5% |
| Linux ARM64 | Skewed | Required | +37.1% / +36.8% | −24.8% / −25.1% |
| macOS ARM64 | Balanced | None | +51.5% / +53.1% | −33.4% / −33.1% |
| macOS ARM64 | Balanced | Required | +31.6% / +33.8% | −12.8% / −10.4% |
| macOS ARM64 | Skewed | None | +40.6% / +32.9% | −36.6% / −38.5% |
| macOS ARM64 | Skewed | Required | +26.9% / +27.7% | −6.6% / +3.1% |

The eight-input shared-log stock/stock control changed throughput by −0.4% and −0.2% on Linux ARM64, and by −0.4% and +0.5% on macOS ARM64 (None and Required, respectively). The largest distinct-log throughput change was Linux ARM64’s single-input Required cell, which rose +5.6% in the main comparison and +3.5% in the repeat. This cell never takes the route filter. The cause of that control difference remains unresolved. On macOS ARM64, two shared inputs in Required mode changed worst-input delivery p99 by +9.4% initially and −12.5% in the repeat. Skewed macOS ARM64 Required p99 also changed direction across comparisons.

![Matched changes for balanced and skewed shared logs, distinct logs and stock against itself](paired-results.png)

## What changed and what was measured

The focused diagnostic fixture reads two direct records on separate cursors, one belonging to another Queue. Stock decodes both previously indexed records. The filtered cursor executes two route probes and decodes the selected record once. The first read of a newly committed foreign record still performs a full decode. The test also checks that each skip advances exactly one record and that the acquired cut reports empty after the last record. No additional log tail acquire, file read, file stat or map operation is charged by the measured fixture. Route rejection reads already indexed committed bytes under the existing immutable-log contract. [Focused test](../../../test/test_producer_log_routes.cpp)

Each formal cohort ran six alternating A/B rounds with balanced shared-log workloads at 2, 4 and 8 inputs, an eight-input skew case, and distinct-log controls at 1 and 8 inputs. All timing uses fixed 64-byte payloads, 64 credits per Queue, RoundRobin and separate producer and consumer processes. Each input warmed with 512 publications before the measured suffix. The throughput cells offered saturated traffic. Each balanced input offered 8,192 measured messages. Each host compared the stock binary against itself in four paired rounds for one and eight inputs. The candidate filter is only selected when multiple inputs of the Source use the same producer reader. The experiment used preallocated producer logs and GCC or Apple Clang as recorded below.

macOS ARM64 used the M3 Ultra and Apple Clang 21. Its workers were unpinned. Aggregate CPU was 79.2% idle at initial inspection, 74.3% before the formal run and 79.2% before the repeat. Media analysis and Codex processes were active. Linux ARM64 used Neoverse-N1, GCC 11.4, and affinity to separate CPUs for each actor. Both native builds used stock `0.10.8` from merged commit `4416ed0`, Release mode with strict warning flags, and frozen binaries. Formal and repeat timing workers had diagnostics disabled.

macOS ARM64 passed 176 diagnostic and recorded-runtime checks and 205 in a separate public and process-recovery selection. Linux ARM64 passed 179 diagnostic and recorded-runtime checks and 213 in a separate public and process-recovery selection. These include scan-budget yields, all four selection policies, live and reopened Sources, committed envelope validation, publishing and retry, ownership interruption, and borrowed references across segmented storage. Strict replay verified 16,865,024 measured deliveries across 552 timed trials, including smoke and stock controls, and reproduced both figures from the archived samples.

[Archive and replay](ARCHIVE.md)
