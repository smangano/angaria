# Hosted-runner measurements

Absolute values are medians of four attempts per revision. Each percentage cell gives the median paired candidate change followed by the median absolute stock-vs-stock change. The stock-vs-stock change indicates ordinary runner variability.

## Linux x86-64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 180.85 → 789.05 | +336.2% / 0.6% | 8.34 → 2.05 | -75.7% / 8.6% | 5.18 → 0.86 | 5,529.36 → 1,267.33 | 16,350.50 → 22,852.50 | — |
| 64 slots, unpaced | None | 1,503.27 → 1,515.02 | +0.3% / 1.0% | 2.78 → 2.36 | -22.2% / 20.5% | 0.39 → 0.39 | 665.19 → 660.00 | 0.00 → 0.00 | — |
| 64 slots, 100k/s | None | 100.00 → 100.00 | -0.0% / 0.0% | 1.27 → 1.29 | +1.8% / 5.4% | 0.38 → 0.39 | 10,000.34 → 10,000.61 | 0.00 → 0.00 | 2.62 → 3.80 |

## Linux ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 150.88 → 881.95 | +483.8% / 0.2% | 7.51 → 2.09 | -72.1% / 0.3% | 6.39 → 0.84 | 6,627.17 → 1,133.82 | 16,291.00 → 18,538.50 | — |
| 64 slots, unpaced | None | 1,898.32 → 1,918.40 | +1.2% / 1.1% | 4.30 → 4.54 | +7.0% / 7.3% | 0.30 → 0.30 | 526.86 → 521.24 | 0.00 → 0.00 | — |
| 64 slots, 100k/s | None | 100.00 → 100.00 | -0.0% / 0.0% | 1.21 → 1.22 | +0.0% / 3.0% | 0.30 → 0.31 | 10,000.52 → 10,000.73 | 0.00 → 0.00 | 1.29 → 1.30 |

## macOS ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 slot, unpaced | None | 35.53 → 131.35 | +288.8% / 29.6% | 108.00 → 20.00 | -84.2% / 46.4% | 7.00 → 1.00 | 11,858.83 → 1,701.63 | 16,184.00 → 27,870.00 | — |
| 64 slots, unpaced | None | 132.48 → 166.86 | +15.5% / 66.4% | 10,011.50 → 10,036.00 | +0.2% / 24.5% | 0.00 → 0.00 | 758.67 → 886.20 | 162.00 → 960.50 | — |
| 64 slots, 100k/s | None | 99.58 → 93.53 | -6.1% / 3.8% | 9,464.50 → 9,786.00 | +4.8% / 5.6% | 0.00 → 0.00 | 3,755.22 → 3,555.91 | 63.00 → 275.00 | 82,031.00 → 70,527.00 |
