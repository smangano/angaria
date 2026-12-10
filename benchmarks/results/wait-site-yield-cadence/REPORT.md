# Yield cadence across Queue wait sites

[Findings](FINDINGS.md) · [All paired metrics and ranges](paired-results.csv) · [Archive and replay](ARCHIVE.md)

All settings use the same opt-in probe binary on each host. Each case varied one yield loop and held the other wait settings fixed. The N = 1 repeat uses the same binary and settings as the N = 1 control. The figure diamonds and other markers show within-round paired medians, with lines spanning the observed pair changes. The tables also show delivery p99 for every case.

In the timed receive charts, primary p99 is first-message delivery p99 for a sparse burst and ordinary delivery p99 for saturation. In the native credit-wait charts, it is the upper bound from observed credit return to send acceptance in the one-credit paced cases and delivery p99 for the saturated case.

## Ephemeral consumer polling

![Ephemeral consumer polling throughput, p99, and CPU](ephemeral-consumer-poll.svg)

| Platform | Workload | Policy | Throughput (kmsg/s) | Throughput change | Delivery p99 (µs) | Primary p99 change (µs) | Active-side CPU change |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | One credit, producer N = 1 | N = 1 | 2,188.1 | +0.00% | 1.00 | +0.00 | +0.00% |
| macOS ARM64 | One credit, producer N = 1 | N = 2 | 2,471.2 | +13.14% | 1.00 | +0.00 | -11.58% |
| macOS ARM64 | One credit, producer N = 1 | N = 3 | 2,391.5 | +8.22% | 1.00 | +0.00 | -7.58% |
| macOS ARM64 | One credit, producer N = 1 | N = 4 | 2,452.9 | +12.73% | 1.00 | +0.00 | -11.21% |
| macOS ARM64 | One credit, producer N = 1 | N = 1 repeat | 2,224.5 | -1.40% | 1.00 | +0.00 | +1.48% |
| macOS ARM64 | One credit, producer N = 4 | N = 1 | 2,540.9 | +0.00% | 1.00 | +0.00 | +0.00% |
| macOS ARM64 | One credit, producer N = 4 | N = 2 | 2,453.6 | -3.47% | 1.00 | +0.00 | +3.61% |
| macOS ARM64 | One credit, producer N = 4 | N = 3 | 2,450.6 | -2.99% | 1.00 | +0.00 | +3.48% |
| macOS ARM64 | One credit, producer N = 4 | N = 4 | 2,476.4 | -2.41% | 1.00 | +0.00 | +2.47% |
| macOS ARM64 | One credit, producer N = 4 | N = 1 repeat | 2,514.8 | -0.22% | 1.00 | +0.00 | +0.22% |
| macOS ARM64 | 64 credits, producer N = 1 | N = 1 | 4,534.7 | +0.00% | 1.00 | +0.00 | +0.00% |
| macOS ARM64 | 64 credits, producer N = 1 | N = 2 | 4,673.1 | +2.38% | 1.00 | +0.00 | -2.32% |
| macOS ARM64 | 64 credits, producer N = 1 | N = 3 | 4,604.8 | +2.27% | 3.00 | +1.00 | -2.24% |
| macOS ARM64 | 64 credits, producer N = 1 | N = 4 | 4,724.3 | +4.18% | 3.00 | +0.00 | -3.80% |
| macOS ARM64 | 64 credits, producer N = 1 | N = 1 repeat | 4,666.5 | +1.96% | 1.00 | +0.00 | -1.93% |
| Linux ARM64 | One credit, producer N = 1 | N = 1 | 826.1 | +0.00% | 2.16 | +0.00 | +0.00% |
| Linux ARM64 | One credit, producer N = 1 | N = 2 | 802.3 | -2.74% | 2.36 | +0.20 | +2.80% |
| Linux ARM64 | One credit, producer N = 1 | N = 3 | 816.3 | -1.27% | 2.20 | +0.04 | +1.28% |
| Linux ARM64 | One credit, producer N = 1 | N = 4 | 801.2 | -3.05% | 2.36 | +0.20 | +3.13% |
| Linux ARM64 | One credit, producer N = 1 | N = 1 repeat | 825.1 | -0.20% | 2.16 | +0.00 | +0.19% |
| Linux ARM64 | One credit, producer N = 4 | N = 1 | 830.4 | +0.00% | 2.12 | +0.00 | +0.00% |
| Linux ARM64 | One credit, producer N = 4 | N = 2 | 835.0 | +0.46% | 2.16 | +0.04 | -0.47% |
| Linux ARM64 | One credit, producer N = 4 | N = 3 | 888.0 | +7.16% | 2.12 | +0.00 | -6.65% |
| Linux ARM64 | One credit, producer N = 4 | N = 4 | 876.0 | +5.57% | 2.08 | -0.04 | -5.27% |
| Linux ARM64 | One credit, producer N = 4 | N = 1 repeat | 828.5 | -0.14% | 2.14 | +0.04 | +0.23% |
| Linux ARM64 | 64 credits, producer N = 1 | N = 1 | 1,567.8 | +0.00% | 2.84 | +0.00 | +0.00% |
| Linux ARM64 | 64 credits, producer N = 1 | N = 2 | 1,568.2 | +0.03% | 3.44 | +0.76 | +0.00% |
| Linux ARM64 | 64 credits, producer N = 1 | N = 3 | 1,561.2 | -0.49% | 2.88 | +0.04 | +0.50% |
| Linux ARM64 | 64 credits, producer N = 1 | N = 4 | 1,563.8 | -0.38% | 3.20 | +0.32 | +0.37% |
| Linux ARM64 | 64 credits, producer N = 1 | N = 1 repeat | 1,568.5 | -0.00% | 3.60 | +0.52 | -0.05% |

## Recorded application retries

![Recorded application retries throughput, p99, and CPU](recorded-send-retry.svg)

| Platform | Workload | Policy | Throughput (kmsg/s) | Throughput change | Delivery p99 (µs) | Primary p99 change (µs) | Active-side CPU change |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Buffered, one credit, None | N = 1 | 1,083.3 | +0.00% | 3.00 | +0.00 | +0.00% |
| macOS ARM64 | Buffered, one credit, None | N = 2 | 1,060.7 | +0.00% | 3.00 | +0.00 | -2.65% |
| macOS ARM64 | Buffered, one credit, None | N = 3 | 1,064.5 | -1.23% | 3.00 | +0.00 | +1.58% |
| macOS ARM64 | Buffered, one credit, None | N = 4 | 1,125.5 | +2.90% | 3.00 | +0.00 | -4.43% |
| macOS ARM64 | Buffered, one credit, None | N = 1 repeat | 1,085.1 | -2.50% | 3.00 | +0.00 | -0.19% |
| macOS ARM64 | Buffered, one credit, Required | N = 1 | 902.4 | +0.00% | 3.00 | +0.00 | +0.00% |
| macOS ARM64 | Buffered, one credit, Required | N = 2 | 901.0 | +2.34% | 3.00 | +0.00 | +2.88% |
| macOS ARM64 | Buffered, one credit, Required | N = 3 | 870.3 | +1.50% | 3.00 | +0.00 | +0.98% |
| macOS ARM64 | Buffered, one credit, Required | N = 4 | 922.9 | +0.91% | 3.00 | +0.00 | +0.13% |
| macOS ARM64 | Buffered, one credit, Required | N = 1 repeat | 953.2 | +2.57% | 3.00 | +0.00 | +1.60% |
| macOS ARM64 | Owning, one credit, None | N = 1 | 910.4 | +0.00% | 3.00 | +0.00 | +0.00% |
| macOS ARM64 | Owning, one credit, None | N = 2 | 956.6 | +4.31% | 3.00 | +0.00 | +3.86% |
| macOS ARM64 | Owning, one credit, None | N = 3 | 1,032.5 | +5.42% | 3.00 | +0.00 | -7.38% |
| macOS ARM64 | Owning, one credit, None | N = 4 | 1,093.9 | +16.69% | 3.00 | +0.00 | -9.54% |
| macOS ARM64 | Owning, one credit, None | N = 1 repeat | 1,047.8 | +6.90% | 3.00 | +0.00 | +0.54% |
| macOS ARM64 | Owning, one credit, Required | N = 1 | 967.0 | +0.00% | 3.00 | +0.00 | +0.00% |
| macOS ARM64 | Owning, one credit, Required | N = 2 | 948.4 | -1.63% | 3.00 | +0.00 | +0.71% |
| macOS ARM64 | Owning, one credit, Required | N = 3 | 960.2 | -0.60% | 3.00 | +0.00 | +0.61% |
| macOS ARM64 | Owning, one credit, Required | N = 4 | 970.3 | +0.84% | 3.00 | +0.00 | +0.31% |
| macOS ARM64 | Owning, one credit, Required | N = 1 repeat | 957.1 | -0.20% | 3.00 | +0.00 | +1.19% |
| macOS ARM64 | Buffered, 64 credits, Required | N = 1 | 1,139.3 | +0.00% | 142.00 | +0.00 | +0.00% |
| macOS ARM64 | Buffered, 64 credits, Required | N = 2 | 1,096.7 | -2.74% | 160.00 | +8.00 | -0.64% |
| macOS ARM64 | Buffered, 64 credits, Required | N = 3 | 1,137.9 | +0.28% | 89.00 | -57.00 | -5.31% |
| macOS ARM64 | Buffered, 64 credits, Required | N = 4 | 1,110.3 | -2.59% | 187.00 | +10.00 | +0.41% |
| macOS ARM64 | Buffered, 64 credits, Required | N = 1 repeat | 1,136.6 | +0.81% | 150.00 | -20.00 | -0.35% |
| Linux ARM64 | Buffered, one credit, None | N = 1 | 510.4 | +0.00% | 6.52 | +0.00 | +0.00% |
| Linux ARM64 | Buffered, one credit, None | N = 2 | 484.8 | -5.03% | 6.44 | -0.08 | +5.29% |
| Linux ARM64 | Buffered, one credit, None | N = 3 | 541.3 | +6.25% | 6.26 | -0.22 | -5.89% |
| Linux ARM64 | Buffered, one credit, None | N = 4 | 571.2 | +12.22% | 6.20 | -0.28 | -10.90% |
| Linux ARM64 | Buffered, one credit, None | N = 1 repeat | 508.4 | -0.35% | 6.54 | +0.00 | +0.35% |
| Linux ARM64 | Buffered, one credit, Required | N = 1 | 407.8 | +0.00% | 9.60 | +0.00 | +0.00% |
| Linux ARM64 | Buffered, one credit, Required | N = 2 | 410.3 | +0.51% | 9.52 | -0.02 | -0.51% |
| Linux ARM64 | Buffered, one credit, Required | N = 3 | 412.7 | +1.20% | 9.48 | -0.08 | -1.18% |
| Linux ARM64 | Buffered, one credit, Required | N = 4 | 411.7 | +0.58% | 9.52 | -0.06 | -0.58% |
| Linux ARM64 | Buffered, one credit, Required | N = 1 repeat | 409.6 | +0.38% | 9.52 | -0.04 | -0.38% |
| Linux ARM64 | Owning, one credit, None | N = 1 | 475.7 | +0.00% | 6.60 | +0.00 | +0.00% |
| Linux ARM64 | Owning, one credit, None | N = 2 | 542.6 | +13.05% | 6.38 | -0.22 | -11.55% |
| Linux ARM64 | Owning, one credit, None | N = 3 | 563.6 | +18.48% | 6.20 | -0.34 | -15.62% |
| Linux ARM64 | Owning, one credit, None | N = 4 | 571.1 | +20.01% | 6.18 | -0.44 | -16.68% |
| Linux ARM64 | Owning, one credit, None | N = 1 repeat | 475.2 | +0.02% | 6.56 | -0.02 | -0.01% |
| Linux ARM64 | Owning, one credit, Required | N = 1 | 407.0 | +0.00% | 9.46 | +0.00 | +0.00% |
| Linux ARM64 | Owning, one credit, Required | N = 2 | 410.1 | +0.91% | 9.48 | +0.00 | -0.91% |
| Linux ARM64 | Owning, one credit, Required | N = 3 | 409.9 | +0.90% | 9.46 | -0.02 | -0.89% |
| Linux ARM64 | Owning, one credit, Required | N = 4 | 410.2 | +0.76% | 9.36 | -0.04 | -0.76% |
| Linux ARM64 | Owning, one credit, Required | N = 1 repeat | 407.8 | +0.25% | 9.48 | -0.02 | -0.24% |
| Linux ARM64 | Buffered, 64 credits, Required | N = 1 | 466.1 | +0.00% | 181.44 | +0.00 | +0.00% |
| Linux ARM64 | Buffered, 64 credits, Required | N = 2 | 465.2 | -0.20% | 184.12 | +2.04 | +0.21% |
| Linux ARM64 | Buffered, 64 credits, Required | N = 3 | 462.7 | -0.50% | 185.80 | +3.44 | +0.50% |
| Linux ARM64 | Buffered, 64 credits, Required | N = 4 | 464.4 | -0.22% | 182.96 | +2.36 | +0.23% |
| Linux ARM64 | Buffered, 64 credits, Required | N = 1 repeat | 464.8 | -0.36% | 182.20 | -0.04 | +0.36% |

## Timed runtime receive

![Timed runtime receive throughput, p99, and CPU](timed-runtime-receive.svg)

| Platform | Workload | Policy | Throughput (kmsg/s) | Throughput change | Delivery p99 (µs) | Primary p99 change (µs) | Active-side CPU change |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Ephemeral, sparse bursts | N = 1 | 16.0 | +0.00% | 8.50 | +0.00 | +0.00% |
| macOS ARM64 | Ephemeral, sparse bursts | N = 2 | 16.0 | +0.00% | 8.00 | -0.50 | +0.11% |
| macOS ARM64 | Ephemeral, sparse bursts | N = 3 | 16.0 | +0.00% | 8.00 | +0.00 | +0.10% |
| macOS ARM64 | Ephemeral, sparse bursts | N = 4 | 16.0 | +0.00% | 7.00 | -0.50 | +0.10% |
| macOS ARM64 | Ephemeral, sparse bursts | N = 1 repeat | 16.0 | +0.00% | 7.50 | -1.00 | +0.11% |
| macOS ARM64 | Recorded None, sparse bursts | N = 1 | 16.0 | +0.00% | 9.50 | +0.00 | +0.00% |
| macOS ARM64 | Recorded None, sparse bursts | N = 2 | 16.0 | +0.00% | 9.50 | -9.50 | +0.02% |
| macOS ARM64 | Recorded None, sparse bursts | N = 3 | 16.0 | -0.00% | 9.00 | -5.50 | +0.05% |
| macOS ARM64 | Recorded None, sparse bursts | N = 4 | 16.0 | +0.00% | 10.00 | -6.50 | +0.08% |
| macOS ARM64 | Recorded None, sparse bursts | N = 1 repeat | 16.0 | +0.00% | 10.50 | -2.00 | -0.03% |
| macOS ARM64 | Recorded Required, sparse bursts | N = 1 | 16.0 | +0.00% | 35.50 | +0.00 | +0.00% |
| macOS ARM64 | Recorded Required, sparse bursts | N = 2 | 16.0 | -0.00% | 12.50 | -3.50 | +0.09% |
| macOS ARM64 | Recorded Required, sparse bursts | N = 3 | 16.0 | -0.00% | 14.00 | -2.00 | +0.14% |
| macOS ARM64 | Recorded Required, sparse bursts | N = 4 | 16.0 | -0.00% | 14.00 | -2.50 | +0.16% |
| macOS ARM64 | Recorded Required, sparse bursts | N = 1 repeat | 16.0 | +0.00% | 38.50 | -1.00 | -0.04% |
| macOS ARM64 | Recorded None, saturation | N = 1 | 1,446.3 | +0.00% | 31.00 | +0.00 | +0.00% |
| macOS ARM64 | Recorded None, saturation | N = 2 | 1,515.9 | +1.29% | 31.00 | +0.00 | -0.98% |
| macOS ARM64 | Recorded None, saturation | N = 3 | 1,462.5 | +0.84% | 31.00 | +0.00 | -0.35% |
| macOS ARM64 | Recorded None, saturation | N = 4 | 1,490.8 | +4.27% | 31.00 | +0.00 | -3.33% |
| macOS ARM64 | Recorded None, saturation | N = 1 repeat | 1,496.3 | +2.35% | 31.00 | +0.00 | -1.55% |
| Linux ARM64 | Ephemeral, sparse bursts | N = 1 | 16.0 | +0.00% | 10.44 | +0.00 | +0.00% |
| Linux ARM64 | Ephemeral, sparse bursts | N = 2 | 16.0 | +0.00% | 7.58 | +0.00 | -0.00% |
| Linux ARM64 | Ephemeral, sparse bursts | N = 3 | 16.0 | +0.00% | 7.54 | -0.22 | -0.00% |
| Linux ARM64 | Ephemeral, sparse bursts | N = 4 | 16.0 | +0.00% | 7.56 | -0.24 | -0.00% |
| Linux ARM64 | Ephemeral, sparse bursts | N = 1 repeat | 16.0 | +0.00% | 7.60 | -0.22 | -0.00% |
| Linux ARM64 | Recorded None, sparse bursts | N = 1 | 16.0 | +0.00% | 16.36 | +0.00 | +0.00% |
| Linux ARM64 | Recorded None, sparse bursts | N = 2 | 16.0 | -0.00% | 15.18 | +2.70 | -0.00% |
| Linux ARM64 | Recorded None, sparse bursts | N = 3 | 16.0 | +0.00% | 14.74 | -2.14 | -0.00% |
| Linux ARM64 | Recorded None, sparse bursts | N = 4 | 16.0 | -0.00% | 17.32 | +6.62 | +0.00% |
| Linux ARM64 | Recorded None, sparse bursts | N = 1 repeat | 16.0 | +0.00% | 16.36 | -2.34 | +0.00% |
| Linux ARM64 | Recorded Required, sparse bursts | N = 1 | 16.0 | +0.00% | 25.68 | +0.00 | +0.00% |
| Linux ARM64 | Recorded Required, sparse bursts | N = 2 | 16.0 | -0.00% | 21.22 | +1.10 | -0.00% |
| Linux ARM64 | Recorded Required, sparse bursts | N = 3 | 16.0 | -0.00% | 22.66 | +0.06 | -0.00% |
| Linux ARM64 | Recorded Required, sparse bursts | N = 4 | 16.0 | -0.00% | 21.04 | +0.16 | -0.00% |
| Linux ARM64 | Recorded Required, sparse bursts | N = 1 repeat | 16.0 | -0.00% | 21.12 | -1.68 | +0.00% |
| Linux ARM64 | Recorded None, saturation | N = 1 | 765.4 | +0.00% | 90.56 | +0.00 | +0.00% |
| Linux ARM64 | Recorded None, saturation | N = 2 | 765.3 | -0.02% | 93.36 | +2.80 | +0.00% |
| Linux ARM64 | Recorded None, saturation | N = 3 | 768.2 | +0.13% | 94.72 | +4.16 | -0.13% |
| Linux ARM64 | Recorded None, saturation | N = 4 | 767.6 | -0.09% | 91.16 | +2.00 | +0.08% |
| Linux ARM64 | Recorded None, saturation | N = 1 repeat | 770.0 | +0.22% | 92.92 | -0.12 | -0.19% |

## Native Spin send_wait

![Native Spin send_wait throughput, p99, and CPU](native-spin-send-wait.svg)

| Platform | Workload | Policy | Throughput (kmsg/s) | Throughput change | Delivery p99 (µs) | Primary p99 change (µs) | Active-side CPU change |
| --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | One credit, paced None | N = 1 | 50.0 | +0.00% | 43.00 | +0.00 | +0.00% |
| macOS ARM64 | One credit, paced None | N = 2 | 50.0 | -0.00% | 43.00 | +0.00 | -0.56% |
| macOS ARM64 | One credit, paced None | N = 3 | 50.0 | +0.00% | 43.00 | +0.00 | -0.24% |
| macOS ARM64 | One credit, paced None | N = 4 | 50.0 | +0.00% | 43.00 | +0.00 | -0.08% |
| macOS ARM64 | One credit, paced None | N = 1 repeat | 50.0 | +0.00% | 43.00 | +0.00 | +0.61% |
| macOS ARM64 | One credit, paced Required | N = 1 | 50.0 | +0.00% | 43.00 | +0.00 | +0.00% |
| macOS ARM64 | One credit, paced Required | N = 2 | 50.0 | +0.00% | 43.00 | +0.00 | +0.16% |
| macOS ARM64 | One credit, paced Required | N = 3 | 50.0 | +0.00% | 43.00 | +0.00 | +0.20% |
| macOS ARM64 | One credit, paced Required | N = 4 | 50.0 | +0.00% | 44.00 | +0.00 | +0.70% |
| macOS ARM64 | One credit, paced Required | N = 1 repeat | 50.0 | +0.00% | 44.00 | +0.00 | -0.64% |
| macOS ARM64 | 64 credits, saturated Required | N = 1 | 1,058.9 | +0.00% | 76.00 | +0.00 | +0.00% |
| macOS ARM64 | 64 credits, saturated Required | N = 2 | 1,044.0 | -3.57% | 76.00 | +2.00 | +3.98% |
| macOS ARM64 | 64 credits, saturated Required | N = 3 | 1,080.0 | -1.35% | 74.00 | -2.00 | +1.37% |
| macOS ARM64 | 64 credits, saturated Required | N = 4 | 975.8 | -6.37% | 89.00 | +3.00 | +1.28% |
| macOS ARM64 | 64 credits, saturated Required | N = 1 repeat | 1,010.8 | -3.02% | 78.00 | +4.00 | +3.61% |
| Linux ARM64 | One credit, paced None | N = 1 | 50.0 | +0.00% | 78.50 | +0.00 | +0.00% |
| Linux ARM64 | One credit, paced None | N = 2 | 50.0 | -0.00% | 78.10 | +0.12 | +0.00% |
| Linux ARM64 | One credit, paced None | N = 3 | 50.0 | -0.00% | 78.74 | +0.54 | -0.00% |
| Linux ARM64 | One credit, paced None | N = 4 | 50.0 | -0.01% | 78.00 | +0.18 | +0.00% |
| Linux ARM64 | One credit, paced None | N = 1 repeat | 50.0 | -0.00% | 77.90 | -0.34 | +0.00% |
| Linux ARM64 | One credit, paced Required | N = 1 | 50.0 | +0.00% | 78.56 | +0.00 | +0.00% |
| Linux ARM64 | One credit, paced Required | N = 2 | 50.0 | -0.00% | 78.76 | +0.26 | +0.01% |
| Linux ARM64 | One credit, paced Required | N = 3 | 50.0 | -0.00% | 77.82 | +0.02 | +0.01% |
| Linux ARM64 | One credit, paced Required | N = 4 | 50.0 | -0.00% | 78.40 | +0.16 | +0.00% |
| Linux ARM64 | One credit, paced Required | N = 1 repeat | 50.0 | -0.00% | 78.74 | +0.00 | +0.01% |
| Linux ARM64 | 64 credits, saturated Required | N = 1 | 468.0 | +0.00% | 182.00 | +0.00 | +0.00% |
| Linux ARM64 | 64 credits, saturated Required | N = 2 | 467.6 | -0.08% | 182.68 | +0.40 | +0.08% |
| Linux ARM64 | 64 credits, saturated Required | N = 3 | 465.9 | -0.24% | 184.24 | +2.60 | +0.21% |
| Linux ARM64 | 64 credits, saturated Required | N = 4 | 468.3 | -0.01% | 180.96 | -0.92 | -0.04% |
| Linux ARM64 | 64 credits, saturated Required | N = 1 repeat | 467.8 | -0.22% | 181.88 | +0.28 | +0.23% |
