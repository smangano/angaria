# Source receive/ACK hot-path optimization qualification

Later evidence: the [reader/progress follow-up](../milestone-5-reader-progress/REPORT.md) measures two further internal optimizations against the optimized head recorded here and retains a separate milestone-4 control. This report remains the historical qualification of `4a80d4f7f591`; its measurements and cost counts are unchanged.

Framework **0.5.2**; measured candidate **`4a80d4f7f5915200c951ea2570fae0e5660cf77c`**. All **919 / 919 planned attempts** completed and were authenticated, including **40 correctness-only smoke attempts**. The planned populations contain **0 recorded failures**. The matched results below keep the two controls separate: the pre-optimization multi-input implementation and milestone 4 integration. No attempt, outlier or unfavorable pair is discarded.

The pre-optimization control is **`251f21735edea5f4e23fd22b23d4e40f8d23e6b7`**, also framework **0.5.2**. The independent milestone 4 control is **`9dd8aadf6100fe395fd13bcaaa34b0c50949e348`**, framework **0.4.43**. All three binaries were built before timing on each host. Same-host adjacent BASE/HEAD pairs use the unchanged historical public ID/send/status workload: 4,096 warmup plus 16,384 measured messages, H=8,192, K=8. The ordinary successful-send and multi-input populations remain separate workloads.

![Linux optimization: all paired throughput and latency changes](optimization-linux-x86_64.png)

## Matched effect of the hot-path optimization

The baseline in this section is the pre-optimization multi-input runtime. Each cell gives the median **[minimum, maximum]** of all six same-round HEAD/BASE percentage changes, followed by the number of worse pairs. Higher throughput and lower latency are favorable. These observed ranges are not confidence intervals. Percentages come from paired ratios, not ratios of unpaired medians. Full absolute ranges and the nanomsg controls remain in the [Linux tables](linux-x86_64/TABLES.md#linux-x86_64before) and [macOS ARM64 tables](macos-m4/TABLES.md#macos-m4before).

| Host | Bytes | Mode | Completed throughput change | Delivery p50 change | Delivery p99 change |
| --- | ---: | --- | --- | --- | --- |
| Linux x86_64 | 64 | None | -0.11% [-30.91, +6.11]; 3/6 worse | -1.42% [-6.51, +38.94]; 2/6 worse | -3.06% [-33.92, +53.67]; 3/6 worse |
| Linux x86_64 | 64 | Required | +7.07% [+5.22, +7.64]; 0/6 worse | -7.73% [-8.91, -7.28]; 0/6 worse | +8.46% [-14.83, +26.57]; 3/6 worse |
| Linux x86_64 | 256 | None | +0.28% [-5.43, +1.24]; 3/6 worse | +0.57% [+0.24, +2.81]; 6/6 worse | -1.37% [-9.99, +41.61]; 3/6 worse |
| Linux x86_64 | 256 | Required | +6.86% [+6.01, +7.68]; 0/6 worse | -7.42% [-7.70, -6.71]; 0/6 worse | -6.03% [-13.80, -2.27]; 0/6 worse |
| Linux x86_64 | 1,024 | None | -0.64% [-1.40, +3.73]; 4/6 worse | -9.41% [-45.59, +56.47]; 2/6 worse | +4.99% [-28.33, +33.59]; 4/6 worse |
| Linux x86_64 | 1,024 | Required | +3.72% [+3.29, +5.21]; 0/6 worse | -4.40% [-5.96, -3.90]; 0/6 worse | -1.33% [-3.92, +6.89]; 1/6 worse |
| macOS ARM64 | 64 | None | +1.43% [-11.09, +10.63]; 3/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +0.00% [-25.00, +50.00]; 1/6 worse |
| macOS ARM64 | 64 | Required | +7.59% [-1.23, +26.30]; 1/6 worse | -20.00% [-30.00, -11.11]; 0/6 worse | +134.62% [-48.28, +218.18]; 4/6 worse |
| macOS ARM64 | 256 | None | +0.58% [-4.48, +11.80]; 2/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +2.50% [-79.17, +300.00]; 3/6 worse |
| macOS ARM64 | 256 | Required | +11.26% [+8.30, +12.05]; 0/6 worse | -8.33% [-8.33, -8.33]; 0/6 worse | -13.89% [-61.54, +5.56]; 1/6 worse |
| macOS ARM64 | 1,024 | None | -7.48% [-14.30, +9.02]; 5/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +0.00% [-18.18, +13.79]; 2/6 worse |
| macOS ARM64 | 1,024 | Required | +5.17% [+0.79, +10.30]; 0/6 worse | -17.50% [-20.00, -10.00]; 0/6 worse | -10.12% [-23.73, -2.13]; 0/6 worse |

Linux x86_64 Required throughput changes at 64/256/1,024 bytes are **+7.07%**, **+6.86%**, **+3.72%**, respectively. These are three separate payload populations; the table retains every paired range and regression.

macOS ARM64 Required throughput changes at 64/256/1,024 bytes are **+7.59%**, **+11.26%**, **+5.17%**, respectively. These are three separate payload populations; the table retains every paired range and regression.

macOS ARM64 tradeoffs remain visible: at 64 bytes, paired delivery p99 changes are **+0.00%** for None and **+134.62%** for Required; 1-KiB None throughput changes by **-7.48%**. Use the absolute microsecond observations as well as percentages when interpreting short macOS ARM64 latency measurements.

## Current absolute one-input observations

The following HEAD values come only from each host’s pre-optimization comparison cohort. Each cell is the median **[minimum, maximum]** of six independent per-run observations. The HEAD samples from the separate milestone 4 control are kept separate in the host tables.

| Host | Bytes | Mode | Completed K messages/s | Delivery p50 µs | Delivery p99 µs |
| --- | ---: | --- | --- | --- | --- |
| Linux x86_64 | 64 | None | 815.40 [562.22, 820.27] | 1.83 [1.75, 2.61] | 6.82 [4.82, 9.09] |
| Linux x86_64 | 64 | Required | 528.82 [516.56, 532.76] | 14.60 [14.51, 14.86] | 34.41 [28.91, 35.14] |
| Linux x86_64 | 256 | None | 626.43 [575.45, 630.52] | 2.88 [2.85, 2.90] | 11.37 [8.78, 19.67] |
| Linux x86_64 | 256 | Required | 441.48 [438.29, 443.69] | 17.70 [17.63, 17.83] | 37.64 [32.33, 39.18] |
| Linux x86_64 | 1,024 | None | 330.22 [327.45, 331.95] | 8.14 [7.19, 8.97] | 30.75 [24.95, 31.72] |
| Linux x86_64 | 1,024 | Required | 275.25 [273.87, 277.41] | 29.41 [29.41, 29.52] | 47.31 [42.61, 51.23] |
| macOS ARM64 | 64 | None | 931.08 [809.81, 1,020.17] | 1.00 [1.00, 1.00] | 5.00 [3.00, 6.00] |
| macOS ARM64 | 64 | Required | 735.48 [702.60, 827.27] | 8.00 [7.00, 8.00] | 34.00 [15.00, 38.00] |
| macOS ARM64 | 256 | None | 636.45 [581.57, 660.14] | 1.00 [1.00, 1.00] | 5.00 [4.00, 28.00] |
| macOS ARM64 | 256 | Required | 559.64 [548.51, 566.23] | 11.00 [11.00, 11.00] | 16.00 [15.00, 19.00] |
| macOS ARM64 | 1,024 | None | 291.65 [270.68, 315.56] | 4.00 [4.00, 4.00] | 30.00 [27.00, 33.00] |
| macOS ARM64 | 1,024 | Required | 296.21 [283.96, 304.38] | 16.50 [16.00, 18.00] | 92.50 [90.00, 111.00] |

## Remaining difference from milestone 4

This independent control uses milestone 4 integration as BASE and the same frozen optimized candidate as HEAD. Its paired percentages measure the remaining one-input difference after the multi-input feature and optimization. Keep these comparisons separate from the optimization effect above; do not subtract percentages across cohorts.

| Host | Bytes | Mode | Completed throughput change | Delivery p50 change | Delivery p99 change |
| --- | ---: | --- | --- | --- | --- |
| Linux x86_64 | 64 | None | -0.23% [-9.10, +1.04]; 4/6 worse | +2.61% [-0.61, +15.03]; 5/6 worse | +19.17% [-9.43, +139.75]; 4/6 worse |
| Linux x86_64 | 64 | Required | -17.44% [-18.11, -10.34]; 6/6 worse | +24.36% [+23.19, +24.87]; 6/6 worse | +24.12% [+15.92, +56.03]; 6/6 worse |
| Linux x86_64 | 256 | None | +0.15% [-6.37, +3.33]; 3/6 worse | +41.30% [+40.78, +46.26]; 6/6 worse | +9.28% [-10.27, +67.56]; 4/6 worse |
| Linux x86_64 | 256 | Required | -15.26% [-18.78, -11.61]; 6/6 worse | +20.69% [+19.09, +21.35]; 6/6 worse | +50.39% [+28.21, +55.63]; 6/6 worse |
| Linux x86_64 | 1,024 | None | -0.24% [-1.17, +0.58]; 4/6 worse | +54.73% [+43.70, +67.48]; 6/6 worse | +13.42% [-21.00, +47.96]; 4/6 worse |
| Linux x86_64 | 1,024 | Required | -8.95% [-9.57, -8.22]; 6/6 worse | +12.12% [+11.67, +13.65]; 6/6 worse | +15.88% [+11.11, +24.44]; 6/6 worse |
| macOS ARM64 | 64 | None | -10.00% [-18.39, +20.30]; 4/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | +8.33% [+0.00, +100.00]; 3/6 worse |
| macOS ARM64 | 64 | Required | -14.33% [-15.37, -6.60]; 6/6 worse | +14.29% [+14.29, +40.00]; 6/6 worse | +543.64% [-52.63, +960.00]; 5/6 worse |
| macOS ARM64 | 256 | None | -3.74% [-11.13, +12.62]; 4/6 worse | +0.00% [+0.00, +0.00]; 0/6 worse | -18.33% [-82.76, +400.00]; 1/6 worse |
| macOS ARM64 | 256 | Required | -4.22% [-7.92, +6.41]; 5/6 worse | +5.00% [-10.00, +10.00]; 3/6 worse | +33.24% [+0.00, +157.14]; 5/6 worse |
| macOS ARM64 | 1,024 | None | -1.27% [-7.06, +5.25]; 3/6 worse | +33.33% [+33.33, +33.33]; 6/6 worse | -4.55% [-12.90, +16.00]; 2/6 worse |
| macOS ARM64 | 1,024 | Required | -5.88% [-19.47, +4.90]; 4/6 worse | +17.14% [-35.71, +112.50]; 4/6 worse | +216.95% [+40.23, +300.00]; 6/6 worse |

Of the twelve separate host/mode/payload populations, **11** retain a negative median paired throughput change against milestone 4 and **10** retain a positive median paired delivery-p99 change. This count classifies the individual comparisons; it does not pool their samples.

## Processing acknowledgment latency

Required mode only. BASE names the indicated control; HEAD is the optimized candidate. Absolute HEAD values show the median **[minimum, maximum]** of the six run-specific quantiles. Change cells retain all six paired percentage changes and the worse-pair counts.

| Control | Host | Bytes | HEAD ACK p50 µs | p50 paired change | HEAD ACK p99 µs | p99 paired change |
| --- | --- | ---: | --- | --- | --- | --- |
| Before optimization | Linux x86_64 | 64 | 15.23 [15.13, 15.48] | -7.88% [-9.07, -7.56]; 0/6 worse | 35.13 [29.58, 36.12] | +8.53% [-15.49, +25.74]; 4/6 worse |
| Before optimization | Linux x86_64 | 256 | 18.63 [18.55, 18.76] | -7.53% [-7.80, -6.82]; 0/6 worse | 38.94 [33.57, 40.22] | -5.93% [-13.57, -2.40]; 0/6 worse |
| Before optimization | Linux x86_64 | 1,024 | 31.53 [31.52, 31.66] | -4.39% [-5.95, -3.94]; 0/6 worse | 49.71 [44.86, 53.45] | -1.61% [-4.03, +5.49]; 1/6 worse |
| Before optimization | macOS ARM64 | 64 | 8.00 [7.00, 9.00] | -15.56% [-30.00, -10.00]; 0/6 worse | 34.00 [15.00, 38.00] | +131.79% [-50.00, +192.31]; 4/6 worse |
| Before optimization | macOS ARM64 | 256 | 11.00 [11.00, 12.00] | -15.38% [-15.38, +0.00]; 0/6 worse | 17.00 [16.00, 20.00] | -10.82% [-60.00, +5.26]; 1/6 worse |
| Before optimization | macOS ARM64 | 1,024 | 18.00 [17.00, 19.00] | -16.23% [-22.73, -13.64]; 0/6 worse | 94.50 [92.00, 112.00] | -10.34% [-23.33, -1.05]; 0/6 worse |
| Milestone 4 | Linux x86_64 | 64 | 15.22 [15.12, 15.31] | +24.29% [+23.04, +24.82]; 6/6 worse | 28.17 [25.93, 34.84] | +24.12% [+15.17, +55.42]; 6/6 worse |
| Milestone 4 | Linux x86_64 | 256 | 18.57 [18.51, 18.65] | +20.34% [+18.86, +20.99]; 6/6 worse | 39.46 [34.24, 40.35] | +49.76% [+26.12, +54.90]; 6/6 worse |
| Milestone 4 | Linux x86_64 | 1,024 | 31.53 [31.47, 31.60] | +11.69% [+11.22, +13.10]; 6/6 worse | 46.72 [43.78, 51.65] | +15.48% [+10.84, +22.46]; 6/6 worse |
| Milestone 4 | macOS ARM64 | 64 | 8.00 [7.00, 8.00] | +0.00% [+0.00, +16.67]; 2/6 worse | 69.00 [9.00, 106.00] | +543.64% [-52.63, +960.00]; 5/6 worse |
| Milestone 4 | macOS ARM64 | 256 | 11.00 [9.00, 12.00] | +0.00% [-18.18, +9.09]; 1/6 worse | 19.00 [15.00, 37.00] | +35.71% [+7.14, +146.67]; 6/6 worse |
| Milestone 4 | macOS ARM64 | 1,024 | 17.50 [11.00, 20.00] | +18.75% [-31.25, +80.00]; 4/6 worse | 112.00 [94.00, 124.00] | +203.18% [+39.33, +281.25]; 6/6 worse |

## HEAD multi-input and ordinary-send coverage

Both Linux x86_64 and native macOS ARM64 retain the complete HEAD Source matrix: **1/2/4/8 inputs**, shared/distinct producer layouts, plain RoundRobin/Strict and None/Required acknowledgment, plus classic nanomsg 1.3.0 PUSH/PULL. Each case uses 64-byte messages, 4,096 live warmup and 16,384 measured messages per input through K=8 Angaria Queues. Three fixed cyclic profile rotations retain run-specific and per-input quantiles. Equal-priority saturated offers do not establish simultaneous readiness, unequal-priority behavior or starvation bounds. The deterministic tests cover the implemented priority/FIFO contracts.

This HEAD coverage supplies current latency and completed-throughput observations. There is **no matched multi-input optimization delta** against the older study’s different host run. Angaria retains replay and Required adds application acknowledgment; nanomsg supplies neither. Buffering and backpressure differ.

| Host | Producer layout | Inputs | RR None K/s | Strict None K/s | RR Required K/s | Strict Required K/s | nanomsg K/s |
| --- | --- | ---: | --- | --- | --- | --- | --- |
| Linux x86_64 | distinct | 1 | 905.53 [892.63, 921.60] | 926.95 [921.83, 928.40] | 542.54 [541.03, 547.10] | 543.96 [542.23, 547.15] | 419.64 [382.13, 430.93] |
| Linux x86_64 | distinct | 2 | 557.94 [556.82, 904.10] | 556.02 [553.25, 894.20] | 293.95 [291.93, 524.57] | 282.32 [272.56, 283.48] | 651.48 [650.47, 659.11] |
| Linux x86_64 | distinct | 4 | 534.08 [533.39, 534.65] | 520.34 [516.83, 524.63] | 283.79 [274.11, 286.46] | 265.05 [262.51, 268.45] | 677.74 [637.29, 732.19] |
| Linux x86_64 | distinct | 8 | 475.95 [474.44, 480.87] | 426.52 [423.35, 442.90] | 261.04 [255.64, 270.71] | 239.91 [238.93, 246.42] | 674.60 [674.08, 699.99] |
| Linux x86_64 | shared | 1 | 919.83 [915.41, 923.63] | 922.13 [908.93, 926.41] | 547.82 [547.74, 551.00] | 544.13 [538.08, 549.55] | 386.38 [313.68, 433.24] |
| Linux x86_64 | shared | 2 | 749.16 [747.43, 754.58] | 742.91 [740.82, 747.10] | 481.56 [473.99, 481.66] | 468.21 [461.58, 468.94] | 405.21 [387.53, 430.37] |
| Linux x86_64 | shared | 4 | 550.53 [547.99, 552.47] | 543.27 [542.49, 544.21] | 382.45 [381.13, 384.59] | 369.60 [368.05, 370.08] | 412.35 [410.15, 437.79] |
| Linux x86_64 | shared | 8 | 352.15 [351.32, 355.52] | 333.81 [332.50, 334.47] | 271.58 [271.26, 272.13] | 252.02 [250.01, 252.58] | 431.43 [406.68, 441.23] |
| macOS ARM64 | distinct | 1 | 1,382.50 [1,311.87, 1,443.02] | 1,347.81 [1,321.72, 1,426.80] | 995.32 [953.06, 1,004.04] | 871.07 [817.52, 1,049.45] | 1,591.45 [1,446.46, 1,611.65] |
| macOS ARM64 | distinct | 2 | 1,958.52 [1,954.32, 2,132.92] | 1,930.37 [1,910.23, 2,101.73] | 1,201.53 [1,126.59, 1,205.59] | 1,090.74 [1,075.63, 1,120.92] | 3,719.41 [3,694.67, 3,888.45] |
| macOS ARM64 | distinct | 4 | 2,158.63 [2,083.55, 2,217.43] | 2,096.82 [2,077.94, 2,104.76] | 1,171.46 [1,029.32, 1,216.72] | 1,134.04 [1,044.32, 1,141.19] | 3,808.68 [3,672.10, 3,814.45] |
| macOS ARM64 | distinct | 8 | 1,768.09 [1,745.60, 1,816.86] | 1,705.07 [1,699.94, 1,728.82] | 959.03 [927.66, 965.29] | 921.37 [912.27, 955.98] | 3,502.45 [3,480.87, 3,515.69] |
| macOS ARM64 | shared | 1 | 1,579.49 [1,471.53, 1,605.80] | 1,568.30 [1,495.44, 1,668.77] | 978.50 [782.16, 1,016.38] | 1,013.42 [984.79, 1,015.62] | 1,462.60 [1,436.44, 1,554.61] |
| macOS ARM64 | shared | 2 | 1,375.30 [1,370.01, 1,446.84] | 1,319.06 [1,308.78, 1,348.37] | 902.50 [877.72, 925.15] | 846.46 [841.65, 876.81] | 1,595.25 [1,584.68, 1,616.90] |
| macOS ARM64 | shared | 4 | 1,201.50 [1,146.90, 1,223.58] | 1,086.22 [1,070.45, 1,096.49] | 733.14 [725.54, 748.42] | 678.45 [673.05, 698.07] | 1,634.52 [1,628.83, 1,648.29] |
| macOS ARM64 | shared | 8 | 906.16 [894.91, 921.07] | 759.99 [744.60, 774.23] | 623.45 [618.78, 634.18] | 536.11 [534.72, 542.08] | 1,715.96 [1,706.84, 1,720.42] |

Source throughput cells retain median **[minimum, maximum]** across three complete attempts. The full [Linux per-input latency and ACK tables](linux-x86_64/TABLES.md#linux-x86_64multi) and [macOS ARM64 per-input tables](macos-m4/TABLES.md#macos-m4multi) preserve every input’s delivery p50/p99 and Required acknowledgment p50/p99 separately. CPU accounting covers each role’s own measured-loop window and excludes post-DONE nanomsg background drain; it does not measure the full transport CPU lifetime.

Linux separately completes the **207-attempt ordinary public-send matrix**, covering saturation, payload sizes, retained history, pacing, credit/backpressure, paused consumers and longer finite streams. [Ordinary-send tables](linux-x86_64/TABLES.md#linux-x86_64ordinary) retain each named workload. This workload performs status lookup only for uncertain sends and remains separate from the historical ID/send/status control. Its different workload is not an implementation speedup claim.

## What changed in the implementation

A normal Required receive-and-ACK pair now loads its Input progress **twice instead of four times** and its Source snapshot **twice instead of three times**. Successful post-commit hint repair reuses the validated committed Input after-state. Interrupted/uncertain operations still settle from authoritative selected progress and repair every dependent hint. ACK and release reuse their already loaded snapshot. The singleton selector now uses a direct scan while retaining descriptor-before-cut ordering, the fixed finite cut across yields, the 32-record budget, candidate reuse and release cursor rewind.

Field encoders write directly into one zero-initialized operation image. Ordinary installation reuses that image’s Source/Input/group/receipt slices; recovery reuses the selected image only after decoding and validating it. This removes repeated field encoding and temporary row copies while keeping all canonical reserved and absent bytes. The full Strict Required receive-and-ACK still copies nominally **1,680 mapped state bytes**, excluding the unchanged selector/applied control publications. The two commit operations, copied mapped ranges, native/connection format **4.0**, Source progress format **2.0**, synchronization protocol **2**, partial-write checkpoints and terminal-generation guarantees are unchanged. Public ownership, replay, release and optional acknowledgment semantics are preserved; the Session remains outside normal messaging.

The matched measurements quantify end-to-end effects of this combined change. They do not isolate cache misses, cache contention, physical I/O or any causal share of the result. No new cache/I/O mechanism, power-loss guarantee or synchronous per-message disk flush is implied. Wider policy/loss work remains in milestone 5; waiting/notification remains milestone 7.

## Complete tables and plots

[Linux tables](linux-x86_64/TABLES.md) · [macOS ARM64 tables](macos-m4/TABLES.md) · [Linux ARM64 smoke](linux-arm64-smoke/TABLES.md) · [macOS ARM64 smoke](macos-arm64-smoke/TABLES.md)

![Linux matched pre-optimization control, 64 bytes](linux-x86_64/before/latency-throughput-saturation-64.png)

![macOS ARM64 matched pre-optimization control, 64 bytes](macos-m4/before/latency-throughput-saturation-64.png)

**linux-x86_64/before**: [latency-throughput-saturation-64](linux-x86_64/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/before/latency-throughput-saturation-1024.png)

**linux-x86_64/milestone4**: [latency-throughput-saturation-64](linux-x86_64/milestone4/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](linux-x86_64/milestone4/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](linux-x86_64/milestone4/latency-throughput-saturation-1024.png)

**linux-x86_64/ordinary**: [latency-throughput](linux-x86_64/ordinary/latency-throughput.png) · [history-sensitivity](linux-x86_64/ordinary/history-sensitivity.png) · [offered-load](linux-x86_64/ordinary/offered-load.png) · [backpressure](linux-x86_64/ordinary/backpressure.png) · [cpu-faults](linux-x86_64/ordinary/cpu-faults.png) · [long-stream](linux-x86_64/ordinary/long-stream.png)

**linux-x86_64/multi**: [distinct-aggregate_completed_per_second](linux-x86_64/multi/distinct-aggregate_completed_per_second.png) · [distinct-delivery_p50_us](linux-x86_64/multi/distinct-delivery_p50_us.png) · [distinct-delivery_p99_us](linux-x86_64/multi/distinct-delivery_p99_us.png) · [shared-aggregate_completed_per_second](linux-x86_64/multi/shared-aggregate_completed_per_second.png) · [shared-delivery_p50_us](linux-x86_64/multi/shared-delivery_p50_us.png) · [shared-delivery_p99_us](linux-x86_64/multi/shared-delivery_p99_us.png)

**macos-m4/before**: [latency-throughput-saturation-64](macos-m4/before/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](macos-m4/before/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](macos-m4/before/latency-throughput-saturation-1024.png)

**macos-m4/milestone4**: [latency-throughput-saturation-64](macos-m4/milestone4/latency-throughput-saturation-64.png) · [latency-throughput-saturation-256](macos-m4/milestone4/latency-throughput-saturation-256.png) · [latency-throughput-saturation-1024](macos-m4/milestone4/latency-throughput-saturation-1024.png)

**macos-m4/multi**: [distinct-aggregate_completed_per_second](macos-m4/multi/distinct-aggregate_completed_per_second.png) · [distinct-delivery_p50_us](macos-m4/multi/distinct-delivery_p50_us.png) · [distinct-delivery_p99_us](macos-m4/multi/distinct-delivery_p99_us.png) · [shared-aggregate_completed_per_second](macos-m4/multi/shared-aggregate_completed_per_second.png) · [shared-delivery_p50_us](macos-m4/multi/shared-delivery_p50_us.png) · [shared-delivery_p99_us](macos-m4/multi/shared-delivery_p99_us.png)

## Verification and permanent retention

The [frozen plan](README.md), [complete transferred-evidence audit](checks/transferred-evidence-audit.json), original manifests and source/build/dependency hashes identify all **919 authenticated planned attempts**. The audit checks each original raw archive’s transferred SHA256 and regenerated compact tables after successful raw reconstruction on the collection hosts. The [local reconstruction proof](checks/local-reconstruction.json) records the three macOS ARM64 reconstruction commands, their outcomes and hashed logs. The two short hosted native smokes provide correctness coverage and no latency-tail claim.

The audit also preserves **0 separately identified failed/incomplete extra cohorts**, **0 indexed extra raw archives**, and **0 extra failure records**. These additional retained attempts are outside the frozen 919-attempt headline population and supply no completed-population performance claim.

[Measured Linux CI](https://github.com/smangano/angaria/actions/runs/46240038877), [measured native Linux/macOS ARM64 CI](https://github.com/smangano/angaria/actions/runs/46240038810) and [measured performance qualification](https://github.com/smangano/angaria/actions/runs/46240064199) passed for the frozen implementation. Focused checks cover canonical operation images, partial recovery, ownership, stale tokens, singleton finite-cut continuation and allocation/native-operation/Session-gate hot-path costs. Standard supported-profile CI is repeated for the final documentation/evidence commit; the PR records that exact head and result. No hosted wall-clock timing threshold gates correctness.

Bulky raw attempts, binary samples and process/control logs belong in the private maintainer archive. The [restoration catalog](archive-catalog.json) identifies each omitted payload and its byte count/SHA256; the [archive restoration guide](../README.md#restore-archived-evidence) describes restoration without overwriting maintained reports. Permanent archive publication requires an independent reread and SHA256 verification of every archive payload. Check the catalog/index for that completed verification; this report generator does not itself claim to have archived or reread the archive. CI artifacts supply temporary transfer storage and are not permanent retention.

After restoring the catalog-listed payloads into their original layout, reconstruct with the frozen source/collector version:

```sh
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-5-source-hot-path/linux-x86_64/before
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-5-source-hot-path/linux-x86_64/milestone4
python3 -B benchmarks/run_end_to_end.py verify benchmarks/results/milestone-5-source-hot-path/linux-x86_64/ordinary
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-source-hot-path/linux-x86_64/multi
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-5-source-hot-path/macos-m4/before
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-5-source-hot-path/macos-m4/milestone4
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-source-hot-path/macos-m4/multi
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-source-hot-path/linux-arm64-smoke/multi
python3 -B benchmarks/source_selection_study.py verify benchmarks/results/milestone-5-source-hot-path/macos-arm64-smoke/multi
```
