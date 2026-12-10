# QueueFull yield cadence experiment

The benchmark tries N = 1, 2, 3, and 4 with the same worker and the same short-diagnostic PR runtime at `f8e64a5`. A persistent counter calls the scheduler yield function after every Nth QueueFull result. It counts rejections across publications and through warmup. The ordinary PR worker and the ordinary Milestone 10 base `2a6306e` each yield on every QueueFull. The N = 1 repeat uses the same probe binary and workload options in a separate attempt.

[Paired CSV and ranges](yield-after-n-cells.csv) · [Archive and replay](ARCHIVE.md)

Each measured attempt verified 16,384 64-byte deliveries after 2,048 warmup messages. One-credit cells ran 14 interleaved rounds per host. Each of the 64-credit checks ran seven rounds. Linux used producer CPU 120, consumer CPU 121, and coordinator CPU 122. macOS used native scheduling. Producer CPU counts process CPU time per measured delivery. Yield counts are derived from verified retries and the counter phase at the end of warmup.

Throughput and CPU changes are medians of within-round percentages versus N = 1. Latency values are absolute per-attempt p99 medians. At these latencies, a 0 µs macOS sample can occur when both timestamps land on the same clock increment.

## One-credit results

- macOS ARM64 had higher throughput in every paired round at N = 2, 3, and 4. N = 4 led at +15.10% versus N = 1, with 13.11% lower producer CPU per delivery and 56.58% fewer inferred yields. Delivery p99 was 1 µs for all four settings. N = 4 was +13.04% against the exact direct-yield PR worker and +7.67% against the Milestone 10 base by paired medians.
- Linux ARM64 throughput changed by −2.24%, −1.03%, and −0.28% at N = 2, 3, and 4. N = 4 matched the −0.28% same-binary control shift and changed delivery p99 from 2.16 to 2.12 µs. Its producer CPU per delivery changed by +0.28%.
- The 64-credit controls usually saw zero backpressure. All paced settings sustained 100,000 messages/s at the measurement precision. Those controls give limited information about yield cadence because the retry loop seldom ran.

Fewer scheduler yields can reduce CPU consumed by a one-credit retry loop even as its number of rejected sends rises. The measured throughput benefit depends on the host. N = 4 is the most promising setting for the measured macOS workload. The benchmark defaults to N = 1.

## macOS ARM64

![One-credit throughput, latency, CPU, retries, and yields on macOS ARM64](yield-after-n-macos-arm64.svg)

### One credit, saturation

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 2.2139 | +0.00% | 1.00 | 451.7 | +0.00% | 1.507 | 1.507 |
| N = 2 | 2.4503 | +10.85% | 1.00 | 408.1 | -9.78% | 2.014 | 1.007 |
| N = 3 | 2.3608 | +7.44% | 1.00 | 423.6 | -6.93% | 2.775 | 0.925 |
| N = 4 | 2.5516 | +15.10% | 1.00 | 391.9 | -13.11% | 2.658 | 0.665 |
| N = 1 repeat | 2.1510 | -2.79% | 1.00 | 464.7 | +2.94% | 1.608 | 1.608 |
| PR direct yield | 2.2644 | +2.89% | 1.00 | 441.6 | -2.81% | 1.457 | 1.457 |
| Milestone 10 base | 2.3690 | +8.09% | 1.00 | 422.1 | -7.48% | 1.231 | 1.231 |

### 64 credits, saturation

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 4.5448 | +0.00% | 2.00 | 220.0 | +0.00% | 0.000 | 0.000 |
| N = 2 | 4.5360 | -0.19% | 1.00 | 220.5 | +0.22% | 0.000 | 0.000 |
| N = 3 | 4.4546 | -1.92% | 1.00 | 224.5 | +1.90% | 0.000 | 0.000 |
| N = 4 | 4.5958 | +0.93% | 1.00 | 217.6 | -0.95% | 0.000 | 0.000 |
| N = 1 repeat | 4.5625 | +1.01% | 1.00 | 219.2 | -1.03% | 0.000 | 0.000 |
| PR direct yield | 4.6986 | +3.87% | 2.00 | 212.8 | -3.78% | 0.000 | 0.000 |
| Milestone 10 base | 4.6010 | +0.96% | 1.00 | 217.3 | -0.92% | 0.000 | 0.000 |

### 64 credits, 100,000 offers/s

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 0.1000 | +0.00% | 0.00 | 9999.9 | +0.00% | 0.000 | 0.000 |
| N = 2 | 0.1000 | +0.00% | 0.00 | 9999.9 | +0.00% | 0.000 | 0.000 |
| N = 3 | 0.1000 | +0.00% | 0.00 | 10000.0 | +0.00% | 0.000 | 0.000 |
| N = 4 | 0.1000 | +0.00% | 0.00 | 9999.9 | +0.00% | 0.000 | 0.000 |
| N = 1 repeat | 0.1000 | +0.00% | 0.00 | 10000.0 | +0.00% | 0.000 | 0.000 |
| PR direct yield | 0.1000 | +0.00% | 0.00 | 9999.9 | +0.00% | 0.000 | 0.000 |
| Milestone 10 base | 0.1000 | +0.00% | 0.00 | 9999.9 | -0.00% | 0.000 | 0.000 |

## Linux ARM64

![One-credit throughput, latency, CPU, retries, and yields on Linux ARM64](yield-after-n-linux-arm64.svg)

### One credit, saturation

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 0.8343 | +0.00% | 2.16 | 1198.2 | +0.00% | 1.137 | 1.137 |
| N = 2 | 0.8148 | -2.24% | 2.14 | 1227.0 | +2.28% | 1.901 | 0.950 |
| N = 3 | 0.8278 | -1.03% | 2.20 | 1207.6 | +1.04% | 2.303 | 0.768 |
| N = 4 | 0.8326 | -0.28% | 2.12 | 1200.5 | +0.28% | 2.598 | 0.650 |
| N = 1 repeat | 0.8327 | -0.28% | 2.16 | 1200.4 | +0.29% | 1.140 | 1.140 |
| PR direct yield | 0.8294 | -0.61% | 2.16 | 1205.3 | +0.60% | 1.168 | 1.168 |
| Milestone 10 base | 0.7946 | -4.80% | 2.24 | 1257.9 | +5.04% | 1.083 | 1.083 |

### 64 credits, saturation

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 1.5653 | +0.00% | 2.96 | 638.5 | +0.00% | 0.000 | 0.000 |
| N = 2 | 1.5646 | +0.05% | 3.20 | 638.7 | -0.04% | 0.000 | 0.000 |
| N = 3 | 1.5637 | -0.11% | 3.64 | 638.9 | +0.11% | 0.000 | 0.000 |
| N = 4 | 1.5633 | +0.01% | 3.12 | 639.4 | +0.00% | 0.000 | 0.000 |
| N = 1 repeat | 1.5599 | -0.25% | 2.92 | 640.6 | +0.23% | 0.000 | 0.000 |
| PR direct yield | 1.5620 | -0.24% | 3.40 | 639.8 | +0.24% | 0.000 | 0.000 |
| Milestone 10 base | 1.5664 | +0.08% | 3.16 | 637.8 | -0.12% | 0.000 | 0.000 |

### 64 credits, 100,000 offers/s

| Policy | Throughput (Mmsg/s) | Throughput change | Delivery p99 (µs) | Producer CPU (ns/delivery) | Producer CPU change | Retries/delivery | Yields/delivery |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| N = 1 | 0.1000 | +0.00% | 1.44 | 9997.6 | +0.00% | 0.000 | 0.000 |
| N = 2 | 0.1000 | +0.00% | 1.44 | 9997.5 | -0.00% | 0.000 | 0.000 |
| N = 3 | 0.1000 | -0.00% | 1.44 | 9997.5 | +0.00% | 0.000 | 0.000 |
| N = 4 | 0.1000 | +0.00% | 1.44 | 9997.6 | -0.00% | 0.000 | 0.000 |
| N = 1 repeat | 0.1000 | -0.00% | 1.44 | 9997.4 | -0.00% | 0.000 | 0.000 |
| PR direct yield | 0.1000 | +0.00% | 1.48 | 9997.6 | -0.00% | 0.000 | 0.000 |
| Milestone 10 base | 0.1000 | -0.00% | 1.44 | 9997.5 | -0.00% | 0.000 | 0.000 |
