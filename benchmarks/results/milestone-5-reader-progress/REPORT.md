# Reader-cut and operation-specific progress qualification

Later evidence: the [receipt-cache study](../milestone-5-receipt-cache/REPORT.md) replaces normal receipt decoding with a full live-byte comparison against a private canonical encoding. This report remains the historical qualification of `7e3b8baf60dd`; its measured values and decode behavior are unchanged.

Final qualification succeeded for **691/691 attempts**. Separate screening succeeded for **36/36 attempts**. The declared populations retain **727 original attempt archives**. The 40 short ARM smoke attempts provide correctness coverage only. Screening and final confirmation remain separate populations.

Framework **0.5.2**; final measured candidate **`7e3b8baf60dd2520e19bdda3e039037cefde94c1`**. Every declared probe, including failed, unfavorable or superseded attempts, remains separately retained.

The same-host direct baseline is **`84a0232ee78d0d36eb4b118a5164b16334c7c882`** (0.5.2). Linux also retains the independent milestone-4 control **`9dd8aadf6100fe395fd13bcaaa34b0c50949e348`** (0.4.43). Historical ID/send/status, current ordinary-send and Source scaling remain distinct workloads.

## Reading the matched results

**Linux Required mode against the prior PR head.** These are separate 64/256/1,024-byte populations; the changes below come from all six same-round pairs for each payload.

- **64 bytes:** completed throughput +9.18% (0/6 pairs worse); delivery p50 -9.52% (0/6 pairs worse).
- **256 bytes:** completed throughput +5.80% (0/6 pairs worse); delivery p50 -6.43% (0/6 pairs worse).
- **1,024 bytes:** completed throughput +3.85% (0/6 pairs worse); delivery p50 -3.95% (0/6 pairs worse).

**Remaining Linux Required difference from milestone 4.** This independent control measures the remaining difference from 0.4.43.

- **64 bytes:** completed throughput -6.53% (6/6 pairs worse); delivery p50 +7.35% (6/6 pairs worse).
- **256 bytes:** completed throughput -5.13% (6/6 pairs worse); delivery p50 +5.13% (6/6 pairs worse).
- **1,024 bytes:** completed throughput -3.47% (6/6 pairs worse); delivery p50 +3.24% (6/6 pairs worse).

**macOS ARM64 regressions in this candidate.** The following populations have a negative median paired throughput change or a positive median delivery-p99 change against the prior PR head. Their cause has not been isolated.

- **64 bytes, None:** completed throughput -1.81% (5/6 pairs worse); delivery p99 +7.14% (3/6 pairs worse); HEAD p99 6.00 [5.00, 8.00] µs (median [minimum, maximum]).
- **256 bytes, None:** completed throughput -5.61% (4/6 pairs worse); delivery p99 +95.00% (4/6 pairs worse); HEAD p99 23.00 [5.00, 57.00] µs (median [minimum, maximum]).
- **256 bytes, Required:** delivery p99 +28.89% (4/6 pairs worse); HEAD p99 33.00 [23.00, 109.00] µs (median [minimum, maximum]).
- **1,024 bytes, None:** completed throughput -0.85% (4/6 pairs worse); delivery p50 -25.00% (0/6 pairs worse).
- **1,024 bytes, Required:** completed throughput -4.62% (4/6 pairs worse); delivery p50 -30.51% (0/6 pairs worse).

Full six-pair ranges and the absolute observations remain in the tables below. These summaries do not pool inputs, payload sizes, hosts or runs.

For this frozen source, the ordinary strict build passed **799/799 tests** and the diagnostics build passed **796/796 tests**. The public API and primer examples are unchanged.

![Linux optimization: all six paired throughput and latency changes](optimization-linux-x86_64.png)

![macOS ARM64 optimization: all six paired throughput and latency changes](optimization-macos-m4.png)

Plots show throughput percentage changes and absolute latency changes in microseconds. All six pairs, medians and full ranges are visible; axes are scaled per host using all six pairs across all three payload sizes. The milestone-4 control remains separate.

## Development probes

### linux-probe-1/before

Candidate **`7e3b8baf60dd2520e19bdda3e039037cefde94c1`**; baseline **`84a0232ee78d0d36eb4b118a5164b16334c7c882`**. Preset ownership: 36 planned attempts, 64-byte payload, both acknowledgment modes and nanomsg. Each profile retains six adjacent BASE/HEAD pairs. This screening cohort is separate from final qualification.

| Mode | Completed throughput paired change | Delivery p50 change | Delivery p99 change |
| --- | --- | --- | --- |
| None | +0.30% [-6.03, +2.46]; 2/6 worse | +0.82% [-5.01, +6.80]; 5/6 worse | -18.01% [-43.87, -7.70]; 0/6 worse |
| Required | +8.82% [+8.22, +9.14]; 0/6 worse | -9.55% [-10.12, -8.50]; 0/6 worse | -5.14% [-8.15, +28.08]; 2/6 worse |

## Final matched one-input results

Cells show median **[minimum, maximum]** of all six same-round HEAD/BASE percentage changes, then worse-pair count. Higher throughput and lower latency are favorable. Ranges are observations, not confidence intervals. No sample, input, run, host or workload population is pooled.

| Control | Host | Bytes | Mode | Completed throughput change | Delivery p50 change | Delivery p99 change |
| --- | --- | ---: | --- | --- | --- | --- |
| before | Linux x86_64 | 64 | None | -1.65% [-3.42, +0.31]; 5/6 worse | -8.22% [-11.74, -5.64]; 0/6 worse | -4.83% [-19.86, +35.91]; 2/6 worse |
| before | Linux x86_64 | 64 | Required | +9.18% [+4.06, +11.94]; 0/6 worse | -9.52% [-12.00, -5.34]; 0/6 worse | -7.32% [-10.44, -4.69]; 0/6 worse |
| before | Linux x86_64 | 256 | None | -0.67% [-2.69, +1.01]; 5/6 worse | -10.64% [-20.67, -2.37]; 0/6 worse | -29.57% [-66.59, +61.78]; 1/6 worse |
| before | Linux x86_64 | 256 | Required | +5.80% [+3.38, +8.64]; 0/6 worse | -6.43% [-9.46, -4.11]; 0/6 worse | -0.99% [-11.19, +8.93]; 2/6 worse |
| before | Linux x86_64 | 1024 | None | +0.73% [-0.58, +1.20]; 1/6 worse | -13.05% [-14.92, -7.41]; 0/6 worse | +0.12% [-26.18, +59.43]; 3/6 worse |
| before | Linux x86_64 | 1024 | Required | +3.85% [+2.50, +5.28]; 0/6 worse | -3.95% [-5.79, -2.90]; 0/6 worse | -2.67% [-8.54, +0.43]; 1/6 worse |
| milestone4 | Linux x86_64 | 64 | None | +0.59% [-2.32, +19.71]; 3/6 worse | +2.96% [-7.74, +5.96]; 5/6 worse | +5.60% [-2.92, +17.11]; 4/6 worse |
| milestone4 | Linux x86_64 | 64 | Required | -6.53% [-8.76, -3.26]; 6/6 worse | +7.35% [+2.80, +9.44]; 6/6 worse | +14.04% [+10.22, +19.88]; 6/6 worse |
| milestone4 | Linux x86_64 | 256 | None | +0.50% [-0.48, +1.89]; 1/6 worse | +2.43% [+1.68, +4.29]; 6/6 worse | +0.12% [-19.15, +161.88]; 3/6 worse |
| milestone4 | Linux x86_64 | 256 | Required | -5.13% [-5.87, -3.65]; 6/6 worse | +5.13% [+2.61, +5.32]; 6/6 worse | +11.18% [+5.99, +23.32]; 6/6 worse |
| milestone4 | Linux x86_64 | 1024 | None | -0.88% [-1.07, +0.00]; 5/6 worse | +2.61% [+0.41, +5.09]; 6/6 worse | +12.38% [-8.42, +52.23]; 4/6 worse |
| milestone4 | Linux x86_64 | 1024 | Required | -3.47% [-4.51, -2.53]; 6/6 worse | +3.24% [+2.85, +4.65]; 6/6 worse | +9.28% [+2.29, +14.34]; 6/6 worse |
| before | macOS ARM64 | 64 | None | -1.81% [-8.36, +5.34]; 5/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +7.14% [-16.67, +20.00]; 3/6 worse |
| before | macOS ARM64 | 64 | Required | +1.95% [-1.98, +49.18]; 1/6 worse | -15.48% [-16.67, +0.00]; 0/6 worse | -1.27% [-91.82, +172.73]; 3/6 worse |
| before | macOS ARM64 | 256 | None | -5.61% [-9.61, +8.22]; 4/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +95.00% [-14.81, +333.33]; 4/6 worse |
| before | macOS ARM64 | 256 | Required | +6.78% [-4.25, +14.80]; 2/6 worse | -11.11% [-18.18, -11.11]; 0/6 worse | +28.89% [-68.07, +100.00]; 4/6 worse |
| before | macOS ARM64 | 1024 | None | -0.85% [-10.42, +7.12]; 4/6 worse | -25.00% [-25.00, +0.00]; 0/6 worse | -1.72% [-33.33, +131.03]; 2/6 worse |
| before | macOS ARM64 | 1024 | Required | -4.62% [-8.31, +5.59]; 4/6 worse | -30.51% [-43.75, -7.14]; 0/6 worse | -4.51% [-11.54, +10.64]; 2/6 worse |

## Final absolute one-input observations

HEAD observations from each host’s direct before/after cohort only. Cells retain median [minimum, maximum] of six run-specific results. Other control cohorts remain separate in the full host tables.

| Host | Bytes | Mode | Completed K/s | Delivery p50 µs | Delivery p99 µs |
| --- | ---: | --- | --- | --- | --- |
| Linux x86_64 | 64 | None | 909.15 [893.02, 916.87] | 1.27 [1.25, 1.29] | 3.15 [2.92, 4.77] |
| Linux x86_64 | 64 | Required | 761.69 [754.55, 772.71] | 10.08 [9.90, 10.18] | 21.10 [20.66, 22.21] |
| Linux x86_64 | 256 | None | 728.83 [722.16, 738.34] | 1.66 [1.60, 1.81] | 4.49 [3.58, 7.39] |
| Linux x86_64 | 256 | Required | 618.17 [601.08, 625.63] | 12.49 [12.38, 12.89] | 25.16 [24.26, 26.58] |
| Linux x86_64 | 1024 | None | 375.39 [369.65, 376.62] | 3.65 [3.56, 3.69] | 21.07 [15.27, 25.89] |
| Linux x86_64 | 1024 | Required | 361.59 [359.29, 363.67] | 22.33 [22.15, 22.60] | 34.40 [33.52, 35.43] |
| macOS ARM64 | 64 | None | 1,050.34 [936.34, 1,130.79] | 1.00 [1.00, 1.00] | 6.00 [5.00, 8.00] |
| macOS ARM64 | 64 | Required | 938.07 [883.19, 988.60] | 5.50 [5.00, 6.00] | 29.00 [9.00, 32.00] |
| macOS ARM64 | 256 | None | 658.31 [500.02, 804.36] | 1.00 [1.00, 1.00] | 23.00 [5.00, 57.00] |
| macOS ARM64 | 256 | Required | 609.96 [500.06, 682.50] | 8.00 [8.00, 9.00] | 33.00 [23.00, 109.00] |
| macOS ARM64 | 1024 | None | 303.14 [280.63, 319.93] | 3.00 [3.00, 3.00] | 30.50 [28.00, 67.00] |
| macOS ARM64 | 1024 | Required | 294.95 [283.75, 309.44] | 9.50 [8.00, 13.00] | 98.00 [92.00, 104.00] |

## Processing acknowledgment latency

| Control | Host | Bytes | HEAD ACK p50 µs | p50 paired change | HEAD ACK p99 µs | p99 paired change |
| --- | --- | ---: | --- | --- | --- | --- |
| before | Linux x86_64 | 64 | 10.56 [10.37, 10.66] | -9.28% [-11.74, -5.06]; 0/6 worse | 21.57 [21.20, 22.84] | -7.29% [-10.47, -4.14]; 0/6 worse |
| before | Linux x86_64 | 256 | 13.21 [13.10, 13.62] | -6.19% [-9.22, -3.97]; 0/6 worse | 25.91 [24.97, 27.32] | -1.21% [-10.73, +8.30]; 2/6 worse |
| before | Linux x86_64 | 1024 | 24.06 [23.87, 24.34] | -3.73% [-5.52, -2.73]; 0/6 worse | 36.29 [35.33, 37.18] | -2.51% [-8.97, +0.62]; 1/6 worse |
| milestone4 | Linux x86_64 | 64 | 10.66 [10.38, 10.77] | +7.55% [+3.15, +9.66]; 6/6 worse | 22.54 [22.38, 22.87] | +14.45% [+10.69, +19.34]; 6/6 worse |
| milestone4 | Linux x86_64 | 256 | 13.34 [13.08, 13.50] | +5.23% [+2.77, +5.42]; 6/6 worse | 25.83 [24.50, 30.00] | +10.57% [+6.34, +22.38]; 6/6 worse |
| milestone4 | Linux x86_64 | 1024 | 24.13 [24.03, 24.36] | +3.21% [+2.88, +4.60]; 6/6 worse | 36.73 [36.40, 37.63] | +9.45% [+2.58, +14.10]; 6/6 worse |
| before | macOS ARM64 | 64 | 6.00 [5.00, 6.00] | -14.29% [-16.67, +0.00]; 0/6 worse | 29.50 [10.00, 32.00] | +0.11% [-90.91, +172.73]; 3/6 worse |
| before | macOS ARM64 | 256 | 8.00 [8.00, 10.00] | -11.11% [-20.00, -9.09]; 0/6 worse | 33.50 [24.00, 109.00] | +27.63% [-67.23, +86.67]; 4/6 worse |
| before | macOS ARM64 | 1024 | 11.00 [10.00, 15.00] | -23.96% [-38.89, -6.67]; 0/6 worse | 100.00 [94.00, 106.00] | -3.48% [-10.48, +10.42]; 2/6 worse |

## Current ordinary-send and Source coverage

Linux separately completes all **207 ordinary public-send attempts** and all **120 Source attempts**. Source uses 1/2/4/8 inputs, distinct/shared producers, Strict/RoundRobin, both acknowledgment modes and nanomsg, with three fixed cyclic rotations. Per-input delivery/ACK quantiles remain separate in [Linux tables](linux-x86_64/TABLES.md). No matched multi-input speedup is inferred from another host run. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

macOS ARM64 retains the **108-attempt direct matched control**. The prior milestone-4/Mac Source populations are not repeated or silently reused as new matched measurements. The two hosted ARM Source smokes provide correctness coverage, with no latency-tail or throughput headline.

## Implementation scope and risk boundaries

Producer readers reuse an actually acquired committed boundary and return a newly validated record view without decoding that record again. Older indexed records retain their existing decode path. A reader-owned acquired-tail watermark prevents a supplied future cut from promoting uncommitted bytes; tail rollback and malformed committed prefixes remain errors.

Operation-specific progress methods derive issue/acknowledge/release after-state from owned current state. Live receipt validation remains in the acknowledgment/release path; no pinned-receipt cache is introduced. The selected absolute image remains the commit authority, and uncertain publication must settle before further scheduling or hint repair. Public ownership, FIFO, replay, optional acknowledgments, storage formats and version0.5.2 remain unchanged.

The matched results measure the combined implementation change, not an isolated causal contribution from either optimization. Standard correctness tests and focused deterministic work guards accompany the measurements; hosted wall-clock thresholds are not CI gates.

## Tables, plots and evidence

[linux-x86_64 tables](linux-x86_64/TABLES.md)

[macos-m4 tables](macos-m4/TABLES.md)

[linux-arm64-smoke tables](linux-arm64-smoke/TABLES.md)

[macos-arm64-smoke tables](macos-arm64-smoke/TABLES.md)

[linux-probe-1 tables](linux-probe-1/TABLES.md)

**linux-x86_64/before**: [latency-throughput-saturation-64](linux-x86_64/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/before/latency-throughput-saturation-1024.png)

**linux-x86_64/milestone4**: [latency-throughput-saturation-64](linux-x86_64/milestone4/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/milestone4/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/milestone4/latency-throughput-saturation-1024.png)

**linux-x86_64/ordinary**: [latency-throughput](linux-x86_64/ordinary/latency-throughput.png) · [history-sensitivity](linux-x86_64/ordinary/history-sensitivity.png) · [offered-load](linux-x86_64/ordinary/offered-load.png) · [backpressure](linux-x86_64/ordinary/backpressure.png) · [cpu-faults](linux-x86_64/ordinary/cpu-faults.png) · [long-stream](linux-x86_64/ordinary/long-stream.png)

**linux-x86_64/multi**: [distinct-aggregate_completed_per_second](linux-x86_64/multi/distinct-aggregate_completed_per_second.png) · [distinct-delivery_p50_us](linux-x86_64/multi/distinct-delivery_p50_us.png) · [distinct-delivery_p99_us](linux-x86_64/multi/distinct-delivery_p99_us.png) · [shared-aggregate_completed_per_second](linux-x86_64/multi/shared-aggregate_completed_per_second.png) · [shared-delivery_p50_us](linux-x86_64/multi/shared-delivery_p50_us.png) · [shared-delivery_p99_us](linux-x86_64/multi/shared-delivery_p99_us.png)

**macos-m4/before**: [latency-throughput-saturation-64](macos-m4/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](macos-m4/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](macos-m4/before/latency-throughput-saturation-1024.png)

**linux-probe-1/before**: screening tables only; no plot was collected for this probe.

The [predeclared plan](README.md), [table/transfer audit](checks/transferred-evidence-audit.json) and original source/build/dependency manifests retain every declared population. All transferred raw archives were SHA256 checked after successful original-run reconstruction. The report does not decompress the same raw archives again. Failed/incomplete extra cohorts remain preserved separately in the audit.

[linux-ci run 46270438958](https://github.com/smangano/angaria/actions/runs/46270438958): success.

[native-ci run 46270438903](https://github.com/smangano/angaria/actions/runs/46270438903): success.

[qualification run 46271172898](https://github.com/smangano/angaria/actions/runs/46271172898): success.

[probe run 46270507133](https://github.com/smangano/angaria/actions/runs/46270507133): success.

Bulky raw data and process logs are retained in the maintainer archive. The restoration catalog records their byte counts and SHA256 hashes. archive publication is a separate step requiring an independent reread; this report generator does not claim to have performed that copy. CI artifacts are temporary transfer storage.
