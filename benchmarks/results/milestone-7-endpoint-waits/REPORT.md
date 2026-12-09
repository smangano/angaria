# Step 7.4 endpoint waits on macOS ARM64 and Linux ARM64

Step **7.4** (framework **0.7.4**) adds cancelable receive and Linux EventFd. Linux ARM64's median idle receiver CPU fell from **99.96% with Spin to 0.49% with EventFd**. For sparse single-input 64-byte messages, EventFd used **3.23% CPU in None mode** and **4.65% in Required mode**, compared with about **100%** for Spin. Delivery p99 rose from **49.42 to 346.49 µs** in None mode and **48.46 to 395.33 µs** in Required mode. Classic nanomsg measured **335.45 µs** delivery p99 at **5.36%** CPU in that workload.

For sustained single-input 64-byte messages on Linux ARM64, EventFd used about one receiver core. None throughput was **761.44 vs. 781.20 k messages/s** for Spin, and Required throughput was **403.93 vs. 428.54 k messages/s**. The sustained measurements show a throughput cost when the consumer has work continuously.

## Existing Spin paths

The six-round matched revisions found consistent sustained Spin regressions on Linux ARM64. Both direct throughput regressions appeared in every round. In the two-input case, delivery p99 rose in every None round and varied in Required mode. All rows are for 64-byte payloads.

| Host | Inputs | Mode | Paired throughput change | Baseline delivery p99 (µs) | Candidate delivery p99 (µs) | Paired delivery p99 change |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | 1 | None | −4.1% | 85.34 | 89.90 | +5.4% |
| Linux ARM64 | 1 | Required | −3.2% | 185.93 | 190.83 | +2.2% |
| Linux ARM64 | 2 | None | −2.9% | 194.95 | 203.41 | +4.5% |
| Linux ARM64 | 2 | Required | −3.6% | 366.37 | 376.01 | +3.2% |
| macOS ARM64 | 1 | None | −3.6% | 29.50 | 33.00 | +8.4% |
| macOS ARM64 | 1 | Required | −4.5% | 187.00 | 185.00 | −5.1% |
| macOS ARM64 | 2 | None | −0.5% | 66.50 | 72.00 | +6.9% |
| macOS ARM64 | 2 | Required | −1.9% | 281.50 | 308.00 | −1.7% |

On macOS ARM64, sustained direct None delivery p99 rose in all six pairs, by **3.1% to 13.8%**. A separate 32-attempt test reused the same executables. In None mode, the zero-timeout p99 rose from **27 to 30 µs** and the finite-wait p99 rose from **31 to 32 µs**. Paired throughput fell **3.85%** with a zero timeout and **1.34%** with a finite wait. The zero-timeout call skips deadline clock reads, so those reads cannot explain the whole change. The follow-up measures the combined path, which also includes the new Source operation reservation and probe result. The measurements do not isolate the cost of either change.

## Wake and cancellation behavior

For sparse single-input 64-byte messages on Linux ARM64, the first message of each eight-message burst measured **285.51 µs** p99 with EventFd in None mode and **348.85 µs** in Required. The other seven messages measured **358.11 µs** and **406.19 µs** respectively. The highest EventFd sample in the breakdown was **499.83 µs**. The recorded sparse tail lies well below the **10 ms** watchdog interval. The arrival-to-delivery samples do not isolate the kernel wake, scheduling or subsequent delivery costs.

In the focused empty-Source test on Linux ARM64, EventFd's deadline overshoot p99 was **73.22 µs** and stop-to-return p99 was **322.69 µs**. Spin measured **0.88 µs** and **22.56 µs** respectively. macOS ARM64 Spin used **99.48%** CPU while idle and measured **0.44 µs** deadline overshoot p99 and **77.65 µs** stop-to-return p99. The forced post-commit producer-death test separately verifies that the watchdog finds a committed message without a signal.

[Archived figure · Consumer CPU and delivery p99 on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-7-endpoint-waits)

The figure shows the single-input 64-byte workload. EventFd uses hatched bars and is available on Linux. The blank macOS ARM64 positions indicate unavailable lanes.

## What was measured

Uninstrumented Release binaries used the same comparison adapter on the **0.7.3** staging baseline (`9171f24`) and **0.7.4** runtime under test (`2e48d8f`). macOS ARM64 compares Spin and nanomsg. Linux ARM64 compares Spin, EventFd and classic nanomsg 1.3.0 IPC, with consumer CPU 3 and producers on CPUs 2 and 4. Every measured Source uses RoundRobin. One or two independent producer processes send fixed Binary payloads through 64-credit Queues. Angaria Required includes application acknowledgment and retained publication bytes. Angaria None retains the publication bytes and returns borrowed payloads without a processing token. The nanomsg lane measures delivered payloads over local IPC.

Six rotations vary scenario and lane order. Sustained tests cover 64-, 256- and 1,024-byte single-input streams and a 64-byte two-input stream. Sparse tests offer eight-message bursts every 2 ms for a single 64-byte input and two 256-byte inputs. The runner checks completed message counts, payload hashes, publication identities, Queue sequences and applicable acknowledgment outcomes from the independent roles. Warmup is excluded. Consumer CPU uses process CPU time divided by measured phase wall time. About 100% represents one busy CPU core.

Tables show medians across runs. On multiple inputs, each run contributes its worst input delivery and acknowledgment p99. A paired percentage is the median of the per-round candidate/baseline changes. For the empty Source measurement, the worker records actual receive-call duration, process CPU and stop-to-return intervals. Treat its p99 deadline overshoot and cancellation sample distributions as separate metrics from delivery latency.

The expected direction was lower idle CPU and prompt wakeups with EventFd, with stable Spin controls. The tests and these samples establish the measured behavior on these hosts. The 10 ms recheck is the watchdog interval, and the operating system controls scheduling delay.

## Correctness and raw evidence

macOS ARM64 passed **1,224/1,224** strict Release tests. Linux ARM64 passed **1,234/1,234**. Both used `-Wall -Wextra -Werror` and diagnostics. Linux ARM64 repeated ten EventFd and Linux configuration cases eight times each. Deterministic checkpoints exercise commits before arm, during multi-input arm and between recheck and poll. They check notification after direct send and Publishing, including Partial retry, and recovery when a producer is killed after commit. The independent process tests check same-claim reopen and owner replacement. Additional tests cover interrupted polling, exhausted cancellation descriptors, borrowed data, Required tokens, and conflicting operations. [Runnable primer lesson](../../../docs/primer.md#24-cancel-a-receive-during-shutdown)

The strict runner reconstructed **150 macOS ARM64** and **228 Linux ARM64** qualification attempts, covering **4,497,408** verified measured transport deliveries across all revisions and backends. It also reconstructed **25 macOS ARM64** and **38 Linux ARM64** smoke attempts and **32 macOS ARM64** zero-versus-finite follow-up attempts. The raw archive retains setup failures as well as all successful attempts. [Archive and reproduction](ARCHIVE.md) · [Source and measurement provenance](provenance.json)

<details>
<summary>Complete matched measurements and paired ranges</summary>

### Matched delivery

| Host | Workload | Mode | Verified throughput (k messages/s) | Worst input delivery p99 (µs) | Worst input acknowledgment p99 (µs) | Consumer CPU (%) |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Sparse, 1 input, 64 B | nanomsg | 3.99 | 83.00 | — | 2.48 |
| macOS ARM64 | Sparse, 1 input, 64 B | Required Spin | 3.99 | 23.50 | 24.00 | 99.28 |
| macOS ARM64 | Sparse, 1 input, 64 B | None Spin | 3.99 | 30.50 | — | 99.28 |
| macOS ARM64 | Sparse, 2 inputs, 256 B | nanomsg | 7.98 | 134.50 | — | 3.84 |
| macOS ARM64 | Sparse, 2 inputs, 256 B | Required Spin | 7.98 | 307.50 | 308.50 | 99.34 |
| macOS ARM64 | Sparse, 2 inputs, 256 B | None Spin | 7.98 | 39.00 | — | 99.35 |
| macOS ARM64 | Sustained, 1 input, 1,024 B | nanomsg | 557.66 | 247.50 | — | 99.99 |
| macOS ARM64 | Sustained, 1 input, 1,024 B | Required Spin | 389.98 | 116.00 | 118.00 | 98.88 |
| macOS ARM64 | Sustained, 1 input, 1,024 B | None Spin | 379.00 | 46.50 | — | 98.36 |
| macOS ARM64 | Sustained, 1 input, 256 B | nanomsg | 1085.25 | 15.00 | — | 100.01 |
| macOS ARM64 | Sustained, 1 input, 256 B | Required Spin | 878.73 | 92.00 | 92.50 | 98.85 |
| macOS ARM64 | Sustained, 1 input, 256 B | None Spin | 1036.53 | 49.00 | — | 98.83 |
| macOS ARM64 | Sustained, 1 input, 64 B | nanomsg | 1367.63 | 10.00 | — | 99.98 |
| macOS ARM64 | Sustained, 1 input, 64 B | Required Spin | 1148.55 | 185.00 | 185.50 | 94.27 |
| macOS ARM64 | Sustained, 1 input, 64 B | None Spin | 1600.25 | 33.00 | — | 98.39 |
| macOS ARM64 | Sustained, 2 inputs, 64 B | nanomsg | 3268.30 | 189.50 | — | 100.05 |
| macOS ARM64 | Sustained, 2 inputs, 64 B | Required Spin | 1208.58 | 308.00 | 308.00 | 94.61 |
| macOS ARM64 | Sustained, 2 inputs, 64 B | None Spin | 1867.71 | 72.00 | — | 99.24 |
| Linux ARM64 | Sparse, 1 input, 64 B | nanomsg | 4.00 | 335.45 | — | 5.36 |
| Linux ARM64 | Sparse, 1 input, 64 B | Required Spin | 4.00 | 48.46 | 49.26 | 99.97 |
| Linux ARM64 | Sparse, 1 input, 64 B | Required EventFd | 4.00 | 395.33 | 403.59 | 4.65 |
| Linux ARM64 | Sparse, 1 input, 64 B | None Spin | 4.00 | 49.42 | — | 99.98 |
| Linux ARM64 | Sparse, 1 input, 64 B | None EventFd | 4.00 | 346.49 | — | 3.23 |
| Linux ARM64 | Sparse, 2 inputs, 256 B | nanomsg | 7.99 | 266.49 | — | 9.39 |
| Linux ARM64 | Sparse, 2 inputs, 256 B | Required Spin | 8.00 | 44.14 | 45.54 | 99.98 |
| Linux ARM64 | Sparse, 2 inputs, 256 B | Required EventFd | 7.99 | 407.85 | 410.99 | 9.28 |
| Linux ARM64 | Sparse, 2 inputs, 256 B | None Spin | 8.00 | 36.26 | — | 99.98 |
| Linux ARM64 | Sparse, 2 inputs, 256 B | None EventFd | 7.99 | 363.19 | — | 6.21 |
| Linux ARM64 | Sustained, 1 input, 1,024 B | nanomsg | 214.97 | 534.45 | — | 99.93 |
| Linux ARM64 | Sustained, 1 input, 1,024 B | Required Spin | 189.36 | 374.97 | 378.63 | 99.95 |
| Linux ARM64 | Sustained, 1 input, 1,024 B | Required EventFd | 184.31 | 390.13 | 393.99 | 99.92 |
| Linux ARM64 | Sustained, 1 input, 1,024 B | None Spin | 231.87 | 44.28 | — | 99.96 |
| Linux ARM64 | Sustained, 1 input, 1,024 B | None EventFd | 226.94 | 45.26 | — | 98.13 |
| Linux ARM64 | Sustained, 1 input, 256 B | nanomsg | 460.43 | 22.26 | — | 99.94 |
| Linux ARM64 | Sustained, 1 input, 256 B | Required Spin | 341.93 | 234.01 | 235.37 | 99.95 |
| Linux ARM64 | Sustained, 1 input, 256 B | Required EventFd | 324.56 | 240.45 | 241.87 | 99.87 |
| Linux ARM64 | Sustained, 1 input, 256 B | None Spin | 531.26 | 127.86 | — | 99.96 |
| Linux ARM64 | Sustained, 1 input, 256 B | None EventFd | 523.35 | 130.48 | — | 99.89 |
| Linux ARM64 | Sustained, 1 input, 64 B | nanomsg | 619.69 | 23.68 | — | 99.97 |
| Linux ARM64 | Sustained, 1 input, 64 B | Required Spin | 428.54 | 190.83 | 191.62 | 99.94 |
| Linux ARM64 | Sustained, 1 input, 64 B | Required EventFd | 403.93 | 200.57 | 201.41 | 99.94 |
| Linux ARM64 | Sustained, 1 input, 64 B | None Spin | 781.20 | 89.90 | — | 99.96 |
| Linux ARM64 | Sustained, 1 input, 64 B | None EventFd | 761.44 | 92.62 | — | 99.92 |
| Linux ARM64 | Sustained, 2 inputs, 64 B | nanomsg | 744.84 | 936.03 | — | 99.89 |
| Linux ARM64 | Sustained, 2 inputs, 64 B | Required Spin | 395.51 | 376.01 | 376.89 | 99.95 |
| Linux ARM64 | Sustained, 2 inputs, 64 B | Required EventFd | 373.27 | 399.51 | 400.35 | 99.93 |
| Linux ARM64 | Sustained, 2 inputs, 64 B | None Spin | 707.57 | 203.41 | — | 99.95 |
| Linux ARM64 | Sustained, 2 inputs, 64 B | None EventFd | 697.73 | 201.93 | — | 99.91 |

### Empty Source

| Host | Wait | Idle consumer process CPU (%) | Deadline overshoot p99 (µs) | Stop-to-return p99 (µs) |
| --- | --- | ---: | ---: | ---: |
| macOS ARM64 | Spin | 99.48 | 0.44 | 77.65 |
| Linux ARM64 | EventFd | 0.49 | 73.22 | 322.69 |
| Linux ARM64 | Spin | 99.96 | 0.88 | 22.56 |

### Same-host revision controls

| Host | Workload | Spin mode | 0.7.3 throughput (k messages/s) | 0.7.4 throughput (k messages/s) | Paired throughput change | 0.7.3 delivery p99 (µs) | 0.7.4 delivery p99 (µs) | Paired p99 change |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Sustained, 1 input, 64 B | None | 1651.00 | 1600.25 | -3.6% (-12.1% to +0.2%) | 29.50 | 33.00 | +8.4% (+3.1% to +13.8%) |
| macOS ARM64 | Sustained, 1 input, 64 B | Required | 1186.05 | 1148.55 | -4.5% (-6.5% to +1.5%) | 187.00 | 185.00 | -5.1% (-31.8% to +188.6%) |
| macOS ARM64 | Sparse, 1 input, 64 B | None | 3.99 | 3.99 | +0.0% (-0.2% to +0.1%) | 29.00 | 30.50 | -3.6% (-74.3% to +227.3%) |
| macOS ARM64 | Sparse, 1 input, 64 B | Required | 3.99 | 3.99 | -0.0% (-0.2% to +0.1%) | 41.50 | 23.50 | -19.0% (-74.4% to +30.0%) |
| macOS ARM64 | Sustained, 2 inputs, 64 B | Required | 1242.49 | 1208.58 | -1.9% (-8.4% to +9.1%) | 281.50 | 308.00 | -1.7% (-50.7% to +73.5%) |
| macOS ARM64 | Sustained, 2 inputs, 64 B | None | 1895.04 | 1867.71 | -0.5% (-14.2% to +22.9%) | 66.50 | 72.00 | +6.9% (-35.1% to +10.6%) |
| Linux ARM64 | Sustained, 1 input, 64 B | None | 811.70 | 781.20 | -4.1% (-5.1% to -3.2%) | 85.34 | 89.90 | +5.4% (+3.0% to +6.0%) |
| Linux ARM64 | Sustained, 1 input, 64 B | Required | 441.76 | 428.54 | -3.2% (-3.6% to -2.5%) | 185.93 | 190.83 | +2.2% (+1.6% to +5.3%) |
| Linux ARM64 | Sparse, 1 input, 64 B | None | 4.00 | 4.00 | -0.0% (-0.1% to +0.0%) | 35.76 | 49.42 | +29.0% (-60.1% to +301.2%) |
| Linux ARM64 | Sparse, 1 input, 64 B | Required | 4.00 | 4.00 | +0.0% (-0.1% to +0.1%) | 65.44 | 48.46 | -7.8% (-43.0% to +73.5%) |
| Linux ARM64 | Sustained, 2 inputs, 64 B | None | 723.52 | 707.57 | -2.9% (-5.6% to -0.2%) | 194.95 | 203.41 | +4.5% (+0.9% to +7.6%) |
| Linux ARM64 | Sustained, 2 inputs, 64 B | Required | 411.58 | 395.51 | -3.6% (-4.8% to -2.7%) | 366.37 | 376.01 | +3.2% (-1.0% to +4.1%) |

</details>
