# Native-width progress encoding qualification

**Qualify the inlined encoder for 0.10.7.** On two independent Intel VMs it raised saturated Required throughput by **3.3–3.9%** and lowered offer-to-acknowledgment p99 by **1.7–3.4%** across fixed and mixed messages. The earlier macOS ARM64 None-mode 7% p99 increase did not repeat. Paced mixed Intel traffic showed a smaller, inconsistent tail effect. [Linux graph](linux-x86.png) · [Archived figure · macOS ARM64 None graph](../HISTORICAL-FIGURES.md#native-width-progress)

In Required mode, issuing a delivery and acknowledging processing each publish a 512-byte recovery image. The change writes its 16- and 64-bit fields using fixed-size `memcpy` on little-endian hosts. It preserves the byte-oriented fallback for other byte orders. The image format, publication barriers, and full live 64-byte receipt comparison use their existing paths. The shared helper handles unaligned offsets. A golden-byte test checks both field widths and the surrounding bytes. [Encoder](../../../src/recorded_progress.cpp) · [Byte helper](../../../include/angaria/detail/byte_operations.h) · [Test](../../../test/test_shared_helpers.cpp)

## Linux x86-64

On the hosted Intel Xeon 6975P-C with GCC 13.3, the first implementation made isolated issue and acknowledgment faster but lowered saturated Required throughput in 11 of 12 pairs for each payload shape across two VMs. Disassembly exposed a five-byte helper that performed one store and returned. GCC emitted 45 static calls to it in the publication function, including calls on alternative paths. The refinement requests inlining on compilers supporting `gnu::always_inline`. The 45 calls disappear. The complete publication function went from 661 static instructions in stock to 483 in the original candidate and 368 in the refined candidate. [Original code generation](x86-codegen.json) · [Inlined code generation](inline-codegen.json)

| Saturated Required | Payload | Stock completed (kmsg/s) | Candidate completed (kmsg/s) | Paired throughput change | Stock offer-to-ACK p99 (µs) | Candidate offer-to-ACK p99 (µs) | Paired p99 change |
|---|---|---:|---:|---:|---:|---:|---:|
| Original · VM 1 | 64 B | 988.3 | 962.8 | −3.36% | 95.58 | 97.88 | +2.56% |
| Original · VM 1 | Mixed | 963.0 | 929.6 | −4.69% | 97.31 | 99.80 | +3.16% |
| Original · VM 2 | 64 B | 1,029.1 | 1,002.6 | −2.92% | 88.35 | 89.04 | +1.78% |
| Original · VM 2 | Mixed | 993.6 | 942.9 | −5.06% | 92.84 | 96.39 | +3.51% |
| Inlined · VM 3 | 64 B | 1,000.8 | 1,038.3 | +3.75% | 96.76 | 95.48 | −1.99% |
| Inlined · VM 3 | Mixed | 968.5 | 1,010.4 | +3.93% | 98.24 | 94.95 | −3.43% |
| Inlined · VM 4 | 64 B | 1,008.8 | 1,046.6 | +3.94% | 92.64 | 90.72 | −1.69% |
| Inlined · VM 4 | Mixed | 966.4 | 1,009.2 | +3.34% | 96.47 | 93.02 | −3.18% |

Each VM ran six stock/candidate pairs per workload and six fixed Required stock/stock pairs. Stock and candidate shared the same compiler, Release flags, verified precomputed-payload worker, 64 Queue credits and start barrier. Producer and consumer were pinned to vCPUs 2 and 3 on distinct cores reported by the guest. Each attempt verified 65,536 measured deliveries after 512 warmups. Mixed sizes cycled through 64, 129, 511 and 1,024 bytes. Throughput counts verified deliveries over the interval through completion of both workers. ACK p99 runs from actual offer to completion of processing acknowledgment. Percentages are medians of changes within a round. Each absolute column is the median of that arm’s six runs.

![Paired changes in saturated Required and None performance across independent hosted Linux x86-64 comparisons](linux-x86.png)

| Inlined, fixed-rate Required | Payload | Actual offer-to-ACK p99 change | Scheduled offer-to-ACK p99 change | Completed throughput change |
|---|---|---:|---:|---:|
| Inlined · VM 3 | 64 B · 681.7k offers/s | −6.32% | −2.82% | ≈0.00% |
| Inlined · VM 3 | Mixed · 427.9k offers/s | −5.17% | −0.92% | ≈0.00% |
| Inlined · VM 4 | 64 B · 681.7k offers/s | −6.26% | −1.99% | ≈0.00% |
| Inlined · VM 4 | Mixed · 427.9k offers/s | +1.47% | +0.01% | ≈0.00% |

At saturation the final Intel builds lowered consumer CPU per completion by 3.2–3.8%. The fixed Required stock/stock control changed throughput by −0.14% and +0.003% on the two final VMs. One stock/stock pair moved ACK p99 by +28%. Showing the pairs retains this outlier. At the fixed offered mixed rate, actual-offer-to-ACK p99 improved 5.17% on VM 3 and rose 1.47% on VM 4. The scheduled-offer measurement includes producer lateness. The offered rate limits completed throughput in the paced cells. The companion direct fixture measures the progress-store call in isolation. Its four pairs per host each measured 32,768 operations after warmup. Stock and candidate used the same timer. Both call timings include the clock-read cost.

| Inlined, direct fixture | Operation | Stock mean (ns/call) | Candidate mean (ns/call) | Median paired change |
|---|---|---:|---:|---:|
| Inlined · VM 3 | Issue | 175.1 | 148.2 | −15.56% |
| Inlined · VM 3 | Acknowledge | 161.5 | 136.1 | −15.74% |
| Inlined · VM 4 | Issue | 172.7 | 147.2 | −15.06% |
| Inlined · VM 4 | Acknowledge | 158.2 | 132.8 | −16.12% |

The uninstrumented consumer timeline also changed direction. In the first original VM, mean fixed-message time from receipt observation through payload verification and ACK rose 6.4%. The final VMs measured reductions of 5.5% and 7.5% in that same interval. This comparison includes work outside the private encoder. Each linked JSON includes all per-round metrics and the corresponding stock controls.

[Original VM 1](linux-results.json) · [Original VM 2](repeat-results.json) · [Inlined VM 3](inline-results.json) · [Inlined VM 4](inline-repeat-results.json)

## Linux ARM64

On Linux ARM64, GCC 11.4 already inlined the first candidate. Rebuilding both benchmark workers after the refinement produced byte-identical executables to the previously timed candidate. Stock rebuilt identically as well. Strict replay of the original 72 transport trials and eight direct trials reproduced **+9.51% fixed and +8.44% mixed saturated Required throughput**, and **−6.81% fixed and −6.55% mixed offer-to-ACK p99**. These figures come from the original runs. Fresh verification also checked the bytes of both executables across builds and ran 317 targeted tests on the refined source. [Binary identities and replay](neo-inline.json) · [Original report and graphs](https://github.com/smangano/angaria/blob/03a280d4141b1bfdf61a8fc9ff7f3326c282bedf/benchmarks/results/required-progress-publication/REPORT.md)

## Why macOS ARM64 None-mode delivery p99 moved

The previous fixed 64-byte, saturated RecoverFromLog/None study measured a rise in delivery p99 from **28 to 30 µs**. We repeated its exact stock and candidate executables twice. Each new cohort contained eight stock/candidate pairs and eight pairs using the stock binary in both positions. Each attempt used 64 Queue credits and 131,072 measured deliveries after 512 warmups. Cohort and build order were counterbalanced. The M3 Ultra was unpinned. Immediately before the two new cohorts, macOS ARM64 was 79.7% and 74.3% idle in aggregate, with media analysis and Codex processes active. [Per-pair measurements, split timings and controls](mac-results.json)

| Fixed None, macOS ARM64 | Stock delivery p99 (µs) | Candidate delivery p99 (µs) | Paired p99 change | Stock/stock paired p99 change | Paired completed-throughput change |
|---|---:|---:|---:|---:|---:|
| Earlier run | 28.0 | 30.0 | +7.02% | +1.72% | −1.25% |
| Repeat 1 | 28.5 | 29.0 | 0.00% | 0.00% | +1.52% |
| Repeat 2 | 28.5 | 28.0 | +1.72% | 0.00% | +2.59% |

Each p99 column shows the median of the build's run-level p99s. Percentage columns compare the two runs *within* each round, then take the median of those changes. Across the 16 new stock/candidate pairs, p99 increased in seven, fell in six, and tied in three. The original two-microsecond difference appeared between producer return and consumer observation. That interval's p99 was **27 versus 29 µs** in the original cohort and **28 versus 28 µs** in each repeat. Producer send p99 was **2 µs** for both builds in the original run. For messages at the original delivery p99, the median number of earlier offers still unobserved when the producer started the offer was 62 in both builds, close to the 64-credit limit. The timestamp intervals describe a pipelined system and their percentiles do not add.

[Archived figure · macOS ARM64 fixed 64-byte None-mode paired changes in delivery p99 and completed throughput](../HISTORICAL-FIGURES.md#native-width-progress)

Four separate untimed runs checked whether this workload actually publishes a recovery image while delivering messages. At ready, after 512 warmups, and after 4,096 further deliveries, the entire None progress file stayed byte-identical at generation **1 → 1 → 1** in both builds. Required advanced **1 → 1,025 → 9,217** in both builds, two generations per delivery. The single-input RecoverFromLog/None receive path returns credit without issuing or acknowledging a token. AllowLoss gap handling uses a different path. [Probe and verifier](mac_qualification.py)

The macOS ARM64 linker moved public send and receive by 128 bytes. Eleven inspected worker and runtime functions on the None route retained their instruction counts, mnemonics and register sequences. Call displacements and address immediates can change with layout. The measurements locate the earlier delay after producer return with a loaded queue. They leave the relative contributions of scheduling and linked code placement unresolved. [Disassembly comparison](mac-layout.json)

Apple Clang 21 also produced a byte-identical transport executable for the original and inlined encoders. A final fresh macOS ARM64 matrix measured **+3.40% fixed and −0.82% mixed saturated Required throughput**. Corresponding offer-to-ACK p99 changes were **−5.38% and −0.02%**. The final long None check gave **+1.72% paired delivery p99**, four of eight pairs slower, and **−0.58% throughput**. Apple Clang’s identical machine code and the positive and negative file probes support attributing the original observation to variation after send, while the particular source of that variation remains unresolved. [Final macOS ARM64 measurements and executable comparison](mac-inline.json) · [Archived figure · Final macOS ARM64 graph](../HISTORICAL-FIGURES.md#native-width-progress)

The macOS ARM64 strict suite passed 1,349 tests for the refined source. One additional real disk-exhaustion test skipped because it requires a disposable capacity-limited volume. Each hosted x86-64 comparison passed the 316 targeted recovery, storage and reopen tests. The encoded bytes and public API retain their contracts. The programmer primer’s Required issue, acknowledgment and recovery examples continue to apply. [Archive, hashes and replay](ARCHIVE.md)
