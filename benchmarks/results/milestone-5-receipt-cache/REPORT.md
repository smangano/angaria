# Processing-receipt cache qualification

Final qualification succeeded for **484/484 attempts**. Separate screening succeeded for **108/108 attempts**. The declared populations retain **592 original attempt archives**. Another **87 indexed extra attempt archives** are preserved separately. Another **336 successful superseded attempt archives** are retained only, for **928 original archives** across the declared main and retained groups. Across **17 declared cohorts** and **1 incomplete extra cohort(s)**, preserved evidence contains **1015 compressed attempt archives**, plus **1 interrupted in-flight attempt(s)** represented by **14 uncompressed files**. The 40 short ARM smoke attempts provide correctness coverage only. Screening and final confirmation remain separate populations.

Framework **0.5.2**; final measured candidate **`52cdfec7ec1be36ac7066b16c164d19c354e61f1`**. Every declared probe, including failed, unfavorable or superseded attempts, remains separately retained.

The same-host direct baseline is **`1126c47c6b4182c29691ab61b6f4916e37efe9e8`** (0.5.2). Linux also retains the independent milestone-4 control **`9dd8aadf6100fe395fd13bcaaa34b0c50949e348`** (0.4.43). Historical ID/send/status controls and current Source scaling remain distinct workloads.

## Reading the matched results

**Linux Required mode against the prior PR head.** These are separate 64/256/1,024-byte populations; the changes below come from all six same-round pairs for each payload.

- **64 bytes:** completed throughput +0.80% (2/6 pairs worse); delivery p50 -0.59% (0/6 pairs worse).
- **256 bytes:** completed throughput +0.42% (2/6 pairs worse); delivery p50 -0.58% (2/6 pairs worse).
- **1,024 bytes:** completed throughput +0.56% (0/6 pairs worse); delivery p50 -0.76% (0/6 pairs worse).

**Remaining Linux Required difference from milestone 4.** This independent control measures the remaining difference from 0.4.43.

- **64 bytes:** completed throughput -2.85% (6/6 pairs worse); delivery p50 +2.77% (6/6 pairs worse).
- **256 bytes:** completed throughput -3.04% (6/6 pairs worse); delivery p50 +2.63% (6/6 pairs worse).
- **1,024 bytes:** completed throughput -1.46% (6/6 pairs worse); delivery p50 +1.34% (6/6 pairs worse).

**macOS ARM64 regressions in this candidate.** The following populations have a negative median paired throughput change or a positive median delivery-p99 change against the prior PR head. Their cause has not been isolated.

- **256 bytes, None:** delivery p99 +34.29% (4/6 pairs worse); HEAD p99 8.00 [6.00, 13.00] µs (median [minimum, maximum]).
- **1,024 bytes, None:** delivery p99 +7.79% (4/6 pairs worse); HEAD p99 41.50 [34.00, 47.00] µs (median [minimum, maximum]).
- **1,024 bytes, Required:** completed throughput -5.34% (4/6 pairs worse); delivery p50 -7.69% (2/6 pairs worse).

Full six-pair ranges and the absolute observations remain in the tables below. These summaries do not pool inputs, payload sizes, hosts or runs.

For this frozen source, the ordinary strict build passed **802/802 tests** and the diagnostics build passed **799/799 tests**. The public API and primer examples are unchanged.

![Linux optimization: all six paired throughput and latency changes](optimization-linux-x86_64.png)

![macOS ARM64 optimization: all six paired throughput and latency changes](optimization-macos-m4.png)

Plots show throughput percentage changes and absolute latency changes in microseconds. All six pairs, medians and full ranges are visible; axes are scaled per host using all six pairs across all three payload sizes. The milestone-4 control remains separate.

## Development probes

### linux-probe-1/before

Candidate **`427deee994014854ad18dd2e7add283ebc3fcf16`**; baseline **`1126c47c6b4182c29691ab61b6f4916e37efe9e8`**. Preset ownership: 36 planned attempts, 64-byte payload, both acknowledgment modes and nanomsg. Each profile retains six adjacent BASE/HEAD pairs. This screening cohort is separate from final qualification.

First cache: copied decoded receipt object plus canonical bytes.

| Mode | Completed throughput paired change | Delivery p50 change | Delivery p99 change |
| --- | --- | --- | --- |
| None | +1.19% [-11.18, +8.56]; 2/6 worse | -1.82% [-82.77, +8.61]; 1/6 worse | -4.93% [-75.87, +12.75]; 1/6 worse |
| Required | -0.54% [-4.64, +2.89]; 3/6 worse | +0.45% [-3.26, +6.39]; 3/6 worse | +0.68% [-3.17, +6.02]; 3/6 worse |

### linux-probe-2/before

Candidate **`2138a94b0cd9b76aff7988d2761ed2c6167df77d`**; baseline **`1126c47c6b4182c29691ab61b6f4916e37efe9e8`**. Preset ownership: 36 planned attempts, 64-byte payload, both acknowledgment modes and nanomsg. Each profile retains six adjacent BASE/HEAD pairs. This screening cohort is separate from final qualification.

Lean cache: canonical 64 bytes plus generation, existing Source pin fields, std::equal comparison.

| Mode | Completed throughput paired change | Delivery p50 change | Delivery p99 change |
| --- | --- | --- | --- |
| None | +1.62% [-42.09, +18.63]; 1/6 worse | +0.16% [-1.18, +7.13]; 3/6 worse | +4.23% [-58.93, +1739.86]; 4/6 worse |
| Required | +1.12% [-0.17, +3.07]; 1/6 worse | -1.37% [-3.89, +0.25]; 1/6 worse | -2.01% [-9.62, +10.03]; 2/6 worse |

### linux-probe-3/before

Candidate **`52cdfec7ec1be36ac7066b16c164d19c354e61f1`**; baseline **`1126c47c6b4182c29691ab61b6f4916e37efe9e8`**. Preset ownership: 36 planned attempts, 64-byte payload, both acknowledgment modes and nanomsg. Each profile retains six adjacent BASE/HEAD pairs. This screening cohort is separate from final qualification.

Lean cache with explicit fixed-size std::memcmp over 64 bytes; a new runtime candidate.

| Mode | Completed throughput paired change | Delivery p50 change | Delivery p99 change |
| --- | --- | --- | --- |
| None | -0.95% [-4.61, +26.03]; 5/6 worse | +0.54% [-85.14, +5.63]; 5/6 worse | +10.71% [-86.90, +130.22]; 4/6 worse |
| Required | +0.80% [-7.35, +1.49]; 2/6 worse | -0.76% [-2.03, +1.91]; 2/6 worse | -3.45% [-16.42, +10.09]; 2/6 worse |

## Final matched one-input results

Cells show median **[minimum, maximum]** of all six same-round HEAD/BASE percentage changes, then worse-pair count. Higher throughput and lower latency are favorable. Ranges are observations, not confidence intervals. No sample, input, run, host or workload population is pooled.

| Control | Host | Bytes | Mode | Completed throughput change | Delivery p50 change | Delivery p99 change |
| --- | --- | ---: | --- | --- | --- | --- |
| before | Linux x86_64 | 64 | None | -0.67% [-3.34, +6.39]; 3/6 worse | +0.94% [-1.58, +2.41]; 4/6 worse | -0.58% [-23.60, +6.42]; 3/6 worse |
| before | Linux x86_64 | 64 | Required | +0.80% [-0.79, +2.58]; 2/6 worse | -0.59% [-2.98, -0.07]; 0/6 worse | -0.65% [-7.88, +5.95]; 3/6 worse |
| before | Linux x86_64 | 256 | None | -0.58% [-1.69, +0.84]; 4/6 worse | -1.04% [-11.17, +2.29]; 1/6 worse | +11.20% [-26.16, +103.55]; 5/6 worse |
| before | Linux x86_64 | 256 | Required | +0.42% [-3.63, +4.15]; 2/6 worse | -0.58% [-4.70, +4.32]; 2/6 worse | +0.55% [-0.75, +3.62]; 3/6 worse |
| before | Linux x86_64 | 1024 | None | -0.87% [-1.77, +0.01]; 5/6 worse | -7.52% [-13.89, -4.24]; 0/6 worse | -27.87% [-45.48, +47.30]; 1/6 worse |
| before | Linux x86_64 | 1024 | Required | +0.56% [+0.44, +2.88]; 0/6 worse | -0.76% [-2.87, -0.10]; 0/6 worse | -2.08% [-5.79, +2.60]; 1/6 worse |
| milestone4 | Linux x86_64 | 64 | None | +1.59% [-1.25, +2.54]; 2/6 worse | +3.24% [-7.61, +5.40]; 5/6 worse | -3.38% [-26.49, -0.36]; 0/6 worse |
| milestone4 | Linux x86_64 | 64 | Required | -2.85% [-4.02, -1.63]; 6/6 worse | +2.77% [+0.89, +4.48]; 6/6 worse | +7.74% [+5.85, +14.39]; 6/6 worse |
| milestone4 | Linux x86_64 | 256 | None | +0.84% [-1.04, +2.52]; 2/6 worse | +4.02% [+2.98, +14.77]; 6/6 worse | -13.46% [-31.74, +32.62]; 2/6 worse |
| milestone4 | Linux x86_64 | 256 | Required | -3.04% [-5.22, -1.21]; 6/6 worse | +2.63% [+1.41, +5.40]; 6/6 worse | +9.71% [+6.57, +19.24]; 6/6 worse |
| milestone4 | Linux x86_64 | 1024 | None | -1.57% [-3.83, +0.91]; 5/6 worse | -3.61% [-18.56, +4.91]; 2/6 worse | +8.33% [-26.61, +64.66]; 3/6 worse |
| milestone4 | Linux x86_64 | 1024 | Required | -1.46% [-2.02, -0.80]; 6/6 worse | +1.34% [+0.25, +2.34]; 6/6 worse | +5.19% [+3.80, +6.59]; 6/6 worse |
| before | macOS ARM64 | 64 | None | +7.13% [-12.73, +28.40]; 2/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | -6.25% [-53.85, +50.00]; 1/6 worse |
| before | macOS ARM64 | 64 | Required | +7.50% [-20.88, +62.82]; 2/6 worse | +0.00% [-16.67, +20.00]; 1/6 worse | -10.29% [-93.27, +288.46]; 2/6 worse |
| before | macOS ARM64 | 256 | None | +0.35% [-5.75, +7.75]; 3/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +34.29% [-62.50, +85.71]; 4/6 worse |
| before | macOS ARM64 | 256 | Required | +0.17% [-3.86, +11.95]; 3/6 worse | +0.00% [-11.11, +0.00]; 0/6 worse | -14.32% [-39.29, +85.71]; 2/6 worse |
| before | macOS ARM64 | 1024 | None | +0.54% [-7.84, +8.03]; 3/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +7.79% [-44.05, +10.00]; 4/6 worse |
| before | macOS ARM64 | 1024 | Required | -5.34% [-11.67, +7.12]; 4/6 worse | -7.69% [-46.15, +33.33]; 2/6 worse | -2.70% [-11.30, +10.48]; 3/6 worse |

## Final absolute one-input observations

HEAD observations from each host’s direct before/after cohort only. Cells retain median [minimum, maximum] of six run-specific results. Other control cohorts remain separate in the full host tables.

| Host | Bytes | Mode | Completed K/s | Delivery p50 µs | Delivery p99 µs |
| --- | ---: | --- | --- | --- | --- |
| Linux x86_64 | 64 | None | 908.05 [879.92, 920.36] | 1.27 [1.24, 1.30] | 2.85 [2.64, 3.05] |
| Linux x86_64 | 64 | Required | 772.47 [766.00, 803.45] | 9.97 [9.59, 10.08] | 20.24 [19.70, 20.47] |
| Linux x86_64 | 256 | None | 725.45 [713.74, 741.02] | 1.63 [1.61, 1.70] | 5.12 [3.71, 7.90] |
| Linux x86_64 | 256 | Required | 625.57 [606.09, 636.99] | 12.49 [12.24, 12.99] | 24.42 [22.76, 25.87] |
| Linux x86_64 | 1024 | None | 370.58 [364.25, 378.26] | 3.34 [3.03, 3.56] | 13.63 [11.89, 21.78] |
| Linux x86_64 | 1024 | Required | 367.58 [363.00, 372.79] | 22.13 [21.84, 22.30] | 32.46 [31.60, 34.01] |
| macOS ARM64 | 64 | None | 1,028.25 [813.87, 1,078.96] | 1.00 [1.00, 1.00] | 7.00 [6.00, 9.00] |
| macOS ARM64 | 64 | Required | 793.77 [698.41, 1,023.87] | 5.00 [5.00, 6.00] | 91.50 [7.00, 114.00] |
| macOS ARM64 | 256 | None | 677.35 [640.13, 726.95] | 1.00 [1.00, 1.00] | 8.00 [6.00, 13.00] |
| macOS ARM64 | 256 | Required | 631.49 [598.52, 666.50] | 8.00 [8.00, 8.00] | 25.50 [17.00, 29.00] |
| macOS ARM64 | 1024 | None | 307.74 [282.21, 325.18] | 3.00 [3.00, 3.00] | 41.50 [34.00, 47.00] |
| macOS ARM64 | 1024 | Required | 275.33 [249.77, 312.22] | 10.00 [7.00, 13.00] | 108.50 [91.00, 118.00] |

## Processing acknowledgment latency

| Control | Host | Bytes | HEAD ACK p50 µs | p50 paired change | HEAD ACK p99 µs | p99 paired change |
| --- | --- | ---: | --- | --- | --- | --- |
| before | Linux x86_64 | 64 | 10.43 [10.02, 10.55] | -0.75% [-3.13, -0.14]; 0/6 worse | 20.70 [20.21, 21.00] | -0.86% [-8.31, +5.60]; 3/6 worse |
| before | Linux x86_64 | 256 | 13.20 [12.95, 13.70] | -0.69% [-4.75, +4.02]; 2/6 worse | 25.30 [23.50, 26.68] | +0.92% [-0.58, +3.54]; 4/6 worse |
| before | Linux x86_64 | 1024 | 23.84 [23.54, 24.03] | -0.78% [-2.78, -0.11]; 0/6 worse | 34.29 [33.35, 35.88] | -1.94% [-5.53, +2.52]; 1/6 worse |
| milestone4 | Linux x86_64 | 64 | 10.37 [10.23, 10.44] | +2.89% [+0.92, +4.59]; 6/6 worse | 20.47 [19.90, 21.28] | +7.50% [+6.08, +14.09]; 6/6 worse |
| milestone4 | Linux x86_64 | 256 | 13.16 [12.99, 13.46] | +2.67% [+1.54, +5.47]; 6/6 worse | 24.85 [22.92, 25.59] | +9.80% [+6.55, +18.90]; 6/6 worse |
| milestone4 | Linux x86_64 | 1024 | 23.89 [23.65, 24.19] | +1.32% [+0.31, +2.29]; 6/6 worse | 35.77 [34.43, 36.75] | +5.12% [+3.93, +6.21]; 6/6 worse |
| before | macOS ARM64 | 64 | 6.00 [5.00, 6.00] | +0.00% [+0.00, +20.00]; 1/6 worse | 91.50 [7.00, 114.00] | -10.29% [-93.27, +288.46]; 2/6 worse |
| before | macOS ARM64 | 256 | 9.00 [9.00, 9.00] | +0.00% [-10.00, +12.50]; 1/6 worse | 26.00 [18.00, 30.00] | -13.75% [-37.93, +85.71]; 2/6 worse |
| before | macOS ARM64 | 1024 | 11.00 [9.00, 15.00] | -5.52% [-40.00, +40.00]; 3/6 worse | 110.00 [93.00, 120.00] | -2.65% [-10.34, +10.38]; 3/6 worse |

## Current Source coverage

Linux completes all **120 Source attempts**. Source uses 1/2/4/8 inputs, distinct/shared producers, Strict/RoundRobin, both acknowledgment modes and nanomsg, with three fixed cyclic rotations. Per-input delivery and acknowledgment quantiles remain separate in the [Linux tables](linux-x86_64/TABLES.md). The earlier 207-attempt ordinary-send matrix remains historical context and is not a current measurement. Angaria records replay and optionally processing acknowledgments; nanomsg provides neither.

macOS ARM64 retains the **108-attempt direct matched control**. The prior milestone-4/Mac Source populations are not repeated or silently reused as new matched measurements. The two hosted ARM Source smokes provide correctness coverage, with no latency-tail or throughput headline.

## Implementation scope and risk boundaries

The lean final candidate retains an independent canonical 64-byte encoding and a generation marker, reusing decoded fields already in Source pin state. Acknowledge and release compare all 64 live bytes with that encoding before reusing the fields. The expected bytes are never refreshed from a corrupt working row. Reserved-byte alterations remain detectable. The cache is tied to committed pin/generation, actor, input, Queue sequence and issuance; publication, recovery, generic commits and uncertain outcomes invalidate or rebuild it at the appropriate boundary. Explicit receipt inspection and cold/settle paths still decode and validate. This introduces no public API or storage-format change.

The final runtime uses an explicit fixed-size std::memcmp comparison of all 64 canonical receipt bytes. The screening history separately retains the first copied-decoded-object cache and the lean canonical-bytes/generation cache. Earlier source-equivalence proofs apply only to their named historical test-only qualification sources; the explicit comparison is a new runtime candidate requiring its own probe.

The matched results measure the receipt-cache implementation change. Standard correctness tests and focused deterministic work guards accompany the measurements; hosted wall-clock thresholds are not CI gates.

## Tables, plots and evidence

[linux-x86_64 tables](linux-x86_64/TABLES.md)

[macos-m4 tables](macos-m4/TABLES.md)

[linux-arm64-smoke tables](linux-arm64-smoke/TABLES.md)

[macos-arm64-smoke tables](macos-arm64-smoke/TABLES.md)

[linux-probe-1 tables](linux-probe-1/TABLES.md)

[linux-probe-2 tables](linux-probe-2/TABLES.md)

[linux-probe-3 tables](linux-probe-3/TABLES.md)

**linux-x86_64/before**: [latency-throughput-saturation-64](linux-x86_64/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/before/latency-throughput-saturation-1024.png)

**linux-x86_64/milestone4**: [latency-throughput-saturation-64](linux-x86_64/milestone4/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/milestone4/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/milestone4/latency-throughput-saturation-1024.png)

**linux-x86_64/multi**: [distinct-aggregate_completed_per_second](linux-x86_64/multi/distinct-aggregate_completed_per_second.png) · [distinct-delivery_p50_us](linux-x86_64/multi/distinct-delivery_p50_us.png) · [distinct-delivery_p99_us](linux-x86_64/multi/distinct-delivery_p99_us.png) · [shared-aggregate_completed_per_second](linux-x86_64/multi/shared-aggregate_completed_per_second.png) · [shared-delivery_p50_us](linux-x86_64/multi/shared-delivery_p50_us.png) · [shared-delivery_p99_us](linux-x86_64/multi/shared-delivery_p99_us.png)

**macos-m4/before**: [latency-throughput-saturation-64](macos-m4/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](macos-m4/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](macos-m4/before/latency-throughput-saturation-1024.png)

**linux-probe-1/before**: screening tables only; no plot was collected for this probe.

**linux-probe-2/before**: screening tables only; no plot was collected for this probe.

**linux-probe-3/before**: screening tables only; no plot was collected for this probe.

The [predeclared plan](README.md), [table/transfer audit](checks/transferred-evidence-audit.json) and original source/build/dependency manifests retain every declared population. All transferred raw archives were SHA256 checked after successful original-run reconstruction. The report does not decompress the same raw archives again. Failed/incomplete extra cohorts remain preserved separately in the audit.

## Superseded cohorts, build failures and interrupted qualification

The archive separately preserves **336 successful original attempts** from earlier qualification sources. Their complete manifests and empty failure lists remain unchanged under `retained/`. They are archive-only and supply no timing table, optimization plot or current performance comparison. Fresh final cohorts use the final source SHA.

- Source `2138a94b0cd9b76aff7988d2761ed2c6167df77d` / [run 46279136739](https://github.com/smangano/angaria/actions/runs/46279136739) stopped **before any Linux timing**: GCC -Werror=range-loop-construct identified pair copies in strict test builds. Original failure records and logs remain retained; successful native jobs keep their own success conclusions.

- Source `7350e158dd42eac23fbbb5770d103a35cbee30bb` / [run 46281070623](https://github.com/smangano/angaria/actions/runs/46281070623) stopped **before any Linux timing**: GCC -Werror=missing-field-initializers identified three omitted test JournalRecordRange::_envelope initializers. Original failure records and logs remain retained; successful native jobs keep their own success conclusions.

- Source `fd5fe420415b2b06706181fc618cf87834c5adb6` / [run 46282063505](https://github.com/smangano/angaria/actions/runs/46282063505) was canceled **during an incomplete Linux comparison cohort**: qualification was superseded by the explicit fixed-size comparison runtime candidate. Original failure records and logs remain retained; successful native jobs keep their own success conclusions.

The interrupted extra cohort `checks/raw/canceled-qualification-3/linux-x86_64-artifact/receipt-cache-before` retains **87 compressed attempt archives** from its **108-attempt plan**, plus **1 in-flight attempt(s)** with **14 uncompressed files**. Its original `complete` and `failures` values remain unchanged. This prefix is not a completed population and supplies no alternative Linux performance headline.

The contiguous archive prefix places the preserved in-flight files at planned attempt **88**; their presence is not a claim that the attempt completed.

[linux-ci run 46283008863](https://github.com/smangano/angaria/actions/runs/46283008863): success.

[native-ci run 46283008784](https://github.com/smangano/angaria/actions/runs/46283008784): success.

[qualification run 46283639457](https://github.com/smangano/angaria/actions/runs/46283639457): success.

[probe run 46277865129](https://github.com/smangano/angaria/actions/runs/46277865129): success.

[probe run 46278717731](https://github.com/smangano/angaria/actions/runs/46278717731): success.

[probe run 46283104845](https://github.com/smangano/angaria/actions/runs/46283104845): success.

Bulky raw data and process logs are retained in the maintainer archive. The restoration catalog records their byte counts and SHA256 hashes. archive publication is a separate step requiring an independent reread; this report generator does not claim to have performed that copy. CI artifacts are temporary transfer storage.
