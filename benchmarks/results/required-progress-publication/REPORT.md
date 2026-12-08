# Required progress publication on Mac Studio and Neo

**Retain the native-width progress encoder for integration review.** On Neo Linux ARM64 the candidate increased saturated, verified throughput by **9.5% for 64-byte messages and 8.4% for mixed sizes**. The time from the actual offer through processing acknowledgment fell **6.8% and 6.6% at p99**. Both improvements occurred in all six pairs for each workload. Mac Studio showed a smaller reduction in the cost of the two operations. Its longer acknowledgment-free test showed a **28 to 30 µs delivery p99 increase**, a tradeoff to carry into qualification. The experiment branch contains the tested patch and evidence. [Candidate patch](native-width-progress.patch) · [Archive and replay](ARCHIVE.md)

## Where the consumer spends cycles

In Required mode, issuing a delivery records its identity and pins the selected input for the consumer. Acknowledging the delivery records processing of that token and resolves the pin. Each operation encodes and publishes a 512-byte recovery image. On Neo, symbolizing the archived Linux hardware cycle samples down to inlined instructions gave the following estimates inside the progress store. The public receive and acknowledgment calls also do work outside that store.

| Baseline consumer, estimated user cycles per verified message | Issue | Acknowledge | Of which, encoding across both calls |
|---|---:|---:|---:|
| Fixed 64 B | 700 | 645 | 532 (40%) |
| Mixed 64–1,024 B | 735 | 679 | 536 (38%) |

The profile sampled one user event per 50,000 cycles, with separate producer and consumer processes pinned to Neo cores 2 and 3. Each of these two consumer cohorts completed 65,536 measured deliveries. The sampled build had debug information and frame pointers. Its progress and native-atomic source files match the timing baseline. For fixed messages, 917 samples landed in issue and 846 in acknowledge. For mixed messages, the counts were 963 and 890. These estimates measure user CPU attributed by stack, while the ordinary timings below measure elapsed time. [Original profile archive](../benchmark-overhead/ARCHIVE.md) · [Per-phase sample counts and instructions](phase-summary.json)

![Baseline Neo issue and acknowledgment cost split into encoding, row installation, other publication and other operation work](phase-cost.png)

The hottest encoding instructions in the Neo GCC 11.4 build shift individual bytes and insert them into SIMD lanes. The candidate uses fixed-size `memcpy` for 16- and 64-bit fields written to the private image on little-endian hosts. It retains the existing byte encoder for other byte orders. The selector and applied-generation publications, full 64-byte live receipt comparison, and recovery format use their existing paths. The candidate changes only the private progress encoder. The primer’s public calls, lifetime rules and examples continue to apply. [Patch](native-width-progress.patch)

In the ordinary Neo Release executables, the full publication function went from **921 to 438 static ARM64 instructions**. Its 238 byte-lane insertions and 217 unsigned vector shifts both fell to zero. Both builds retain a separate call to install the working rows. The static counts include alternate paths and exception handling. The timed results below measure how much this change saved in practice. [Release executable disassembly analysis](codegen-neo.json)

## Direct operation costs

Each host ran four alternating build pairs. Each fresh store handled 512 warmups and 32,768 measured issue/acknowledgment pairs on one input. The private fixture checks the token and both operation outcomes. Offline verification reconstructs every 64-byte receipt and both final recovery images. The timing window surrounds the store call and includes clock-read overhead. Payload transport, public endpoint selection and benchmark validation sit outside this window. Values below are medians of per-run means. Percentages throughout the report are medians of within-round percentage changes, which can differ from the ratio of the two displayed medians. [Fixture](ops.cpp) · [Per-round operation costs and clock controls](operation-costs.json)

| Host | Operation | Stock mean (ns/call) | Candidate mean (ns/call) | Paired change | Pairs faster |
|---|---|---:|---:|---:|---:|
| Neo | Issue | 367.0 | 261.4 | −28.4% | 4/4 |
| Neo | Acknowledge | 304.2 | 201.0 | −33.7% | 4/4 |
| Mac Studio | Issue | 88.3 | 81.0 | −9.4% | 3/4 |
| Mac Studio | Acknowledge | 66.4 | 60.0 | −9.6% | 4/4 |

On Neo, direct issue p99 moved from 1,680 to 1,600 ns and acknowledgment p99 from 500 to 220 ns. On Mac, both p99s stayed at 83.3 ns. The Mac clock advances in 41.7 ns ticks, which makes p50 and p99 coarse at these call durations. Its mean clock-only interval was about 5 ns. Neo’s baseline clock-only means were about 50 ns before and 34 ns after the loop. [Clock calibration and raw replay](operation-costs.json)

![Direct issue and acknowledgment means, p50 and p99 on Mac Studio and Neo, with run-level spread](operation-costs.png)

## End-to-end throughput and latency

Ordinary Release builds used identical compiler flags, `-O3 -DNDEBUG`, with diagnostics disabled. Each host ran six alternating pairs per condition. The two processes used 64 Queue credits, 512 warmups, and 65,536 measured messages per attempt. Mixed payloads cycled through 64, 129, 511 and 1,024 bytes. Both arms used the same precomputed payload worker and verified every delivery, including processing acknowledgment in Required mode. The worker counted verified completions until both processes finished. Neo used pinned Neoverse N1 cores. The M3 Ultra Mac Studio used Apple Clang 21 and was unpinned. Immediately before headline timing the Mac was 79% aggregate idle with media analysis and Codex processes active. [Per-host results and individual pairs](transport-results.json)

| Required at saturation | Stock completed (kmsg/s) | Candidate completed (kmsg/s) | Stock actual-offer-to-ACK p99 (µs) | Candidate actual-offer-to-ACK p99 (µs) | Paired throughput change | Paired ACK p99 change |
|---|---:|---:|---:|---:|---:|---:|
| Neo, fixed 64 B | 491.8 | 537.9 | 177.26 | 165.72 | +9.51% | −6.81% |
| Neo, mixed | 483.6 | 527.7 | 176.46 | 163.90 | +8.44% | −6.55% |
| Mac Studio, fixed 64 B | 1,267.0 | 1,292.1 | 85.5 | 83.5 | +2.24% | +0.04% |
| Mac Studio, mixed | 1,021.6 | 1,021.0 | 165.5 | 159.5 | +0.47% | −2.42% |

Neo’s saturated consumer CPU per completion fell **8.7% fixed and 7.8% mixed**. Its stock-versus-stock fixed control moved +0.16% in throughput and +0.01% in ACK p99. Mac’s equivalent control moved −3.11% in throughput and +4.20% in ACK p99. The smaller Mac end-to-end changes lie within that session’s run-to-run variation. [Control results](transport-results.json)

At the same offered rates on Neo, actual-offer-to-ACK p99 fell from **25.04 to 21.92 µs** at 249.4k fixed offers/s and **19.36 to 18.16 µs** at 191.5k mixed offers/s. Including producer lateness by starting the clock at the *scheduled* offer gave smaller paired reductions of **1.93%** and **0.60%**. The slower offered rates limited completed throughput in both arms. Mac’s paced results were more variable. For mixed traffic at 470.1k offers/s, the paired change in scheduled-offer-to-ACK p99 was **+12.16%**, with three pairs increasing and three decreasing. [All paced measurements](transport-results.json)

![Completed message throughput and actual and scheduled offer-to-acknowledgment p99 under saturation and pacing](transport.png)

## Acknowledgment-free control and decision

On Neo the fixed, saturated None control showed a paired throughput change of **−0.01%**. On Mac, the initial six-pair control gave **−3.87%**, with five pairs slower. To check that observation, a separate Mac trial used 131,072 measured fixed messages per run, eight stock/candidate pairs, and eight stock/stock pairs. The order balanced which comparison and build ran first. Mac aggregate idle was 80% on the second snapshot before this cohort. [Follow-up design and replay](none_control.py)

| Mac Studio, longer fixed None control | Paired throughput change | Paired throughput range | Delivery p99, first → second arm (µs) | Paired p99 change |
|---|---:|---:|---:|---:|
| Stock → candidate | −1.25% | −14.49% to +7.16% | 28.0 → 30.0 | +7.02% |
| Stock → same stock binary | −2.87% | −9.67% to +4.91% | 28.5 → 29.0 | +1.72% |

The longer Mac comparison puts the throughput difference inside the observed stock/stock variation. The delivery p99 increase occurred in six of eight candidate pairs, with one tie, and deserves a separate Mac qualification check. The saturated Neo improvement is large and consistent enough to justify retaining the patch. Its demonstrated scope is Linux ARM64 with GCC 11.4. Linux x86-64 qualification and the Mac None p99 comparison should accompany an integration PR. [All follow-up pairs](none-control.json)

The candidate passed **316 targeted tests on each host**, including independent golden bytes, receipt validation, interrupted progress recovery, storage admission, and reopen. Replay of the checksum-verified NAS copy reconstructed 13,631,488 measured transport deliveries, 524,288 direct issue/acknowledgment pairs, and all three figures. Both hosts are little-endian. The study preserves the source delta on an experiment branch at framework version 0.10.6. [Test selection](validation.sh) · [Original evidence and reproduction](ARCHIVE.md)
