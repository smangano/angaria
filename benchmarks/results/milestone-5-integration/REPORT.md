# Milestone 5 integration qualification

Framework **0.5.9** integrates bounded multi-input Sources, configured stale-delivery loss and the public multi-process example. The [completion review](../../../docs/milestones/milestone-5-current-completion.md) describes the supported API, format and recovery guarantees.

## Sources and measurement

| Role | Version and source | Purpose |
| --- | --- | --- |
| Integration build | `0.5.9`, `d5a0325465213be6bb9ecccd94a39fd2da298567` | Frozen build qualified on macOS ARM64 and Linux ARM64. |
| Milestone 5 staging | `0.5.8`, `476b68954c2f9fece9b7adb6f9dc5d87d28fef03` | Same-host control for the full multi-input profile and completion guards. The frozen integration commit changes only `VERSION`. |
| Previous `main` | `0.4.45`, `9b2e1aa0d1019dbb0f282e60151ae3246facb6c3` | Same-host control for the common one-input ordinary-send workloads. Its benchmark runner and validation scripts are identical to those on the integration build. |
| Classic nanomsg | `1.3.0`, `73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a` | Same-host transport control in each cohort. It supplies unrecorded messaging without a processing acknowledgment. |

The expected integration-build result is comparable to staging. The version update changes generated framework metadata, so runtime source identity alone cannot establish equal timing. The `main` comparison covers the cumulative Milestone 5 changes on the shared one-input path. Multi-input scaling and selecting among ready inputs have their own cohorts.

On macOS ARM64, 43 of 44 Angaria runtime objects are byte-identical to staging. The differing object changes the version string and the instruction that supplies its last byte during Session metadata construction. Each comparison adapter object changes only the version string. All 96 nanomsg objects are byte-identical across the three revision builds.

Tests use native Release with `-Wall -Wextra -Werror` and diagnostics enabled. Transport measurements use native Release with diagnostics disabled. Each host runs its own timing workloads serially. Reported ratios use within-host medians and observed ranges, with each attempt and its sample counts retained. Per-input latency uses individual-run quantiles. Transport delivery and successful processing acknowledgment are distinct events.

macOS ARM64 uses an Apple M3 Ultra, native ARM64 AppleClang 21 and ordinary scheduling. The Linux ARM64 host uses a Neoverse N1 CPU with GCC 11.4. Its fixed-total and loss workers use CPUs 2 and 3. The fixed-total rate spans first actor activity through both actors' completion, including the final acknowledgment in Required mode. Fixed-total delivery latency starts at the original message timestamp and includes any send retries and buffering delay.

| Workload per host | Attempts per revision | Measurement |
| --- | ---: | --- |
| Ordinary one input, `main` and candidate | 207 | 64/256/1024-byte saturation, 50k/100k paced rates, zero/65,536 history, one/64 credits, slow and paused consumers and a long stream. Both Angaria acknowledgment modes and nanomsg. |
| Fixed-total one and two inputs, staging and candidate | 36 | 1,048,576 measured deliveries after 8,192 drained warmup deliveries, RoundRobin, six rotations and 64 credits per Queue. Each logical input has a real connection. Two Angaria inputs share a producer log. |
| Source selection under balanced and 4:1 offers, staging and candidate | 216 each | 1/2/4/8 inputs, shared/distinct producer Tasks and logs, four selectors in both acknowledgment modes, nanomsg, three rotations. 4,096 measured messages for input 0, and 4,096 or 1,024 for each other input. 64-byte payloads, eight credits per Queue, 512 warmup messages per input and a fixed random seed. |
| Sparse-offer proxy, staging and candidate | 162 | Same selector profiles and settings, 2/4/8 inputs. Primary input offers 4,096 messages, and each other input offers 17. A shared producer interleaves low-rank offers. A distinct low-volume producer exhausts its finite stream. |
| Configured loss, staging and candidate | 60 | 1/2 inputs, immediate or 50 ms delayed consumer, Required/None with recover-from-log or allowed loss, and nanomsg. The historical nanomsg two-tag case shares one connection. The fixed-total study supplies the real two-connection nanomsg comparison. |
| Completion guards, staging and candidate | 3 | Three alternating pairs with diagnostics on, including zero or 128 prior messages, both acknowledgment modes, 1/2/4/8-input cost checks and Source reopen. The clock observations measure same-process cycles. |

The Source cohorts vary finite offer volume and priority. The sparse case gives 17 observations per low input per attempt, so its nearest-rank p99 equals the maximum. Deterministic tests verify all-ready, empty and rejoining selection behavior. Controlled periodic multi-input readiness and idle Spin CPU remain separate characterization work.

The completed fixed-total cohorts use a shared launcher with gzip level 1 for the untimed lossless archive step. The collector keeps its frozen scripts, payload validation and byte comparison against each original. Linux ARM64's earlier stock-compression attempts remain in the archive alongside the complete cohorts. The timing interval ends before sidecar writing and compression.

## Local correctness

Both staging and the integration build passed **1,144/1,144** strict Release tests on macOS ARM64 and **1,144/1,144** on Linux ARM64. These suites include the runnable primer, independent process recovery, exact loss and replay coverage, and the deterministic allocation, probe and resource-work guards. The full test runs took place before transport timing. The diagnostics-off adapter smoke tests passed **9/9** on the macOS ARM64 candidate and **4/4** for both revisions on Linux ARM64.

## One-input ordinary send against `main`

On Linux ARM64, Required delivery p99 with 64 credits rises from **168.3 to 195.9 µs** (**+16.4%**). Its six-attempt ranges separate, from **165.8–171.4** to **189.0–197.8 µs**. Acknowledgment p99 rises from **169.2 to 196.8 µs**. Median verified completion rate changes from **432,315 to 427,542 messages/s** (−1.1%). Linux ARM64's runs compare serial version cohorts on ext4 with 4 KiB pages.

In Linux ARM64's [sequence-aligned sidecars](neo-ordinary-credit-phase.json), the prior ACK to next delivery gap at the same 48 receipt boundaries rises from a median **7.52 to 47.30 µs**. No `main` gap at these boundaries reaches 20 µs. In 0.5.9, **37/48** do, and **five of six** trials' largest occupied gaps align with a 128 KiB receipt boundary. The sixth has a larger off-boundary pause. The Linux ARM64 samples reproduce the boundary pattern on Linux. The eager-initialization intervention below was measured on macOS ARM64.

In Linux ARM64's ordinary saturation cases at 64/256/1,024 bytes, Required completion rates move from **0.425/0.332/0.190** to **0.417/0.330/0.186 M/s**. Required delivery p99 moves from **26.9/33.2/53.7** to **32.0/40.1/57.2 µs**. The 64- and 256-byte p99 ranges separate. Required also has higher separated p99 ranges at long-64 and both extreme history settings. None saturation throughput medians are **0.644/0.457/0.209 M/s** at 0.5.9, close to **0.647/0.453/0.206 M/s** on `main`. The Linux ARM64 completion-rate decreases have overlapping ranges.

On macOS ARM64, all six Angaria saturation throughput ranges overlap between `main` and the integration build. Across 64, 256 and 1,024 bytes, None throughput changes by **+1.0%, −5.5% and −2.0%**. Required changes by **+4.6%, −0.1% and −1.7%**. The six delivery p99 ranges also overlap.

The initial macOS ARM64 matrix flags three cases for paired confirmation. With 64 credits, Required delivery p99 rises from **64.5 to 93.5 µs** ([59, 72] to [84, 253]). In the 64-byte long stream, None delivery p99 rises from **3 to 5 µs** ([3, 4] to [5, 5]). Long-stream Required throughput drops **7.3%**, alongside a **10.7%** drop in the unchanged nanomsg control. Each of those observed ranges separates. These are changes across serial revision cohorts.

The 72-attempt [paired confirmation](mac-ordinary-confirmation.csv) alternates revision order across six blocks. With 64 credits, Required delivery p99 rises from **67.5 to 152 µs** ([59, 73] to [88, 277]). All six pairs rise, with median paired change **+142.7%**. Acknowledgment p99 also moves from **68 to 152 µs**, while aggregate Required throughput medians remain close at **0.934 and 0.931 M/s**. Nanomsg p99 falls from 22.5 to 19.5 µs with mixed paired directions. This is a repeatable high-credit tail regression against the prior `main` release and requires review before merging. Reported long-stream Required throughput moves **−3.8%** at the paired median, compared with **−0.9%** for nanomsg. The long-stream None p99 increases from **4 to 5 µs**, with ranges touching at 4 µs.

In the paired high-credit Required case, delivery p50 moves **57 to 55 µs** and p95 **64.5 to 64 µs**. Producer-path p99 stays at **3 µs**. Aggregate CPU, producer credit waits and consumer polling counts have overlapping ranges. A full 64-credit window at about 0.93 M/s corresponds to roughly 69 µs.

The [raw sidecar analysis](ordinary-credit-tail.json) identifies where the extra tail appears. Among each run's slowest 1%, median send-return-to-delivery time spans **59–72 µs** on `main` and **88–290 µs** on the candidate. Four candidate runs' longest inter-delivery gaps last **133–230 µs** and begin with a proxy depth of **64–65** successful sends minus earlier deliveries. Each previous acknowledgment returned within **1 µs**. The proxy describes returned sends around the handoff. Distinguishing receiver scheduling pauses from time inside receive and progress publication requires finer-grained traces.

The [sequence-aligned check](ordinary-credit-phase.json) locates those gaps at **128 KiB boundaries** in the 64-byte-per-sequence receipt ledger. Across 48 boundaries, the previous acknowledgment return to next delivery interval is **24–229 µs** on 0.5.9, median **43.5 µs**. `main` measures **1–5 µs** at the same boundaries, median **1 µs**. The largest occupied 0.5.9 gaps away from those boundaries are **7–13 µs**. Step 5.2 changed progress creation to initialize metadata and use the zeros supplied by the new file for the reserved receipt pages. The sequence alignment implicates first touch of that ledger. System-level fault and scheduling timing remain unobserved.

A private diagnostic build (`c75c87f461e8cdd7ec7eb6ff469baca08b9ca2f7`) changes one line to initialize the whole receipt map during progress creation. Against stock 0.5.9 in six fresh pairs, Required `credit-64` p99 moves from **140 µs** ([95, 241]) to **68 µs** ([63, 80]), lower in every pair. The largest occupied boundary gap per trial moves from **132–199 µs** to **2 µs** in every eager-init trial. The largest occupied delivery gaps align with those boundaries in all six stock runs and in zero eager-init runs. Required long-stream p99 stays within **9–10 µs** on both variants. The experiment isolates receipt initialization as a contributor to the high-credit tail in this macOS ARM64 workload. The integration build retains the staging initialization policy. [Archived figure · Receipt-boundary plot](../HISTORICAL-FIGURES.md#milestone-5-integration), [sequence-aligned diagnostic](mac-prefault-boundaries.json)

The separate setup-only comparison measures process launch through setup and preload to exit. High-credit Required setup wall medians are **35.9 and 35.4 ms** with overlapping ranges. The setup worker's recorded major-fault count rises **170 to 250** in every pair. In the longer reservation case it rises **170 to 714**. System CPU there moves from **6.72 to 7.32 ms**, and wall ranges overlap. These observations show extra setup fault work at the tested reservation sizes. Setup cost at larger limits remains open. [Setup observations](mac-prefault-setup.json)

## Fixed-total one- and two-input exchange

On Linux ARM64, all six staging-to-candidate throughput medians change by less than **0.5%**. On 0.5.9, going from one to two inputs takes None from **0.964 to 0.733 M/s**, Required from **0.494 to 0.412 M/s**, and nanomsg from **0.639 to 0.641 M/s**. Delivery p99 goes from **69.3** to **188.3/188.6 µs** for None, **167.9** to **353.1/353.5 µs** for Required, and **23.0** to **20.5/19.9 µs** for nanomsg. None completes more messages per second than nanomsg in both input counts, while nanomsg supplies the lower delivery tails.

macOS ARM64's six throughput medians move by at most **1.5%** between staging and the integration build. All throughput and per-input delivery p99 ranges overlap. The same 0.5.9 workload shows the effect of a second input. None falls from **1.909 to 1.770 M/s**, Required from **1.281 to 1.214 M/s**, and nanomsg from **1.400 to 1.381 M/s**. Their delivery p99 values rise from **25** to **80/79 µs**, from **186** to **316/316 µs**, and from **13** to **18.5/18.5 µs**, respectively. None has higher completed throughput than nanomsg on this macOS ARM64, with higher latency. The earlier [0.5.7 macOS ARM64 study](../milestone-5-matched-inputs/REPORT.md) used a different Apple M4 machine and remains a separate host result.

The one-to-two-input comparison holds aggregate message count constant and doubles total configured credit. The measured scaling combines shared-log traversal, buffering, selection and progress work.

## Source selection and configured loss

The selector matrix compares each Angaria policy, acknowledgment mode and topology with its own staging control. The table gives the median of those throughput changes and the number of cases where the entire candidate range is lower. Each case has three trials.

| Selector workload | macOS ARM64 median change | macOS ARM64 ranges lower | Linux ARM64 median change | Linux ARM64 ranges lower |
| --- | ---: | ---: | ---: | ---: |
| Balanced | −0.19% | 3/64 | −0.07% | 3/64 |
| 4:1 skew | −3.36% | 16/64 | −0.49% | 7/64 |
| Sparse offers | −6.34% | 19/48 | +1.79% | 0/48 |

The 4:1 per-input p99 median changes are **0.0%** on macOS ARM64 and **−0.36%** on Linux ARM64, with overlapping ranges in **219/240** and **196/240** cells. macOS ARM64's largest throughput decline occurs with two shared-log inputs and WeightedRandom None, at **−32.6%** under both 4:1 and sparse offers. Those two serial-cohort ranges separate. Nanomsg median changes are **−0.23%** and **+1.58%** in the corresponding macOS ARM64 workload sets.

Six alternating pairs per skew give substantially smaller WeightedRandom None changes. The paired throughput medians move **+0.29%** at 4:1 and **−0.10%** in the sparse case, with overlapping ranges and similar CPU per publication. RoundRobin None and nanomsg remain within 3% at the paired median in both settings. The larger initial WeightedRandom declines did not repeat when alternating revision order. [Paired observations](mac-weighted-confirmation.json)

The historical Fair-step regression concerned the low-rank tail of **two distinct Strict Required inputs**. In the same shape on macOS ARM64, staging and candidate p99 medians are **480 and 498 µs** ([401, 482] and [460, 709]). Aggregate throughput is **1.064 and 0.963 M/s**, with overlapping ranges. The historical measurement used a Linux VM and the Fair implementation revisions. It remains recorded as [436 to 821 µs in five pairs](../milestone-5-fair-selection/REPORT.md#existing-policy-regression-checks).

The macOS ARM64 distinct two-input Strict Required p99 for the second Queue goes from **70 to 68 µs** with balanced offers and equal priorities. With sparse offers, its observed maximum goes from **790 to 786 µs**. The staging and candidate ranges overlap in both populations.

On Linux ARM64, the same 4:1 distinct two-input Strict Required low-rank p99 moves from **1,222 to 1,205 µs**, a **1.4%** decrease. Strict None moves from **671 to 664 µs**. In the shared-log counterpart, Required moves from **155 to 163 µs** and None from **69.0 to 69.7 µs**, with overlapping ranges. Three trials per profile contribute 1,024 measured messages per low-rank input per trial.

The delayed-consumer macOS ARM64 loss cases deliver **64/128** messages and account for **4,032/8,064** skipped messages for one/two inputs with configured loss. Those counts agree across both versions and acknowledgment modes. The initial serial cohorts show lower active delivery throughput for delayed recover-from-log Required, down **19.4%** with one input and **34.4%** with two. Delayed configured-loss Required with two inputs falls **28.4%** with just 128 deliveries per attempt.

Linux ARM64 reproduces the same delayed delivery and gap counts in every staged and candidate rotation. Recover-from-log and nanomsg deliver the full **4,096/8,192** measured messages for one/two inputs. Configured-loss deliveries account for only the completed messages. The gaps separately report the rest of the accepted population.

Four alternating confirmation pairs retain the exact delivery and gap counts. The median two-input active-rate changes are **+2.9%** for recover-from-log Required and **+0.1%** for configured-loss Required. One-input recover-from-log Required remains adverse and variable. Three pairs fall, with a median change of **−35.5%** and a range of **−62.3% to +149.6%**. These trials time an active interval of about **3.6–9.6 ms** after the 50 ms delay. Consumer CPU time tracks active duration. The same pairs' delay-inclusive completed rate moves **−0.6%** at the median with changes of **−4.8% to +4.3%**. The cause of the active-drain variation remains unresolved.

## Completion cost guards

In the macOS ARM64 paired diagnostics, None with 128 prior messages goes from **697 to 668 ns per cycle** (−4.2% with overlapping ranges). The earlier [step-5.7 observation](../milestone-5-completion/REPORT.md) compared different revisions on an Apple M4 host. The integration observation measures same-process cycles on the M3 Ultra. Required cycle medians with zero and 128 prior messages move **−3.4%** and **−1.2%**, respectively.

On Linux ARM64, the None cycle with 128 prior messages goes from **1,793 to 1,784 ns**. Required moves from **2,894 to 2,875 ns** with zero history and **2,908 to 2,846 ns** with 128 prior messages. The median of 128 multi-input cell changes is **+0.15%**. The deterministic hot-resource, direct PID-call, recovery and loss-anchor guards pass. [macOS ARM64 guard summary](mac-guards.json), [Linux ARM64 guard summary](neo-guards.json)

## Evidence and restoration

The complete cohorts contain **3,588 headline transport trials** across the two hosts and **264 targeted macOS ARM64 trials** covering ordinary-send latency, delayed loss, receipt initialization and WeightedRandom. The 12 same-process guard runs and 48 setup observations are separate. The permanent archive retains the initial Linux ARM64 stock-compression run, including the interrupted attempt, alongside the independently reconstructed complete cohorts.

The [comparison table](comparison.csv) gives per-case medians, ranges and sample counts. [Source and build provenance](provenance.json) identifies the exact collector inputs and binaries. Figures cover [Archived figure · ordinary send](../HISTORICAL-FIGURES.md#milestone-5-integration), [Archived figure · fixed-total scaling](../HISTORICAL-FIGURES.md#milestone-5-integration), [Archived figure · the two-input Strict tail](../HISTORICAL-FIGURES.md#milestone-5-integration), and [Archived figure · configured loss](../HISTORICAL-FIGURES.md#milestone-5-integration). Use the [archive catalog and restoration guide](ARCHIVE.md) to reconstruct the underlying trials.
