# Milestone 4 final public-runtime qualification

Step **4.40**, framework **0.4.42**, qualifies the current public runtime before milestone integration. On the measured Linux host, all six same-round Angaria throughput comparisons improved at every payload. The complete current workloads finish correctly, including ordinary successful sends without an unconditional acceptance lookup. This supports closing the original performance hold, with the latency, CPU, finite-storage and macOS ARM64 limits below. Integration into `main` remains a separate reviewed PR.

This step changes benchmark coverage and verification, not the transport implementation. The measurements qualify the already-merged ownership optimization; an ordinary-send versus status-lookup difference is a workload difference, not a new code speedup.

## Frozen sources, hosts and completeness

- **Candidate:** [`ba8d97d48af8333139a94b8874efa99447913b6f`](https://github.com/smangano/angaria/commit/ba8d97d48af8333139a94b8874efa99447913b6f), framework 0.4.42. Subsequent report-only commits retain these exact measured implementation and collector inputs.
- **BASE:** [`ee200f06d2f757bfeb6cd7cddbe1b03eb328714b`](https://github.com/smangano/angaria/commit/ee200f06d2f757bfeb6cd7cddbe1b03eb328714b), public admission 0.4.39, before the ownership optimization. The historical workload is identical for matched controls.
- **Primary Linux host:** GitHub-hosted x86_64, AMD EPYC 9V45, Microsoft virtualization, four vCPUs, GCC 13.3.0. Both revisions build before timing in the same job with matching strict Release settings, diagnostics/Cachegrind off and the same nanomsg pin. These absolute rates are not comparable to previous jobs on other processors.
- **macOS ARM64 regression host:** local Apple M4, native ARM64 candidate, BASE and nanomsg binaries, AppleClang 21. The collector's Python runs under Rosetta; that does not change the independently recorded native benchmark architecture. This is a different host, not a Linux/Mac architectural experiment.
- **Dependency:** classic libnanomsg 1.3.0, commit `73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a`; source archive SHA-256 `acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f`.

| Retained population | Linux x86_64 | Local M4 | Native ARM64 correctness jobs |
| --- | ---: | ---: | ---: |
| Matched BASE/HEAD, historical status workload, three payloads | 108 | 108 | — |
| Current full historical status workload | 207 | 207 | Linux 12; macOS 12 |
| Current full ordinary-send workload | 207 | 207 | Linux 12; macOS 12 |
| Separately planned, unchanged-source macOS ARM64 paired confirmation | — | 108 | — |
| Total | **522** | **630** | **48** |

**All 1,200 attempts completed; none failed, timed out or were discarded.** Every accepted message was delivered, selected processing-ACK counts match, and none remained pending. Collectors independently reconstruct per-message identity, payload, timing and completion from binary samples/control records before plotting. A separate [integrity audit](focused/angaria-closeout-integrity-audit.json) verifies all 1,200 raw archive hashes, source pins and population counts. All 292 ordinary Angaria attempts have zero measured/total status lookups and uncertain outcomes in both roles, checked against raw metadata. Uncertain-outcome correctness is covered by focused tests; successful timing runs do not stress that rare path.

The [study methodology](../../../docs/milestone-4-final-qualification.md) defines the frozen plan, completion boundaries and collectors. The full matrices have six attempts per main cell; the long cell has three. Core attempts measure 16,384 messages after 4,096 live warmup messages; long attempts measure 131,072 after 8,192. Controls use six adjacent BASE/HEAD pairs, alternating revision order and rotating profiles. Quantiles are per run, never pooled. Headline changes are medians of same-round HEAD/BASE ratios; separate revision medians are different statistics.

Both Angaria modes record every accepted message for replay; acknowledged mode additionally certifies consumer processing. Nanomsg IPC PUSH/PULL supplies neither guarantee. Angaria credit and socket buffering also differ. These distinctions apply to every comparison below.

## Linux: matched implementation comparison

These controls keep the historical ID/send/status/receive workload at both revisions. They measure the complete version difference on one host, not an isolated PID-call instruction cost.

| Payload | Unacknowledged throughput change | Acknowledged throughput change | Nanomsg control change |
| --- | ---: | ---: | ---: |
| 64 B | **+67.9%** | **+126.8%** | +2.6% |
| 256 B | **+52.0%** | **+94.8%** | −0.6% |
| 1,024 B | **+25.8%** | **+52.9%** | −1.0% |

All six Angaria pairs improve in every payload/mode cell, and BASE/HEAD throughput ranges are disjoint. Delivery-p99 paired ratios for unacknowledged/acknowledged are 0.829/0.515 at 64 B, 0.675/0.595 at 256 B and 0.826/0.723 at 1 KiB. Retained controls are not subtracted as a supposed perfect correction for host noise.

![Linux same-host 64-byte BASE/HEAD latency and throughput](linux-x86_64/paired/latency-throughput-saturation-64.png)

The [256-byte](linux-x86_64/paired/latency-throughput-saturation-256.png) and [1-KiB](linux-x86_64/paired/latency-throughput-saturation-1024.png) figures show the same separate-run ranges. Machine-readable [summary](linux-x86_64/paired/summary.json), [comparison](linux-x86_64/paired/comparison.csv) and [manifest](linux-x86_64/paired/manifest.json) retain exact values and provenance.

## Linux: current ordinary sends against nanomsg

The table contains medians of per-run observations at credit **K=8**, with **H=8,192** retained prior messages. K is the connection's logical outstanding-message limit; H is history preloaded before live warmup; the measured stream starts after H plus warmup messages. Both latency metrics start at the producer's logical send. Delivery ends at consumer receipt; acknowledgment latency ends when the consumer's `acknowledge()` returns. This is not an isolated ACK-call duration or a producer receipt notification.

| Payload | Mode | Completed messages/s | Delivery p50, µs | Delivery p99, µs | ACK-return p99, µs |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B | Recorded, unacknowledged | **1,463,266** | 4.704 | 8.402 | — |
| 64 B | Recorded, acknowledged | **942,657** | 8.197 | 15.744 | 16.165 |
| 64 B | Nanomsg | 576,262 | 4.744 | 17.492 | — |
| 256 B | Recorded, unacknowledged | **1,004,195** | 7.151 | 13.150 | — |
| 256 B | Recorded, acknowledged | **728,474** | 10.678 | 20.170 | 21.071 |
| 256 B | Nanomsg | 498,496 | 5.569 | 19.109 | — |
| 1,024 B | Recorded, unacknowledged | **489,824** | 15.742 | 25.088 | — |
| 1,024 B | Recorded, acknowledged | **414,183** | 19.663 | 28.206 | 29.794 |
| 1,024 B | Nanomsg | 342,672 | 9.675 | 20.890 | — |

![Linux ordinary-send latency and completed throughput](linux-x86_64/send-full/latency-throughput.png)

Angaria throughput exceeds nanomsg at these three payloads on this host. **Latency does not improve uniformly:** both modes have worse 1-KiB p50/p99, acknowledged 256-byte p99 is worse, and acknowledged 64-byte p50 is worse. The plots preserve every attempt and range rather than showing only favorable medians.

The separate historical-status full matrix has 64-byte unacknowledged throughput 1,174,137/s, delivery p50 1.329 µs and p99 4.235 µs. Ordinary-send throughput is 24.6% higher, but delivery p50/p99 rise to 4.704/8.402 µs. This is consistent with a faster producer filling the bounded pipeline; occupancy was not measured, so it does not prove that attribution. The two matrices ran sequentially, not as paired workload trials. Acknowledged throughput changes little, 940,008→942,657/s. Neither difference is another transport optimization.

## Linux: limits visible beyond the core case

| Credit K, ordinary 64 B | Unacknowledged messages/s | Delivery p99, µs | Acknowledged messages/s | Delivery p99, µs |
| --- | ---: | ---: | ---: | ---: |
| 1 | 681,695 | 3.975 | 609,954 | 4.787 |
| 8 | 1,463,266 | 8.402 | 942,657 | 15.744 |
| 64 | 1,573,645 | 49.682 | 966,285 | 79.532 |

K=8→64 buys about 7.5%/2.5% more throughput but roughly 5.9×/5.1× delivery p99. Greater credit is a configuration tradeoff, not an unconditional improvement. Nanomsg's 131,072-byte socket buffer is not an identical logical-credit policy.

- **Offered load:** both modes track 50k/s and 100k/s. Scheduled-delivery p99 medians, which include lateness against the intended schedule, are unacknowledged/acknowledged/nanomsg = 3.090/3.998/28.151 µs at 50k and 7.404/6.734/24.441 µs at 100k. One unacknowledged 100k run retains a 378.989-µs delivery maximum; its scheduled-p99 range across runs is 6.697–21.997 µs. Catch-up throughput alone cannot show scheduling debt.
- **Long stream:** ordinary 64-byte median rates are 1.466M/0.946M/0.575M messages/s for unacknowledged/acknowledged/nanomsg. Per-run delivery-p99.9 medians are 27.186/28.109/29.904 µs. Worst observed maxima are 86.476/170.693/350.283 µs. Nanomsg ordinary p99.9 spans 28.805–202.891 µs; the separate historical-status matrix retains its 2.133-ms p99.9/2.425-ms maximum outlier. No population replaces the other.
- **Slow consumer:** the benchmark deliberately adds 50 µs of busy application work. Rates converge near 19.5k/s. Inclusive CPU is about 101/102/53 µs per publication for unacknowledged/acknowledged/nanomsg; about 51 µs is the consumer's application work in each case. Angaria's producer also spins near 51 µs waiting for bounded credit, while nanomsg's producer uses about 2 µs. This is a waiting/buffering tradeoff, not 100 µs of library-only cost. Milestone 7 owns waiting-policy work.
- **Paused consumer:** the injected 20-ms pause remains visible in every adapter's ~20.1-ms worst maximum. Angaria's low p99 in that cell reflects how many messages its credit policy exposes to the pause; it does not eliminate that pause or establish stall-free execution.
- **Retained history:** ordinary unacknowledged H=0/8,192/65,536 medians are 1.454/1.463/1.461M/s; acknowledged medians are 0.923/0.943/0.937M/s. Ranges overlap, with no observed hot-path collapse within these bounds. Setup/replacement scanning is outside that steady-state window.
- **CPU and faults:** paced tests spin through idle schedule intervals, approaching two busy cores. Their 40/20 µs per publication at 50k/100k are not isolated API costs. Fault counts do not identify fault duration, writeback or cache causes. Host preemption and finite storage remain relevant to tails.

See [offered load](linux-x86_64/send-full/offered-load.png), [credit/consumer pressure](linux-x86_64/send-full/backpressure.png), [long stream](linux-x86_64/send-full/long-stream.png), [history](linux-x86_64/send-full/history-sensitivity.png) and [CPU/faults](linux-x86_64/send-full/cpu-faults.png). The [historical-status figures](linux-x86_64/status-full/figures.json) and both matrices' manifests, reports and tables remain separate.

## macOS ARM64 regression coverage and unchanged-source confirmation

Main-cohort matched throughput changes are −1.85%/−3.03% at 64 B, −2.68%/+4.56% at 256 B and −0.42%/−3.74% at 1 KiB for unacknowledged/acknowledged. Ranges overlap. These are mixed modest changes, not a macOS ARM64 optimization claim. The retained 64-byte BASE outlier means a ratio of revision medians would misleadingly report +5.36% unacknowledged instead of the primary paired −1.85%.

The initial 256-byte unacknowledged p99 worsens in five of six pairs: BASE `[6,15,6,5,6,4]` µs versus HEAD `[7,7,20,6,73,26]`; revision medians are **6→13.5 µs**, paired change **+126.7%**. The later full candidate status matrix has p99 5–6 µs. All these runs remain retained.

After identifying this adverse result, we recorded a [supplemental plan](macos-m4-confirmation/confirmation-plan.json) before running 108 additional paired attempts with **unchanged source and binaries**. It does not reproduce that specific tail increase: BASE `[25,4,6,24,5,5]` versus HEAD `[4,4,5,20,7,5]` µs; revision medians **5.5→5 µs**, paired change **−8.33%**, three lower/one higher/two equal. Its 256-byte throughput paired change is −1.97%; the nanomsg control shifts +10.24%. This supports temporal variability as a hypothesis, not a proven cause, a code fix, or proof that all macOS ARM64 tails are unchanged. Neither cohort is pooled or replaced.

| Ordinary-send payload | Unacknowledged / acknowledged / nanomsg, k messages/s | Delivery p99, µs |
| --- | ---: | ---: |
| 64 B | 1,197.4 / 824.4 / 724.9 | 5 / 10 / 16 |
| 256 B | 735.5 / 603.0 / 610.6 | 24.5 / 17.5 / 16 |
| 1,024 B | 320.8 / 294.1 / 382.2 | 32 / 38 / 496.5 |

macOS ARM64 1-KiB nanomsg throughput remains higher, while Angaria delivery p99 is lower. Far tails are mixed: long-stream ordinary p99.9 medians are 116/139/79 µs, with an acknowledged 5.578-ms maximum outlier retained. Paced runs retain ~10-ms interruptions and schedule-relative latency worse than nanomsg despite lower receipt-relative p99. A slow-consumer unacknowledged attempt falls to 14.7k/s with a 33-ms maximum. None is discarded or assigned a definite kernel/cache cause from counters alone.

The Linux-primary acceptance policy allows these documented macOS ARM64 tradeoffs; it does not promise uniformly unchanged macOS ARM64 distributions. Review [main paired figures](macos-m4/paired/figures.json), [ordinary full figures](macos-m4/send-full/figures.json), [historical full figures](macos-m4/status-full/figures.json) and [separate confirmation figures](macos-m4-confirmation/paired/figures.json).

## Correctness, source scope and remaining work

The candidate passes **753 local strict Release CTest entries**, including both real public IPC smoke workloads. The focused ordinary-send check calibrates lookup callbacks for historical acceptance, known ordinary acceptance, uncertainty, absence/error and known backpressure. The IPC smokes exercise actual send/retry behavior. Python validators exercise counter/raw-timestamp consistency and completion boundaries. Historical 36-attempt evidence still strictly verifies after restoring its raw archive.

Normal candidate CI passes [Linux x86_64](https://github.com/smangano/angaria/actions/runs/46174031668) and [Linux ARM64/macOS ARM64](https://github.com/smangano/angaria/actions/runs/46174031657). The [full qualification workflow](https://github.com/smangano/angaria/actions/runs/46174049530) passes all three jobs, including Linux hot-PID positive control/zero-hot-call guards and both native correctness matrices. Evidence/report-only commits receive normal CI again; the frozen performance results keep their measured source ID. macOS x86_64 remains request-only.

No runtime fix was needed in this qualification step. Recovery, replay, optional acknowledgments, ownership and independent-connection behavior remain covered by the existing suites. The eighteen public-API primer lessons remain applicable and tested. Qualified results do not promise unlimited log capacity, a hard latency ceiling, multi-input/fan-out scaling or exact consumer-execution replay.

Remaining feature work has explicit owners: input selection/shared-stream scans and configured allowed loss in milestone 5; fan-out in milestone 6; spinning/wakeup/backpressure CPU in milestone 7; log rotation/retention/reclamation in milestone 8. Larger-payload latency remains measured follow-up work rather than an assumed win. The separate milestone-4 integration PR still needs review, its own version and final-head CI.

## Durable raw archive and reproduction

The maintainer archive is **`2026-11-28-ba8d97d48af8`**. Its [catalog](archive-catalog.json) records every omitted file's original/archive-relative path, size and SHA-256, plus the archive index/checksum hashes. All files are copied and independently reread on the archive before this compact report is published. Raw archives, full process/test logs and the measured source-tree snapshot stay outside Git; compact plots, per-attempt reports, manifests, provenance and checksum references remain here. The source snapshot is a Git archive of the tree, not a Git history bundle. There is no Git history rewrite.

Follow the [restoration guide](../README.md#restore-archived-evidence), selecting this study's catalog and matching archive root. To restore only the Linux ordinary cohort, use collection prefix `milestone-4-final-qualification/linux-x86_64/send-full` and optional catalog argument `benchmarks/results/milestone-4-final-qualification/archive-catalog.json`. The guide restores only omitted payloads and refuses mismatching existing files.

After restoration, reconstruct before rendering:

```sh
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-4-final-qualification/linux-x86_64/paired
python3 -B benchmarks/ownership_performance.py render benchmarks/results/milestone-4-final-qualification/linux-x86_64/paired
python3 -B benchmarks/end_to_end_report.py benchmarks/results/milestone-4-final-qualification/linux-x86_64/status-full --validate-only
python3 -B benchmarks/run_end_to_end.py render benchmarks/results/milestone-4-final-qualification/linux-x86_64/status-full
python3 -B benchmarks/end_to_end_report.py benchmarks/results/milestone-4-final-qualification/linux-x86_64/send-full --validate-only
python3 -B benchmarks/run_end_to_end.py render benchmarks/results/milestone-4-final-qualification/linux-x86_64/send-full
```

Use the corresponding macOS ARM64 paths for its separately retained populations. Original raw evidence is required; summary-only verification is not substituted. Exact commands, source/compiler/dependency hashes, plans and workload capacities remain in each manifest and provenance directory.
