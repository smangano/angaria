## linux-x86-64-2 · AMD EPYC 9V74 80-Core Processor

6 matched rounds per cell. Producer and consumer CPUs 1, 3. baseline `2afd9c784a1f` · wide `fd01a1c93aa0` · compact `5b8955e6cdb4`.

Baseline values are medians. Deltas are medians of within-round changes from baseline.

| Format | Payload (B) | Queue credits | Ack | Baseline throughput (k msg/s) | Wide throughput Δ | Compact throughput Δ | Baseline delivery p99 (µs) | Wide p99 Δ | Compact p99 Δ |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 1457.95 | -1.1% | +1.9% | 8.01 | +3.7% | -2.6% |
| FIX | 72 | 8 | Required | 869.24 | -0.1% | +0.5% | 20.62 | -3.5% | +4.5% |
| FIX | 72 | 64 | None | 1620.72 | -1.6% | +1.9% | 47.59 | -2.1% | -3.6% |
| FIX | 72 | 64 | Required | 908.94 | -0.6% | -0.5% | 94.06 | +2.0% | +0.8% |
| FIX | 1024 | 8 | None | 895.07 | -17.0% | +1.8% | 23.97 | +0.1% | -9.3% |
| FIX | 1024 | 8 | Required | 637.79 | -12.7% | -0.4% | 30.20 | +7.0% | +2.5% |
| FIX | 1024 | 64 | None | 1076.45 | -22.1% | +0.4% | 69.40 | +35.5% | -1.1% |
| FIX | 1024 | 64 | Required | 712.97 | -15.8% | +0.1% | 114.20 | +18.8% | -1.7% |
| JSON | 72 | 8 | None | 1459.53 | -0.4% | +2.6% | 7.98 | +1.1% | -3.7% |
| JSON | 72 | 8 | Required | 871.51 | -1.1% | +0.4% | 19.81 | -0.3% | +19.4% |
| JSON | 72 | 64 | None | 1609.07 | -1.3% | +2.1% | 47.03 | -1.6% | -3.9% |
| JSON | 72 | 64 | Required | 913.72 | -0.1% | +0.4% | 96.24 | +0.4% | -2.7% |
| JSON | 1024 | 8 | None | 897.22 | -17.7% | +1.3% | 21.67 | +13.6% | -9.0% |
| JSON | 1024 | 8 | Required | 633.31 | -12.7% | +0.6% | 30.22 | +3.4% | -0.3% |
| JSON | 1024 | 64 | None | 1085.15 | -22.1% | +1.2% | 64.76 | +34.6% | -4.3% |
| JSON | 1024 | 64 | Required | 711.84 | -15.2% | +0.1% | 113.04 | +13.6% | +0.5% |

### Consumer CPU cost

CPU time covers the measured receive phase, including acknowledgment in Required mode.

| Format | Payload (B) | Queue credits | Ack | Baseline consumer CPU (ns/msg) | Wide CPU Δ | Compact CPU Δ |
| --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 673.7 | +1.0% | -1.8% |
| FIX | 72 | 8 | Required | 1136.2 | +0.2% | -0.6% |
| FIX | 72 | 64 | None | 604.7 | +1.6% | -1.7% |
| FIX | 72 | 64 | Required | 1086.9 | +0.7% | +0.6% |
| FIX | 1024 | 8 | None | 1104.0 | +20.7% | -2.0% |
| FIX | 1024 | 8 | Required | 1556.5 | +14.6% | +0.5% |
| FIX | 1024 | 64 | None | 916.5 | +28.4% | -0.7% |
| FIX | 1024 | 64 | Required | 1390.5 | +18.9% | -0.0% |
| JSON | 72 | 8 | None | 671.3 | +0.6% | -2.5% |
| JSON | 72 | 8 | Required | 1134.2 | +1.1% | -0.2% |
| JSON | 72 | 64 | None | 608.8 | +1.3% | -1.7% |
| JSON | 72 | 64 | Required | 1082.9 | +0.1% | -0.5% |
| JSON | 1024 | 8 | None | 1103.8 | +21.6% | -1.4% |
| JSON | 1024 | 8 | Required | 1565.1 | +14.7% | -0.5% |
| JSON | 1024 | 64 | None | 910.2 | +28.6% | -1.3% |
| JSON | 1024 | 64 | Required | 1391.5 | +18.2% | -0.0% |

### GCC code and layout

Instruction counts describe linked code size. They do not measure retired instructions.

| Revision | Publication view (B) | View alignment (B) | destination_at text (B) | destination_at static instructions |
| --- | --- | --- | --- | --- |
| Baseline | 304 | 8 | 129 | 30 |
| Wide | 328 | 8 | 192 | 45 |
| Compact | 304 | 8 | 236 | 51 |

![Paired timing changes on linux-x86-64-2](linux-x86-64-2-variants.svg)

## linux-x86-64-3 · AMD EPYC 9V74 80-Core Processor

6 matched rounds per cell. Producer and consumer CPUs 1, 3. baseline `2afd9c784a1f` · wide `fd01a1c93aa0` · compact `5b8955e6cdb4`.

Baseline values are medians. Deltas are medians of within-round changes from baseline.

| Format | Payload (B) | Queue credits | Ack | Baseline throughput (k msg/s) | Wide throughput Δ | Compact throughput Δ | Baseline delivery p99 (µs) | Wide p99 Δ | Compact p99 Δ |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 1169.91 | -0.9% | +0.4% | 10.02 | +0.4% | +3.5% |
| FIX | 72 | 8 | Required | 684.78 | -0.8% | -0.4% | 25.76 | -4.8% | -0.4% |
| FIX | 72 | 64 | None | 1273.28 | -0.4% | +0.8% | 61.20 | -2.5% | -3.8% |
| FIX | 72 | 64 | Required | 713.64 | -0.4% | -2.0% | 118.97 | +2.1% | +2.4% |
| FIX | 1024 | 8 | None | 709.64 | -17.9% | +1.4% | 27.22 | +14.8% | +2.2% |
| FIX | 1024 | 8 | Required | 505.62 | -13.1% | -0.2% | 36.01 | +5.0% | -1.1% |
| FIX | 1024 | 64 | None | 855.81 | -22.8% | +1.0% | 83.19 | +38.0% | +1.0% |
| FIX | 1024 | 64 | Required | 555.66 | -15.6% | -0.5% | 147.38 | +13.9% | -1.6% |
| JSON | 72 | 8 | None | 1167.41 | -1.4% | +1.1% | 11.71 | +0.1% | -2.8% |
| JSON | 72 | 8 | Required | 683.55 | -1.2% | +0.2% | 25.12 | +3.1% | +7.8% |
| JSON | 72 | 64 | None | 1275.81 | -0.8% | +0.5% | 59.32 | +1.4% | -2.0% |
| JSON | 72 | 64 | Required | 715.93 | -0.5% | -1.5% | 117.63 | +1.5% | +3.1% |
| JSON | 1024 | 8 | None | 719.66 | -18.4% | +0.7% | 26.89 | +8.4% | +2.3% |
| JSON | 1024 | 8 | Required | 504.54 | -13.9% | +0.0% | 36.49 | +3.7% | +0.0% |
| JSON | 1024 | 64 | None | 857.78 | -23.0% | +0.0% | 84.50 | +44.3% | -0.5% |
| JSON | 1024 | 64 | Required | 555.99 | -16.1% | -1.7% | 146.85 | +27.6% | +3.1% |

### Consumer CPU cost

CPU time covers the measured receive phase, including acknowledgment in Required mode.

| Format | Payload (B) | Queue credits | Ack | Baseline consumer CPU (ns/msg) | Wide CPU Δ | Compact CPU Δ |
| --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 842.5 | +0.9% | -0.5% |
| FIX | 72 | 8 | Required | 1448.2 | +0.6% | +0.2% |
| FIX | 72 | 64 | None | 772.8 | +0.3% | -0.9% |
| FIX | 72 | 64 | Required | 1386.6 | +0.6% | +2.3% |
| FIX | 1024 | 8 | None | 1393.8 | +22.2% | -1.3% |
| FIX | 1024 | 8 | Required | 1964.3 | +15.1% | +0.3% |
| FIX | 1024 | 64 | None | 1155.2 | +29.6% | -1.1% |
| FIX | 1024 | 64 | Required | 1785.6 | +18.7% | +0.5% |
| JSON | 72 | 8 | None | 843.4 | +1.4% | -0.9% |
| JSON | 72 | 8 | Required | 1450.5 | +1.2% | -0.1% |
| JSON | 72 | 64 | None | 772.8 | +0.6% | -0.6% |
| JSON | 72 | 64 | Required | 1384.5 | +0.5% | +1.4% |
| JSON | 1024 | 8 | None | 1377.1 | +22.6% | -0.8% |
| JSON | 1024 | 8 | Required | 1968.9 | +16.1% | +0.1% |
| JSON | 1024 | 64 | None | 1154.5 | +30.1% | -0.1% |
| JSON | 1024 | 64 | Required | 1785.8 | +19.2% | +1.7% |

### GCC code and layout

Instruction counts describe linked code size. They do not measure retired instructions.

| Revision | Publication view (B) | View alignment (B) | destination_at text (B) | destination_at static instructions |
| --- | --- | --- | --- | --- |
| Baseline | 304 | 8 | 129 | 30 |
| Wide | 328 | 8 | 192 | 45 |
| Compact | 304 | 8 | 236 | 51 |

![Paired timing changes on linux-x86-64-3](linux-x86-64-3-variants.svg)

## linux-x86-64-4 · AMD EPYC 9V74 80-Core Processor

6 matched rounds per cell. Producer and consumer CPUs 1, 3. baseline `2afd9c784a1f` · wide `fd01a1c93aa0` · compact `5b8955e6cdb4`.

Baseline values are medians. Deltas are medians of within-round changes from baseline.

| Format | Payload (B) | Queue credits | Ack | Baseline throughput (k msg/s) | Wide throughput Δ | Compact throughput Δ | Baseline delivery p99 (µs) | Wide p99 Δ | Compact p99 Δ |
| --- | --- | --- | --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 1455.01 | -1.3% | +1.2% | 8.42 | -1.4% | -4.1% |
| FIX | 72 | 8 | Required | 866.56 | -0.5% | +0.2% | 20.56 | +0.9% | -4.4% |
| FIX | 72 | 64 | None | 1593.42 | -0.9% | +1.9% | 46.80 | +2.7% | +0.2% |
| FIX | 72 | 64 | Required | 906.54 | -0.4% | -0.4% | 93.18 | +1.1% | +5.5% |
| FIX | 1024 | 8 | None | 892.06 | -17.9% | -0.5% | 22.98 | +2.6% | +3.1% |
| FIX | 1024 | 8 | Required | 633.80 | -13.5% | +0.0% | 30.59 | +1.6% | +2.9% |
| FIX | 1024 | 64 | None | 1071.59 | -21.6% | +2.4% | 74.47 | +20.2% | -14.2% |
| FIX | 1024 | 64 | Required | 702.21 | -14.8% | -0.3% | 117.99 | +17.3% | -1.3% |
| JSON | 72 | 8 | None | 1459.29 | -1.5% | +0.4% | 8.11 | +4.6% | -1.3% |
| JSON | 72 | 8 | Required | 860.32 | +0.1% | -0.5% | 22.15 | -5.4% | -6.2% |
| JSON | 72 | 64 | None | 1615.51 | -2.4% | +1.2% | 45.90 | +4.4% | +0.3% |
| JSON | 72 | 64 | Required | 903.73 | -1.6% | -0.6% | 96.01 | +3.4% | +2.6% |
| JSON | 1024 | 8 | None | 893.42 | -18.4% | +1.0% | 23.10 | +8.8% | +1.2% |
| JSON | 1024 | 8 | Required | 629.86 | -13.1% | +0.8% | 31.15 | +3.5% | -0.5% |
| JSON | 1024 | 64 | None | 1080.99 | -22.4% | -0.4% | 64.65 | +37.9% | +2.7% |
| JSON | 1024 | 64 | Required | 707.04 | -15.2% | -0.3% | 114.39 | +15.3% | +1.3% |

### Consumer CPU cost

CPU time covers the measured receive phase, including acknowledgment in Required mode.

| Format | Payload (B) | Queue credits | Ack | Baseline consumer CPU (ns/msg) | Wide CPU Δ | Compact CPU Δ |
| --- | --- | --- | --- | --- | --- | --- |
| FIX | 72 | 8 | None | 673.0 | +1.4% | -1.1% |
| FIX | 72 | 8 | Required | 1140.4 | +0.7% | -0.1% |
| FIX | 72 | 64 | None | 613.7 | +1.3% | -2.0% |
| FIX | 72 | 64 | Required | 1090.8 | +0.5% | +0.3% |
| FIX | 1024 | 8 | None | 1107.9 | +22.2% | +0.5% |
| FIX | 1024 | 8 | Required | 1565.9 | +15.9% | +0.1% |
| FIX | 1024 | 64 | None | 919.7 | +28.0% | -2.4% |
| FIX | 1024 | 64 | Required | 1410.9 | +17.7% | +0.3% |
| JSON | 72 | 8 | None | 673.2 | +1.7% | -0.1% |
| JSON | 72 | 8 | Required | 1147.0 | +0.0% | +0.7% |
| JSON | 72 | 64 | None | 608.6 | +1.8% | -1.2% |
| JSON | 72 | 64 | Required | 1094.4 | +1.6% | +0.5% |
| JSON | 1024 | 8 | None | 1106.8 | +23.0% | -0.8% |
| JSON | 1024 | 8 | Required | 1574.3 | +15.2% | -0.7% |
| JSON | 1024 | 64 | None | 912.0 | +29.2% | +0.4% |
| JSON | 1024 | 64 | Required | 1400.2 | +18.0% | +0.4% |

### GCC code and layout

Instruction counts describe linked code size. They do not measure retired instructions.

| Revision | Publication view (B) | View alignment (B) | destination_at text (B) | destination_at static instructions |
| --- | --- | --- | --- | --- |
| Baseline | 304 | 8 | 129 | 30 |
| Wide | 328 | 8 | 192 | 45 |
| Compact | 304 | 8 | 236 | 51 |

![Paired timing changes on linux-x86-64-4](linux-x86-64-4-variants.svg)
