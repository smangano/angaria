## linux-x86-64-1 · Intel(R) Xeon(R) 6975P-C

GenuineIntel, x86_64. 240 verified attempts. Producer and consumer CPUs 2, 3.

![Paired throughput and delivery p99 changes](tail-validation-1.svg)

| Payload | Bytes | Ack mode | Baseline → candidate completed throughput (k msg/s) | Paired throughput change | Baseline → candidate delivery p99 (µs) | Paired p99 change | Paired ack p99 change |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| FIX | 72 | None | 1,671.97 → 1,707.03 | +2.55% | 46.57 → 44.87 | -4.08% | — |
| FIX | 72 | Required | 978.37 → 999.07 | +1.81% | 89.32 → 88.88 | -2.30% | -2.27% |
| FIX | 256 | None | 1,493.49 → 1,514.58 | +0.98% | 60.51 → 55.46 | -9.58% | — |
| FIX | 256 | Required | 902.97 → 901.64 | +0.27% | 92.76 → 94.34 | +2.99% | +2.99% |
| FIX | 512 | None | 1,186.47 → 1,240.57 | +5.26% | 67.61 → 65.40 | -3.39% | — |
| FIX | 512 | Required | 784.74 → 786.77 | +0.92% | 108.64 → 108.49 | -0.88% | -0.92% |
| FIX | 1,024 | None | 863.50 → 909.50 | +6.65% | 92.67 → 86.82 | -7.90% | — |
| FIX | 1,024 | Required | 638.30 → 643.87 | +1.41% | 126.59 → 123.05 | -3.22% | -3.17% |
| JSON | 72 | None | 1,654.57 → 1,702.76 | +2.71% | 47.84 → 44.67 | -3.92% | — |
| JSON | 72 | Required | 989.35 → 1,014.48 | +1.76% | 89.07 → 87.04 | -1.87% | -1.92% |
| JSON | 256 | None | 1,474.10 → 1,509.97 | +2.43% | 58.10 → 53.64 | -7.26% | — |
| JSON | 256 | Required | 896.39 → 894.23 | +0.54% | 100.64 → 94.75 | -3.39% | -3.36% |
| JSON | 512 | None | 1,199.07 → 1,244.74 | +3.86% | 66.68 → 63.68 | -4.53% | — |
| JSON | 512 | Required | 784.19 → 803.98 | +1.00% | 107.23 → 103.67 | -1.75% | -1.69% |
| JSON | 1,024 | None | 861.17 → 893.37 | +3.08% | 88.77 → 89.59 | -3.24% | — |
| JSON | 1,024 | Required | 630.90 → 639.09 | +1.62% | 130.26 → 131.79 | +2.36% | +2.28% |

![Paired producer and consumer CPU changes](tail-cpu-1.svg)

## linux-x86-64-2 · AMD EPYC 9V74 80-Core Processor

AuthenticAMD, x86_64. 240 verified attempts. Producer and consumer CPUs 1, 3.

![Paired throughput and delivery p99 changes](tail-validation-2.svg)

| Payload | Bytes | Ack mode | Baseline → candidate completed throughput (k msg/s) | Paired throughput change | Baseline → candidate delivery p99 (µs) | Paired p99 change | Paired ack p99 change |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| FIX | 72 | None | 1,280.94 → 1,264.69 | -0.13% | 58.29 → 56.31 | -3.32% | — |
| FIX | 72 | Required | 729.55 → 765.30 | +5.00% | 117.65 → 112.32 | -4.38% | -4.39% |
| FIX | 256 | None | 1,081.48 → 1,176.98 | +9.69% | 72.94 → 64.63 | -8.82% | — |
| FIX | 256 | Required | 660.92 → 717.72 | +8.54% | 124.47 → 121.75 | -0.87% | -0.95% |
| FIX | 512 | None | 891.25 → 1,043.28 | +17.00% | 84.98 → 73.47 | -16.46% | — |
| FIX | 512 | Required | 583.91 → 667.68 | +14.35% | 138.68 → 125.98 | -9.10% | -9.19% |
| FIX | 1,024 | None | 663.69 → 851.73 | +28.32% | 115.63 → 87.39 | -22.63% | — |
| FIX | 1,024 | Required | 478.97 → 581.98 | +21.32% | 163.29 → 141.00 | -14.23% | -14.31% |
| JSON | 72 | None | 1,273.88 → 1,302.16 | +2.31% | 58.41 → 59.99 | -2.42% | — |
| JSON | 72 | Required | 733.76 → 757.32 | +3.13% | 117.93 → 114.62 | -3.49% | -3.48% |
| JSON | 256 | None | 1,079.32 → 1,183.25 | +9.63% | 72.00 → 63.20 | -12.65% | — |
| JSON | 256 | Required | 656.85 → 718.10 | +9.29% | 126.42 → 118.74 | -5.03% | -5.09% |
| JSON | 512 | None | 886.66 → 1,041.99 | +17.24% | 95.91 → 70.01 | -27.03% | — |
| JSON | 512 | Required | 585.87 → 661.59 | +12.92% | 137.18 → 126.62 | -7.70% | -7.80% |
| JSON | 1,024 | None | 662.69 → 858.39 | +30.17% | 111.56 → 84.07 | -26.25% | — |
| JSON | 1,024 | Required | 477.69 → 581.14 | +20.84% | 164.69 → 141.84 | -14.05% | -14.16% |

![Paired producer and consumer CPU changes](tail-cpu-2.svg)
