# Milestone 8 final native qualification

Framework **0.8.6** qualifies the supported storage and transport profiles on macOS ARM64 and Linux ARM64. The measured candidate is `9b4f790`. The ordinary direct IPC control is framework **0.6.8**, commit `055c4ea7602281168ba25919fc3afa70729aff90`. Both releases were built fresh on both hosts. Step 8.6 changes the framework version, benchmark and walkthrough. [Support and failure matrix](../../../docs/milestones/milestone-8-native-qualification.md) · [Lesson 31](../../../docs/primer.md#31-choose-a-queue-for-orders-and-telemetry)

## Workloads

**Ordinary direct IPC.** Two processes exchange 64-byte frames through a direct Queue with 64 credits or through classic nanomsg 1.3.0 IPC. Each attempt uses a fresh Session, 8,192 preload messages, 4,096 warmup messages, and 16,384 measured completions. Six matched rounds rotate Angaria None, Angaria Required, and nanomsg and alternate the adjacent revision order. Angaria uses the default fixed recorded profile. Its accepted history is available for replay. Required also verifies the consumer acknowledgment. nanomsg measures delivery through its socket buffer. It has no Angaria recorded history or processing acknowledgment. Delivery p99 measures logical offer through successful receive return. Every payload is then verified.

**Composed orders and telemetry.** Two independent processes handle recorded orders in the same Session as the ephemeral telemetry Queue. Orders use 64-byte frames, 64 credits, disk-limited recording, and 32 KiB extents. Each attempt sends four cycles of 4,096 orders at 25,000 scheduled offers/s. At each boundary the order Source closes, the producer reclaims through returned credit, and the Source reopens and verifies the retained suffix. Both conditions do the same maintenance. The pressure condition starts a separate telemetry producer and keeps its 64 slots full with 1,024-byte frames. It kills that producer in cycle two, leaves it absent for at least 10 ms, then replaces it and verifies one stale-Source reset and a fresh sequence of one. Every attempt must complete all orders. The six pairs alternate the order of conditions.

Composed wall throughput includes between-cycle maintenance, writing the raw samples, and the final Source catch-up. Delivery p99 measures actual offer through successful receive return. The summary separately records the scheduled-offer p99 so delayed producer scheduling remains visible. The median maximum maintenance time is the median of each attempt's largest pause. Filesystem-block and logical allocation measurements describe the order producer's files. Peak resident memory is per process and includes runtime and library pages.

The expected result is comparable fixed-profile direct performance across the two releases and continued order completion under telemetry pressure. The direct comparison spans Milestones 7 and 8. The composed comparison changes telemetry work while keeping the recording and maintenance schedule fixed.

## Composed results

Each attempt verified **16,384 orders** through four retention cycles. Each pressure attempt detected one stale-Source reset, received sequence one from the replacement, and retired 63 unread telemetry frames. Linux ARM64 delivered 252 orders during each producer outage. macOS ARM64 delivered 260–376. Across the two telemetry generations, the sampled full-Queue counts were 60,160–60,928 on Linux ARM64 and 23,296–23,552 on macOS ARM64. No order send hit full credit in either condition.

| Host | Telemetry | Completed wall throughput (k messages/s) | Offer-to-delivery p99 (µs) | Scheduled-offer-to-delivery p99 (µs) | Largest reclaim (ms) | Largest Source reopen (ms) |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | Idle | 24.31 | 84.18 | 86.48 | 0.981 | 0.353 |
| Linux ARM64 | Flood and replacement | 24.32 | 84.06 | 87.39 | 0.977 | 0.340 |
| macOS ARM64 | Idle | 24.41 | 193.0 | 210.0 | 1.561 | 0.403 |
| macOS ARM64 | Flood and replacement | 24.41 | 199.0 | 218.5 | 1.550 | 0.366 |

Throughput and latency are medians of six attempts per condition. Median paired wall-throughput change under pressure was +0.02% on Linux ARM64 and −0.03% on macOS ARM64. The median of per-attempt largest maintenance pauses, including the close and retained replay, was 4.60 ms under pressure on Linux ARM64 and 4.22 ms on macOS ARM64. Median telemetry replacement time was 15.30 ms on Linux ARM64 and 17.92 ms on macOS ARM64, including the deliberate outage.

[Archived figure · Recorded order throughput, p99, and maintenance under telemetry pressure](../HISTORICAL-FIGURES.md#milestone-8-final-qualification)

## Ordinary direct IPC results

| Host | Profile | 0.6.8 completed throughput (k messages/s) | 0.8.6 completed throughput (k messages/s) | 0.6.8 delivery p99 (µs) | 0.8.6 delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Angaria None | 661.1 | 711.2 | 10.04 | 95.20 |
| Linux ARM64 | Angaria Required | 419.8 | 387.9 | 201.34 | 215.70 |
| Linux ARM64 | nanomsg | 528.6 | 503.1 | 120.16 | 134.76 |
| macOS ARM64 | Angaria None | 1,386.9 | 1,330.2 | 29.0 | 33.5 |
| macOS ARM64 | Angaria Required | 1,068.1 | 1,012.3 | 92.0 | 95.5 |
| macOS ARM64 | nanomsg | 847.3 | 931.7 | 23.0 | 26.0 |

The two nanomsg columns show the unchanged comparison transport measured in the adjacent revision lanes. macOS ARM64's paired Angaria throughput medians fell 6.7% for None and 4.9% for Required. Both ranges cross zero. The unchanged macOS ARM64 nanomsg runs gained 10.0% in the matched pairs, and their p99 varied widely. macOS ARM64 used the normal scheduler. The pre-timing interval samples were 85.6–86.2% idle before ordinary IPC and 84.3–85.5% before composition, with four Codex helper processes each consuming about a core. No thermal warning was recorded. Linux ARM64 ran with an inherited CPU mask of 2–5 and reported 100% aggregate idle immediately before both cohorts.

[Archived figure · Matched direct IPC throughput and delivery p99](../HISTORICAL-FIGURES.md#milestone-8-final-qualification)

### Linux ARM64 direct IPC regressions

At saturation, Angaria None gained **7.1%** median paired throughput while delivery p99 rose sharply. Five of six pairs had a higher p99. Reconstructing the original timing samples puts the increase after the producer's successful send return. Median send-return-to-delivery p99 went from 8.34 to 93.94 µs, while offer-to-send-return p99 changed from 3.04 to 3.22 µs. At delivery, the median p99 of the count of later sends that had already returned rose from 6 to 62. This is a lower bound on queued work, since some successful commits may still be inside the send call. Required throughput fell **7.6%** in the median pair, with every pair down 7.2–8.3%. Required delivery p99 rose 6.8% and acknowledgment p99 rose 6.8% in the median pair.

The follow-up again uses 64-byte frames and 64 credits on Linux ARM64. It compares 0.6.8 against 0.8.6 and compares 0.7.8 at `96e0f2b04bb33e46191e44efaa2cf1a8b998d7a7` against 0.8.6. Each comparison repeats the saturated case and adds an offer every 2 µs with identical preload, warmup, measured counts, and placement. Both reference/candidate comparisons rotate the same three transports. The fixed-rate comparison is below the measured Angaria None ceiling. The Required capacity is below that offered rate, so it remains capacity-limited in that lane.

| Reference | Offered schedule | Reference None delivery p99 (µs) | 0.8.6 None delivery p99 (µs) | Paired Required completed throughput change |
| --- | --- | ---: | ---: | ---: |
| 0.6.8 | Saturation repeat | 12.46 | 64.94 | −6.8% |
| 0.7.8 | Saturation | 36.68 | 94.16 | −3.9% |
| 0.6.8 | 500,000 offers/s | 8.60 | 50.68 | −8.2% |
| 0.7.8 | 500,000 offers/s | 27.96 | 70.10 | −3.5% |

The two saturated comparisons reproduced the None p99 increase in all six pairs apiece. The 0.7.8 medians sit between the two ends of the historical range. Each comparison has its own adjacent 0.8.6 attempts. The saturated Required throughput loss also repeated in every pair, including when using 0.7.8 as the reference.

The Required p99 backlog estimate stayed at 63 later sends in all three saturated comparisons. In the 0.7.8-to-0.8.6 repeat, active CPU per completed publication rose 4.1% on the producer and 4.1% on the consumer, consistent with lower saturated throughput at similar pressure.

The scheduled None cohorts both completed around 499.6 thousand messages/s from the scheduled cohort start through the last completion. Actual offers sometimes fell behind the target and then caught up. Counting that schedule debt, median scheduled-offer-to-delivery p99 moved from 2.74 to 3.23 ms against 0.6.8 and from 3.61 to 3.25 ms against 0.7.8. This distinguishes the reproduced offer-to-receive regression from the effect of scheduling debt on end-to-end latency. The sidecars timestamp send return and receive return. The intervening interval can include Queue wait, scheduling, and work inside receive. [Reconstructed Linux ARM64 tail and backlog measurements](neo-tail-summary.json)

## Resource envelope and recovery

Each traffic path has its own producer Task, credit ring, and Source. In the composed workload only the recorded order producer extends payload storage. The telemetry payload and transport state use one page-rounded shared mapping per generation. It can retain at most 64 frames and creates no persistent Queue transport, Source progress, or producer log file. During replacement, an old borrowed or held mapping can overlap the new mapping. The tested scope is one old and one new generation with at most one publisher processing the flood at a time. Host CPU, physical memory and the recording volume remain shared resources. The matched disk-limited exhaustion test runs separately on an isolated filesystem. [Ephemeral resource lifetimes](../../../docs/ephemeral-queue.md#close-crash-and-replacement) · [Recorded retention contract](../../../docs/producer-log.md#recorded-retention-and-reclamation)

The order producer reached **1.41 MiB** of allocated files and retained **68 KiB** and 32 replayable orders after the final cycle in every attempt. Both hosts had ample free space for the composed run. The ephemeral mapping reserved 72 KiB per generation on Linux ARM64 and 80 KiB on macOS ARM64. One stale mapping plus its replacement therefore accounts for up to 144 KiB and 160 KiB respectively. Under pressure, the maximum observed per-process peak RSS for the order producer and consumer was 5.11 and 4.91 MiB on Linux ARM64 and 4.23 and 4.31 MiB on macOS ARM64. Those process totals include shared pages.

The earlier focused gates retain evidence for segmented allocation and rotation, disk-limited history growth beyond the live working set, and reclaim interruption at each persisted checkpoint. [Independent budget isolation](../milestone-8-producer-isolation/REPORT.md) · [Ephemeral transport](../milestone-8-ephemeral-queue/REPORT.md) · [Recorded segment rotation](../milestone-8-recorded-segmentation/REPORT.md) · [Disk-limited growth](../milestone-8-disk-limited-recording/REPORT.md) · [Reclaim recovery](../milestone-8-recorded-retention/REPORT.md)

## Native tests and retained evidence

Strict diagnostics-on Release builds with `-Wall -Wextra -Werror` passed 1,267 standard tests on macOS ARM64 and 1,282 on Linux ARM64, including the primer walkthrough. The separate real-exhaustion regression passed on both. The 64 MiB APFS fixture reached an unaccepted send after 956 frames, and the 12 MiB tmpfs fixture reached it after 168 frames. Both preserved prior receive and replay and successfully retried the same publication ID after freeing space.

The primary archive contains 96 formal attempts. All were reconstructed from the raw process samples, then reconstructed again directly from the sealed archived copy with the same summary. The follow-up contains another 144 verified Linux ARM64 attempts. archive readback verified **514 payloads** across both archives and both sets of index files. The raw evidence includes the initial sandboxed pressure smoke and the two macOS ARM64 launcher failures before formal timing, along with the successful retries. [Verified summary](summary.json) · [Archive guide](ARCHIVE.md)

## Replay from original samples

Restore the archived payloads into the study's `raw/` tree using the [archive guide](ARCHIVE.md). Run from the repository root. The source package contains two shallow checkouts whose commit IDs can be verified after extraction. The verifier checks the original direct worker archives, matches each composed producer and consumer sample and regenerates the per-attempt metrics from the raw records.

```sh
study="$PWD/benchmarks/results/milestone-8-final-qualification"
raw="$study/raw"
replay="$(mktemp -d "$PWD/build/m8-replay.XXXXXX")"
(cd "$raw/reproduction" && shasum -a 256 -c SOURCE.SHA256)
tar -xzf "$raw/reproduction/qualification-sources.tar.gz" -C "$replay"
test "$(git -C "$replay/source" rev-parse HEAD)" = "$(cat "$raw/reproduction/candidate.commit")"
python3 -B "$study/verify_qualification.py" "$raw" --head-root "$replay/source" \
  --output "$replay/summary.json"
cmp "$study/summary.json" "$replay/summary.json"
python3 -B "$study/plot_qualification.py" "$replay/summary.json" --output-dir "$replay"
```

The plotter requires Matplotlib. The verified summary retains the per-attempt values and paired variation. After restoring the second catalog, verify the Linux ARM64 follow-up and reconstruct the tail split from the originals.

```sh
for reference in m6 m7; do
  python3 -B "$study/neo_followup.py" --head-root "$replay/source" verify \
    "$raw/neo-followup/$reference" || exit
done
python3 -B "$study/neo_tail_analysis.py" "$raw/neo/ordinary" \
  "$raw/neo-followup/m6" "$raw/neo-followup/m7" --output "$replay/neo-tail-summary.json"
cmp "$study/neo-tail-summary.json" "$replay/neo-tail-summary.json"
```
