# Milestone 8 integration qualification

Framework **0.8.7** integrates separate producer Task budgets, ephemeral Queues, segmented and disk-limited recording, and explicit recorded reclamation. The measured candidate is `506fe3f92ae038325bfb50965675838c4a4e0e49`. The matched **0.8.6** control is the Step 8.6 staging merge at `91b0faeb72273b68cb71e946b501fd08a9ea61bb`. The source delta between the two pins is `VERSION`, which supplies the framework version recorded when creating a Session. [Milestone completion review](../../../docs/milestones/milestone-8-completion.md)

## Fresh macOS ARM64 and Linux ARM64 checks

Both hosts build fresh strict Release and diagnostics-off Release binaries. The strict suite includes the Session creator-version check and the full primer walkthrough. The isolated volume test separately exercises a real filesystem-full result, preserved receive and replay, and retry of the same publication ID after space is freed.

The direct IPC guard uses the Step 8.6 protocol. Two independent processes exchange 64-byte frames at saturation. Angaria uses a fixed recorded log and 64 Queue credits. Each attempt uses 8,192 preload messages, 4,096 warmup messages, and 16,384 verified completions. Six matched rounds rotate Angaria None, Angaria Required, and nanomsg 1.3.0, alternating adjacent version order. Angaria Required completes work through consumer acknowledgment. Delivery p99 measures from actual offer through successful receive return, followed by payload verification. Linux ARM64 workers inherit CPUs 2–5, and macOS ARM64 uses its normal scheduler. The expected result is equivalent performance within measured variation across a framework version bump.

The 0.8.7 composed case verifies 16,384 recorded orders with four cycles of reclaim and retained replay. A separate telemetry process fills its ephemeral Queue, dies, and is replaced while recorded traffic continues. The pressure check measures verified order delivery during the outage, the stale telemetry Source reset, the reopened Source sequence, and the order producer's final storage.

macOS ARM64 passed **1,267** ordinary strict tests and Linux ARM64 passed **1,282**, including the primer walkthrough. The real-exhaustion tests on an isolated APFS volume and tmpfs passed separately. On each host, **47 of 48** diagnostics-off runtime object files were byte-identical across the two builds. The remaining object, `runtime_session.cpp.o`, carries the framework version.

### Primary direct IPC results

| Host | Profile | 0.8.6 completed throughput (k messages/s) | 0.8.7 completed throughput (k messages/s) | 0.8.6 delivery p99 (µs) | 0.8.7 delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Angaria None | 688.47 | 674.48 | 60.04 | 41.94 |
| Linux ARM64 | Angaria Required | 389.56 | 387.32 | 217.10 | 217.06 |
| Linux ARM64 | nanomsg | 525.61 | 513.74 | 79.68 | 132.14 |
| macOS ARM64 | Angaria None | 1,388.93 | 1,260.61 | 36.5 | 43.0 |
| macOS ARM64 | Angaria Required | 1,014.55 | 1,035.60 | 125.5 | 180.5 |
| macOS ARM64 | nanomsg | 1,023.31 | 924.32 | 21.5 | 18.0 |

Each cell is the median of six attempts. The nanomsg columns measure the same transport in the corresponding revision lanes. Linux ARM64's paired median throughput changes were −1.4% for None and −0.2% for Required. Paired Required delivery p99 changed −1.0%, with individual changes from −3.7% to +4.0%. None p99 varied in both directions. Linux ARM64's pre-timing aggregate CPU samples reported 100% idle. [Reconstructed attempts and paired ranges](summary.json)

[Archived figure · Same-host matched IPC throughput and delivery p99](../HISTORICAL-FIGURES.md#milestone-8-integration)

### macOS ARM64 confirmation

One initial None pair had 78.9% lower throughput for the integration binary. The primary paired median was 8.1% lower. The 36-attempt confirmation repeated the same three transports with a fresh Session per attempt. The largest paired None throughput drop was 11.7% in the confirmation, and the median was 3.6% lower. The confirmation range was −11.7% to +7.5%. The nanomsg control's median paired change was −6.7% in the confirmation, with pairs in both directions.

| Profile | Initial paired throughput change | Confirmation paired throughput change | Initial paired delivery p99 change | Confirmation paired delivery p99 change |
| --- | ---: | ---: | ---: | ---: |
| Angaria None | −8.1% | −3.6% | +7.5% | −14.0% |
| Angaria Required | +0.5% | −0.6% | +35.1% | −3.6% |
| nanomsg | −5.1% | −6.7% | +3.8% | +3.3% |

The large throughput outlier and the higher paired Angaria p99 trends did not recur. The timed host samples show 80.3–86.7% idle CPU before the initial ordinary cohort and about 86% before confirmation. Four Codex helpers remained active, and macOS reported no thermal warning. Both cohorts are retained. The paired change is the median of within-round percentage changes. The main table and figure show the primary cohort only.

### Composed order delivery and Linux ARM64 confirmation

macOS ARM64 completed **24.42k orders/s** at **198 µs** delivery p99. Linux ARM64's initial run completed **22.68k orders/s** at **10.45 ms** delivery p99. Each verified all 16,384 orders and the retained suffix. macOS ARM64 completed 277 orders during the telemetry outage and Linux ARM64 completed 251. Each detected one telemetry reset, and order producer files peaked at 1.41 MiB and ended at 68 KiB on both hosts.

Linux ARM64's initial first cycle contained all 366,795 order `QueueFull` retries and repeated receive-return gaps up to 19.93 ms. It took place before the telemetry restart or any reclaim. Delivery p99 was 10.46 ms in that cycle and 87.88–91.84 µs in the other three cycles. Whole-run send-return-to-delivery p99 was 10.45 ms. These timestamps locate the slow interval after send return but leave the underlying cause open.

The stall did not recur in three fresh adjacent staging and integration pairs. Median wall throughput was **24.32k orders/s** on 0.8.6 and **24.31k orders/s** on 0.8.7. Delivery p99 ranged from **80.72 to 83.04 µs** on 0.8.6 and **83.56 to 87.84 µs** on 0.8.7. All six attempts had zero order `QueueFull` retries and completed at least 251 orders while telemetry was absent. [Linux ARM64 pressure confirmation](neo-pressure-summary.json)

The two integration archives cover 108 ordinary and eight composed attempts. All **306 payloads** passed an independent archive readback before final CI. Replay from the sealed archived originals produced byte-identical summaries. [Archive guide](ARCHIVE.md)

## Milestone 8 qualification carried into the release

Step 8.6 measured independent producer budgets, telemetry pressure, recovery, and retained order replay. Its benchmark report records the full evidence for growth, segment rotation, disk exhaustion, recorded retry, and guard lifetimes. We reread the 304-file primary and 210-file Linux ARM64 follow-up benchmark archives before integration. [Step 8.6 results](../milestone-8-final-qualification/REPORT.md) · [Step 8.6 archive guide](../milestone-8-final-qualification/ARCHIVE.md)

In the Step 8.6 saturated 64-credit direct control on Linux ARM64, Angaria None delivery p99 rose from **10.04 to 95.20 µs** across 0.6.8 to 0.8.6. Most of the rise came after successful send return alongside an increase in the number of outstanding sends. Angaria Required paired throughput fell **7.6%** against 0.6.8 and **3.9%** against the 0.7.8 reference in the follow-up. These comparisons span the runtime changes before the integration bump. The direct IPC guard above measures the incremental 0.8.6-to-0.8.7 result. [Linux ARM64 regression analysis](../milestone-8-final-qualification/REPORT.md#linux-arm64-direct-ipc-regressions)

## Replay from original samples

Follow the [archive guide](ARCHIVE.md) to restore and verify the evidence. Run from the repository root with Python 3.10 or later and Matplotlib for the figure.

```sh
study="$PWD/benchmarks/results/milestone-8-integration"
raw="$study/raw"
mkdir -p "$PWD/build"
replay="$(mktemp -d "$PWD/build/m8-integration-replay.XXXXXX")"
(cd "$raw/reproduction" && shasum -a 256 -c SOURCE.SHA256)
tar -xzf "$raw/reproduction/staging-source.tar.gz" -C "$replay"
cp -R "$replay/base-source" "$replay/head-source"
git -C "$replay/head-source" fetch "$raw/reproduction/integration.bundle" refs/heads/milestone-8
git -C "$replay/head-source" switch --detach FETCH_HEAD
test "$(git -C "$replay/head-source" rev-parse HEAD)" = "$(cat "$raw/reproduction/head.commit")"
python3 -B "$study/summarize.py" --head-root "$replay/head-source" "$raw" --output "$replay/summary.json"
cmp "$study/summary.json" "$replay/summary.json"
python3 -B "$study/plot_integration.py" "$replay/summary.json" --output "$replay/integration-comparison.png"
python3 -B "$study/pressure_confirmation.py" --head-root "$replay/head-source" \
  "$raw/neo-pressure-confirmation" --output "$replay/neo-pressure-summary.json"
cmp "$study/neo-pressure-summary.json" "$replay/neo-pressure-summary.json"
```
