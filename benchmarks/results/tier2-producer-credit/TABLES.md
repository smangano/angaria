# Hosted-runner measurements

Absolute values are medians of four attempts per revision. Each percentage cell gives the median paired candidate change followed by the median absolute stock-vs-stock change. The stock-vs-stock change indicates ordinary runner variability.

## Linux x86-64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 578.58 → 572.42 | -1.0% / 0.4% | 4.75 → 4.80 | +1.1% / 1.4% | 1.40 → 1.39 | 1,728.15 → 1,746.73 | 16,385.50 → 16,792.00 | — |
| 64 slots, unpaced | None | 1,431.07 → 1,377.74 | -3.7% / 1.5% | 53.08 → 55.10 | +6.8% / 10.3% | 0.37 → 0.34 | 697.81 → 724.37 | 463.50 → 1,104.00 | — |
| 64 slots, 100k/s | None | 100.00 → 100.00 | +0.0% / 0.0% | 3.78 → 3.81 | +0.3% / 1.3% | 0.44 → 0.41 | 9,999.48 → 9,999.51 | 0.00 → 0.00 | 7.70 → 9.35 |
| 1 slot, unpaced | Required | 524.19 → 514.69 | -1.5% / 2.5% | 5.90 → 5.87 | +0.8% / 7.0% | 1.41 → 1.40 | 1,907.53 → 1,942.69 | 19,513.50 → 20,258.50 | — |
| 64 slots, unpaced | Required | 862.75 → 854.99 | -0.9% / 0.4% | 103.64 → 103.42 | +0.5% / 3.4% | 0.37 → 0.38 | 1,155.70 → 1,165.74 | 8,179.00 → 8,289.50 | — |
| 64 slots, 100k/s | Required | 100.00 → 100.00 | -0.0% / 0.0% | 4.89 → 4.92 | +0.0% / 7.1% | 0.44 → 0.40 | 9,999.97 → 9,999.57 | 0.00 → 0.00 | 8.76 → 10.11 |

## Linux ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 626.86 → 634.56 | +1.5% / 1.4% | 4.25 → 4.14 | -3.5% / 2.5% | 1.16 → 1.14 | 1,594.97 → 1,575.68 | 20,571.50 → 20,627.50 | — |
| 64 slots, unpaced | None | 1,286.29 → 1,270.69 | -1.4% / 1.5% | 53.26 → 58.19 | +11.3% / 7.6% | 0.48 → 0.46 | 776.67 → 785.03 | 327.00 → 863.00 | — |
| 64 slots, 100k/s | None | 100.00 → 100.00 | -0.0% / 0.0% | 3.61 → 3.66 | +1.4% / 2.3% | 0.55 → 0.51 | 9,998.32 → 9,998.69 | 0.00 → 0.00 | 4.41 → 5.06 |
| 1 slot, unpaced | Required | 601.01 → 596.48 | -0.7% / 1.1% | 6.33 → 6.23 | -1.7% / 2.5% | 1.17 → 1.16 | 1,663.82 → 1,671.69 | 22,468.00 → 22,555.50 | — |
| 64 slots, unpaced | Required | 737.21 → 745.88 | +1.5% / 2.3% | 127.44 → 125.06 | -2.9% / 2.9% | 1.09 → 1.06 | 1,352.45 → 1,336.52 | 15,098.50 → 15,306.00 | — |
| 64 slots, 100k/s | Required | 100.00 → 100.00 | -0.0% / 0.0% | 5.15 → 5.02 | -8.4% / 8.0% | 0.55 → 0.51 | 9,999.05 → 9,998.63 | 0.00 → 0.00 | 10.61 → 9.14 |

## macOS ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 152.61 → 97.01 | -19.1% / 65.4% | 43.50 → 67.50 | +17.3% / 12.6% | 1.00 → 1.00 | 2,687.71 → 2,792.91 | 27,039.50 → 27,094.00 | — |
| 64 slots, unpaced | None | 117.31 → 86.00 | -4.2% / 87.7% | 10,120.00 → 6,227.00 | -3.1% / 4.6% | 0.50 → 0.50 | 1,167.60 → 1,426.64 | 2,383.00 → 2,292.50 | — |
| 64 slots, 100k/s | None | 88.31 → 66.95 | -7.9% / 16.5% | 9,676.50 → 9,628.00 | -2.6% / 9.4% | 1.00 → 1.00 | 2,773.13 → 2,146.45 | 3,559.50 → 3,844.50 | 91,397.50 → 135,267.50 |
| 1 slot, unpaced | Required | 37.43 → 76.59 | +98.3% / 9.3% | 164.50 → 70.50 | -62.1% / 42.9% | 2.50 → 2.00 | 4,829.44 → 4,220.43 | 44,631.00 → 37,744.50 | — |
| 64 slots, unpaced | Required | 88.17 → 173.52 | +62.1% / 17.1% | 9,911.50 → 1,461.00 | -85.1% / 25.6% | 1.00 → 1.00 | 2,407.35 → 2,263.09 | 18,782.50 → 26,992.50 | — |
| 64 slots, 100k/s | Required | 99.75 → 88.68 | -11.2% / 28.4% | 8,526.00 → 9,990.00 | +44.4% / 46.0% | 1.00 → 1.00 | 2,808.59 → 2,596.65 | 20,515.50 → 30,527.00 | 96,369.50 → 119,306.50 |
