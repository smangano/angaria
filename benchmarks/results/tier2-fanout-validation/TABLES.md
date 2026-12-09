# Hosted-runner measurements

Absolute values are medians of four attempts per revision. Each percentage cell gives the median paired candidate change followed by the median absolute stock-vs-stock change. The stock-vs-stock change indicates ordinary runner variability.

## Linux x86-64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 destination | None | 1,239.37 → 1,227.97 | -0.9% / 1.4% | 8.95 → 9.76 | +9.0% / 11.7% | 0.38 → 0.38 | 798.03 → 808.96 | 535.00 → 851.00 | — |
| 1 destination | Required | 849.37 → 840.81 | -1.0% / 0.7% | 18.82 → 20.63 | +6.0% / 1.6% | 0.38 → 0.37 | 1,170.72 → 1,182.74 | 17,494.50 → 18,509.00 | — |
| 2 destinations | None | 793.60 → 840.95 | +5.9% / 0.5% | 7.21 → 8.39 | +16.4% / 17.3% | 0.74 → 0.67 | 1,254.76 → 1,183.11 | 89.50 → 116.50 | — |
| 2 destinations | Required | 625.38 → 652.76 | +4.8% / 2.7% | 25.00 → 23.50 | -6.4% / 3.6% | 0.71 → 0.67 | 1,592.62 → 1,526.21 | 9,552.50 → 9,415.50 | — |
| 4 destinations | None | 347.99 → 365.59 | +5.1% / 8.1% | 40.62 → 37.99 | -6.5% / 10.0% | 0.85 → 0.79 | 1,609.53 → 1,509.22 | 2,070.50 → 2,055.00 | — |
| 4 destinations | Required | 283.08 → 272.60 | -2.7% / 3.5% | 49.78 → 55.62 | +12.5% / 4.1% | 0.88 → 0.81 | 2,359.65 → 3,633.70 | 23,032.50 → 61,385.50 | — |
| 8 destinations | None | 204.76 → 192.82 | -3.3% / 13.7% | 74.58 → 69.09 | +0.5% / 15.6% | 1.19 → 1.18 | 2,327.09 → 2,345.55 | 5,538.50 → 5,995.50 | — |
| 8 destinations | Required | 133.11 → 156.27 | +15.2% / 22.7% | 111.42 → 91.73 | -10.0% / 19.8% | 1.19 → 1.20 | 2,515.69 → 3,010.59 | 7,569.00 → 13,913.50 | — |

## Linux ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 destination | None | 1,091.75 → 1,076.12 | -1.4% / 5.8% | 7.79 → 10.29 | +31.5% / 2.7% | 0.45 → 0.42 | 899.32 → 887.85 | 234.00 → 748.00 | — |
| 1 destination | Required | 719.91 → 712.01 | -1.1% / 3.3% | 20.25 → 21.49 | -0.3% / 5.7% | 0.41 → 0.44 | 1,384.98 → 1,388.92 | 13,668.00 → 13,679.00 | — |
| 2 destinations | None | 893.58 → 908.71 | +2.9% / 1.4% | 8.32 → 9.34 | +11.2% / 5.2% | 0.63 → 0.61 | 1,092.80 → 1,095.98 | 210.00 → 805.00 | — |
| 2 destinations | Required | 647.31 → 668.97 | +3.5% / 1.7% | 27.51 → 30.25 | +9.9% / 10.9% | 0.66 → 0.63 | 1,508.58 → 1,472.05 | 9,389.00 → 9,448.50 | — |
| 4 destinations | None | 338.75 → 267.14 | -22.1% / 27.7% | 39.26 → 53.26 | +35.6% / 26.9% | 1.09 → 1.02 | 2,796.14 → 2,057.62 | 27,642.00 → 2,060.00 | — |
| 4 destinations | Required | 224.01 → 240.69 | +9.5% / 10.2% | 65.55 → 61.75 | -5.5% / 1.8% | 1.01 → 0.92 | 4,272.58 → 4,059.54 | 63,725.00 → 61,384.50 | — |
| 8 destinations | None | 113.52 → 129.22 | +17.2% / 2.1% | 121.00 → 103.37 | -12.1% / 5.7% | 1.80 → 1.74 | 3,835.05 → 3,226.93 | 8,338.00 → 3,043.00 | — |
| 8 destinations | Required | 88.66 → 92.92 | +3.1% / 2.9% | 160.98 → 157.61 | -3.1% / 7.9% | 1.85 → 1.64 | 4,248.14 → 2,982.82 | 9,765.50 → 2,226.50 | — |

## macOS ARM64

| Workload | Acknowledgment | Completed logical publications/s, thousands | Paired change / control | Delivery p99 (µs) | Paired change / control | Producer send p50 (µs) | Producer CPU ns/publication | QueueFull retries/attempt | Scheduled delivery p99 (µs) |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|
| 1 destination | None | 114.63 → 90.96 | -10.2% / 44.9% | 65.50 → 156.00 | +167.3% / 45.1% | 1.00 → 0.50 | 2,136.38 → 2,714.11 | 8,544.50 → 16,265.50 | — |
| 1 destination | Required | 130.66 → 86.96 | -34.2% / 23.8% | 118.50 → 139.50 | +27.2% / 51.7% | 1.00 → 0.50 | 2,601.93 → 3,288.54 | 18,672.50 → 35,330.50 | — |
| 2 destinations | None | 124.95 → 116.92 | -1.5% / 25.2% | 136.00 → 81.00 | -29.2% / 400.3% | 1.00 → 0.50 | 2,356.02 → 1,968.75 | 8,591.00 → 4,929.50 | — |
| 2 destinations | Required | 29.71 → 118.60 | +224.9% / 80.9% | 1,739.00 → 176.50 | -87.6% / 171.6% | 1.00 → 0.50 | 4,340.03 → 2,482.85 | 43,275.50 → 11,118.50 | — |
| 4 destinations | None | 50.58 → 71.25 | +38.5% / 66.3% | 5,039.50 → 313.50 | -24.1% / 93.3% | 1.00 → 1.00 | 3,862.00 → 2,785.71 | 9,159.50 → 2,795.50 | — |
| 4 destinations | Required | 65.89 → 22.11 | -66.7% / 18.0% | 314.00 → 6,515.50 | +1805.9% / 19.9% | 1.00 → 1.00 | 2,791.93 → 2,998.11 | 6,551.50 → 5,443.00 | — |
| 8 destinations | None | 30.69 → 36.65 | +44.2% / 70.1% | 5,272.50 → 925.00 | -58.5% / 99.9% | 1.00 → 1.00 | 4,370.57 → 3,236.57 | 6,817.50 → 4,537.00 | — |
| 8 destinations | Required | 15.42 → 18.59 | +32.5% / 44.2% | 7,119.00 → 7,912.00 | -21.4% / 38.2% | 1.00 → 1.00 | 4,182.71 → 3,228.06 | 4,852.00 → 4,750.50 | — |
