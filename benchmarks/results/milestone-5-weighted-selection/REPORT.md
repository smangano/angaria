# WeightedRandom Source selection results

The Linux timing ran in an Ubuntu 24.04 ARM64 Docker VM on an ARM64 macOS host. Both Release builds used GCC 13.3, `-Wall -Wextra -Werror` and diagnostics off for timing. The Step 5.4 baseline and Step 5.5 candidate used the same adapter, 64-byte payloads, ring capacity 8 and 4:1 primary-to-secondary offered volumes. We used three rotations per broad timing cell with incomplete profile-position balance. Each role ran as a separate process. The collector checked complete accepted, delivered and acknowledged populations, per-input order, payload bytes, process identity and the clock barrier.

The timed WeightedRandom cohorts used explicit seed zero. Correctness-only preflight used the maximum unsigned 64-bit seed and checked both acknowledgment modes with one or eight inputs. The exact runtime and adapter source hashes are in each cohort manifest. The [qualification plan](README.md) defines the workload and expected direction. The [archive instructions](ARCHIVE.md) describe source reconstruction and raw restoration.

The study retained **382 attempts**: 144 control, 216 candidate, 12 preflight and 10 alternating regression probes. Every run completed and was reconstructed from the copied raw data. The preflight samples are separate from the performance comparison.

## Eight-input service under skew

These are medians across three runs of each profile on the 0.5.5 candidate. The last Queue has weight 1 in the WeightedRandom profiles and priority 1 in the other Angaria profiles.

| Layout | Required policy or transport | Completed messages/s | Input 0 delivery p99 (µs) | Last Queue delivery p99 (µs) | Last Queue share of first half |
| --- | --- | ---: | ---: | ---: | ---: |
| Distinct | Strict | 929,000 | 18.3 | 577.3 | 3.89% |
| Distinct | Fair | 935,000 | 43.9 | 188.0 | 9.09% |
| Distinct | WeightedRandom | 954,000 | 46.3 | 210.7 | 8.86% |
| Distinct | nanomsg | 2,076,000 | 1,114.5 | 1,164.9 | 12.50% |
| Shared | Strict | 566,000 | 6.9 | 230.8 | 9.04% |
| Shared | Fair | 606,000 | 59.8 | 135.8 | 9.07% |
| Shared | WeightedRandom | 624,000 | 63.9 | 177.2 | 9.09% |
| Shared | nanomsg | 1,266,000 | 693.1 | 75.4 | 9.25% |

For distinct producers, WeightedRandom served more low-rank traffic early than Strict. It lowered the last Queue's p99 while increasing high-rank latency. Both layouts showed higher WeightedRandom p99 than Fair for these two inputs. With none acknowledgment, eight distinct inputs completed 1.416 M/s with WeightedRandom and 1.431 M/s with Fair, while last-Queue p99 rose from 94 to 128 µs. With an isolated single distinct input, Required WeightedRandom completed 1.367 M/s and Strict completed 1.372 M/s. This preserves broadly similar singleton throughput on this run. Service shares reflect the observed readiness and offered traffic. The configured probability is tested under controlled readiness.

Nanomsg completed more messages per second in these observations. Its buffering and lack of producer recording or processing acknowledgment change what that throughput represents. The [candidate comparison table](linux-weighted/comparison.csv) includes per-input throughput and latency, both acknowledgment modes and every offered topology. The [distinct throughput plot](linux-weighted/distinct-aggregate_completed_per_second.svg) and [shared throughput plot](linux-weighted/shared-aggregate_completed_per_second.svg) retain individual attempt values.

## Existing-policy regressions

Across 48 matched Strict, RoundRobin and Fair throughput cells, the median percent change was **+0.08%**, with cell changes from **−6.93% to +5.21%**. The lowest result was one shared-producer input with RoundRobin Required, **1.265 to 1.177 M/s**. Across 180 per-input cells the median changes in p50 and p99 were near zero. Individual p99 changes ranged from **−71.68% to +39.63%**. The largest relative increase was one shared-producer input with Strict None, **4.625 to 6.458 µs**. Several low-rank eight-input shared Fair Required cells also gained about 30 µs at p99. Short runs in a VM cannot attribute every result to the runtime.

The alternating two-distinct-input Strict Required probe reproduced the low-rank tail concern. Median low-rank p99 rose from **513 to 833 µs** and was higher in **four of five** pairs. The ranges overlapped, **447–861 µs** before and **442–857 µs** after. Median p50 fell from **6.750 to 6.584 µs** and throughput rose from **1.192 to 1.198 M/s**. Both revisions had a longest low-rank service gap of 512 intervening high-rank messages in each run. Those stretches took roughly 0.41–0.46 ms. Some near-tail messages were already accepted in under 2 µs and waited about two such stretches before delivery, on both revisions. This localizes the tail to waiting behind high-rank deliveries. The runs do not establish what moved the p99 between one and two stretches.

## Correctness and work bounds

Linux ARM64 strict Release passed **984/984** CTest cases, including named-policy and seed admission, weighted service with specified readiness, interrupted draw commitment, token behavior, seed replay and lesson 19. A separate diagnostics-enabled build passed all six public runtime performance tests. It checked zero hot-path allocations, native metadata operations, direct PID queries and administrative gate work for the covered policy cases across both acknowledgment modes, 1/2/4/8 inputs, both producer layouts and warm/reopened Sources.

WeightedRandom resolves complete readiness under finite producer cuts. A single ready input consumes no draw. Multiple ready inputs pay a weight scan and an unbiased draw with expected constant draw count. Required acknowledgment stores the post-draw state in the same commit as delivery. The process runs measure the net cost, including transport and acknowledgment, and the warmed-path guard checks prohibited work independently.
