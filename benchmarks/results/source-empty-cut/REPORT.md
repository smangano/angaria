# Reusing an empty Source input at an unchanged producer tail

On Linux ARM64, one hot input and seven mostly idle inputs with separate producers gained **24.5% completed throughput in None** and **15.7% in Required**. The consumer used **19.7%** and **13.6%** less CPU per completed message, respectively. Primary-input p99 was effectively flat in None and rose 1.8% in Required. macOS ARM64 merits a quieter Required single-input check. Throughput fell 7.3% in the main run and 4.5% in the repeat, and the p99 increase did not recur. [Linux x86-64 follow-up](X86.md)

## What changed

The Source remembers an empty result after a successful reliable-input poll. A later multi-input decision can reuse it when the same producer tail is acquired and the ring has no new descriptor hint for that input. The Source still reads hints before acquiring the tails. Recovery clears cached observations, release clears the rewound input's observation, and loss-tolerant inputs keep their existing scan. The existing finite cut and 32-record scan budget still apply. This changes private receive work, so the public API, mapped format, and primer examples still apply. [Candidate patch](candidate.patch)

A focused Strict test checks the mechanism in both acknowledgment modes. With two higher-priority inputs idle, receiving from the hot input still requires three tail acquisitions and now requires one cursor poll instead of three. Publishing to either idle producer can advance its tail. The test wakes the second input and verifies that it preempts the hot one and delivers the expected sequence.

## Measurement

The baseline is merged `milestone-10` commit `9f3e8f0714e4933f99ccc2c9f181296825b08f5a` (0.10.9). Both executables were built with diagnostics off, from the same release settings per host. Every main cell has six matched pairs with alternating arm order. Tests use separate producer and consumer processes, the public API, RoundRobin, 64-byte binary payloads, and 64 Queue credits. The primary input sends 8,192 measured messages and each secondary sends either 8,192 (balanced) or 128 (64:1). Each input warms with 512 messages. In Required, a completion includes acknowledgment. Delivery latency starts at the actual offer, so it includes queueing and is sensitive to scheduling. Worst-input p99 is the maximum of the individual inputs' p99s within each trial.

Linux ARM64 used GCC on Linux ARM64 with pinned actors. macOS ARM64 used Apple clang on an M3 Ultra with unpinned actors. macOS ARM64's second preflight snapshot showed 71.4% idle before the main pass, 63.5% before its stock control, 79.7% before the single-input repeat, and 74.2% before that repeat's stock control. Media analysis and Codex workers were active. The four-pair stock control for macOS ARM64 eight-distinct Required skew registered +46.0% throughput, so that cell alone cannot establish the size of a macOS ARM64 gain.

## Main results

Values are medians of the paired percentage changes from stock. Higher throughput and lower latency and CPU time are favorable.

| Host | Topology | Ack | Completed throughput | Primary-input p99 | Worst-input p99 | Consumer CPU/message |
|---|---|---|---:|---:|---:|---:|
| Linux ARM64 | 1 input | None | +0.2% | −0.1% | −0.1% | −0.2% |
| Linux ARM64 | 1 input | Required | +0.5% | −2.1% | −2.1% | −0.5% |
| Linux ARM64 | 2 distinct, 64:1 | None | +3.9% | −0.1% | +0.6% | −3.8% |
| Linux ARM64 | 2 distinct, 64:1 | Required | +2.3% | +1.1% | +1.4% | −2.2% |
| Linux ARM64 | 8 distinct, 64:1 | None | +24.5% | −0.2% | −0.7% | −19.7% |
| Linux ARM64 | 8 distinct, 64:1 | Required | +15.7% | +1.8% | +1.5% | −13.6% |
| Linux ARM64 | 8 distinct, balanced | None | −0.4% | 0.0% | 0.0% | +0.4% |
| Linux ARM64 | 8 distinct, balanced | Required | −0.3% | +1.2% | +1.2% | +0.3% |
| Linux ARM64 | 8 shared, 64:1 | None | +6.3% | −5.8% | −5.8% | −5.9% |
| Linux ARM64 | 8 shared, 64:1 | Required | +0.2% | −0.4% | −1.7% | −0.2% |
| macOS ARM64 | 1 input | None | −8.8% | +10.8% | +10.8% | +9.5% |
| macOS ARM64 | 1 input | Required | −7.3% | +9.1% | +9.1% | +6.0% |
| macOS ARM64 | 2 distinct, 64:1 | None | +19.0% | +2.6% | +0.7% | −15.5% |
| macOS ARM64 | 2 distinct, 64:1 | Required | −0.1% | +12.8% | +14.2% | +1.0% |
| macOS ARM64 | 8 distinct, 64:1 | None | +4.1% | −5.5% | −11.1% | −4.5% |
| macOS ARM64 | 8 distinct, 64:1 | Required | +12.8% | −3.1% | −3.7% | −10.0% |
| macOS ARM64 | 8 distinct, balanced | None | −1.5% | −1.2% | −1.1% | +1.6% |
| macOS ARM64 | 8 distinct, balanced | Required | −0.2% | −0.3% | −0.3% | −1.1% |
| macOS ARM64 | 8 shared, 64:1 | None | +2.9% | −12.7% | −12.7% | −2.7% |
| macOS ARM64 | 8 shared, 64:1 | Required | +6.8% | −4.9% | +10.1% | −5.2% |

All six Linux ARM64 pairs for eight distinct, skewed inputs gained throughput and used less consumer CPU in each acknowledgment mode. The throughput medians moved from 496.3 to 618.2 thousand completions/s in None and from 333.6 to 387.0 thousand completions/s in Required. The corresponding stock-control throughput changes were −0.7% and +0.8%. The two-input gains were smaller. The balanced eight-input case put every producer to work and changed throughput by less than 0.5% in both modes. Eight skewed inputs sharing one producer still had a clear None gain, with 6.3% higher throughput and lower p99 and CPU in every pair. Required shared skew was essentially flat on Linux ARM64, with a +10.1% worst-input p99 result on macOS ARM64 despite a lower primary-input p99.

![Paired completed throughput and primary-input delivery p99](throughput-latency.png)

![Paired consumer CPU per completed message and worst-input delivery p99](consumer-cpu-tail.png)

## macOS ARM64 single-input repeat

| Ack | Completed throughput | Stock/stock throughput | Delivery p99 | Stock/stock p99 | Consumer CPU/message |
|---|---:|---:|---:|---:|---:|
| None | −0.2% | −0.3% | −7.2% | +12.5% | +0.4% |
| Required | −4.5% | +0.5% | −1.9% | +2.4% | +0.8% |

The Required throughput sign was negative in five of six pairs in both passes. The four repeat stock-control pairs ranged from −28.8% to +8.3%. Single-input receives use a separate selection path, so the measurements leave the cause open. A quiet macOS ARM64 repeat and a release disassembly comparison of the single-input path would help distinguish environmental noise from a binary layout effect. An x86-64 qualification should cover the same one-input, balanced, and skewed workloads and add a low-depth latency case.

## Validation and evidence

The selected producer-log, recorded runtime, Source, EventFd, recovery and performance tests passed on both hosts (540 CTest entries on macOS ARM64 and 551 on Linux ARM64). Replay verified 508 trials and 8,386,208 measured messages across collected cohorts, including the initial Linux ARM64 pass with identical executable hashes and macOS ARM64's single-input follow-up. The initial Linux ARM64 pass is preserved as a separate stock-only record. The candidate was recompiled after updating source modification times. Both host bundles were copied to the archive, checksum-verified there, and replayed from the restored bytes. [Archive and replay](ARCHIVE.md)
