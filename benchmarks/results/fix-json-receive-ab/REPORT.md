# Reusing the direct receive destination

The candidate retains the sole validated destination in the private direct publication view. Index progress, route selection, and delivery can reuse the decoded value. Independent record decodes still check the row, and the delivery path still checks the Queue, sequence, schema, topology, and acquired hint. The native record format and public API are unchanged. On Mac Studio, the private view grew from 304 to 328 bytes.

## Result

Keep this candidate on the experiment branch. No payload, size, and acknowledgment combination improved both median completed throughput and median delivery p99 on both runners.

On Intel Xeon 6975P-C, 1,024-byte None improved completed throughput by 1.83–2.07% and reduced delivery p99 by 2.71–2.81% across FIX and JSON. The largest favorable Intel lane was 72-byte JSON Required, with throughput up 3.01% and delivery p99 down 6.51%. The other small Required format moved in the opposite direction.

On AMD EPYC 9V74, 1,024-byte None throughput fell 23.58–23.65% and delivery p99 increased 43.77–51.65%. Required throughput fell 15.47–15.61% and delivery p99 increased 13.94–17.16%. All six pairs on each of these four large-payload lanes moved in those directions. None throughput decreased in every paired AMD attempt across all formats and sizes.

The 1,024-byte None consumer used about 31% more CPU time for the same verified message count on AMD. Most of the extra tail interval appeared after send returned. These are measured effects of the whole patch. Separating the added view size and copy costs from the removed row decoding would require another controlled variant.

## Method

The baseline is `2afd9c784a1fe46e47d54003b70748f6cb61d057`. The candidate is `fd01a1c93aa03ce6e3fdd276f21cc1c1f0ff7c54` and its runtime change is `dbee8c6`. Both use Angaria 0.9.9, the same worker and fixture source, Release compiler settings, and diagnostics disabled. The expected direction is lower delivery p99 at similar or higher completed throughput.

Each standard GitHub Linux x86-64 runner builds both revisions before timing. Producer and consumer are pinned separately to logical CPUs. Pre-encoded FIX TagValue and JSON messages use 72, 256, 512, and 1,024 bytes, 64 Queue credits, 512 warm-up messages, and 8,192 measured messages. Each workload runs six adjacent, alternating baseline/candidate pairs for each Angaria acknowledgment mode. A single nanomsg control from the baseline build per workload and round brings the total to 240 verified attempts per runner.

The tables show cohort medians for absolute values and medians of per-pair percentage changes. Delivery p99 ends at receive return. Ack p99 includes the processing acknowledgment. These workloads drive the Queue to saturation, so delivery p99 covers time waiting in the Queue. [GitHub Actions](https://github.com/smangano/angaria/actions/runs/47792506344) · [Archive and replay](ARCHIVE.md)

## Correctness

All 96 focused Linux strict tests passed. The Mac Studio strict suite passed 1,337 tests and skipped the opt-in disk-exhaustion case. The native smoke check independently verified 40 baseline, candidate, and nanomsg attempts across all eight format and size workloads. The Linux timing cohort verified 480 attempts. [CI jobs](https://github.com/smangano/angaria/actions/runs/47792506344)

## linux-x86-64-1 · Intel(R) Xeon(R) 6975P-C

GenuineIntel, x86_64. 240 verified attempts. Producer and consumer CPUs 2, 3.

![Paired throughput and delivery p99 changes](destination-reuse-1.svg)

| Payload | Bytes | Ack mode | Baseline → candidate completed throughput (k msg/s) | Paired throughput change | Baseline → candidate delivery p99 (µs) | Paired p99 change | Paired ack p99 change |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| FIX | 72 | None | 1,690.57 → 1,712.63 | +1.22% | 49.49 → 47.60 | -2.53% | — |
| FIX | 72 | Required | 975.07 → 966.36 | -1.04% | 89.60 → 92.78 | +4.41% | +4.38% |
| FIX | 256 | None | 1,448.66 → 1,473.25 | +0.47% | 55.29 → 57.05 | +1.14% | — |
| FIX | 256 | Required | 884.64 → 887.42 | +1.53% | 96.83 → 98.26 | +1.49% | +1.32% |
| FIX | 512 | None | 1,180.19 → 1,187.28 | +0.70% | 69.81 → 68.57 | -1.08% | — |
| FIX | 512 | Required | 766.55 → 769.45 | +1.82% | 112.66 → 111.92 | +2.79% | +2.81% |
| FIX | 1,024 | None | 843.00 → 857.22 | +2.07% | 92.68 → 91.49 | -2.71% | — |
| FIX | 1,024 | Required | 617.91 → 616.15 | -0.77% | 127.36 → 131.44 | +3.50% | +3.38% |
| JSON | 72 | None | 1,688.16 → 1,701.87 | +0.65% | 48.95 → 46.52 | -2.46% | — |
| JSON | 72 | Required | 934.68 → 964.57 | +3.01% | 97.45 → 90.53 | -6.51% | -6.65% |
| JSON | 256 | None | 1,457.10 → 1,489.78 | +1.66% | 55.87 → 54.61 | -2.86% | — |
| JSON | 256 | Required | 863.41 → 879.99 | +2.02% | 100.67 → 100.40 | +0.53% | +0.63% |
| JSON | 512 | None | 1,199.29 → 1,187.42 | -1.42% | 67.69 → 66.33 | -0.93% | — |
| JSON | 512 | Required | 760.42 → 765.89 | +0.35% | 111.02 → 108.34 | -2.05% | -1.96% |
| JSON | 1,024 | None | 837.04 → 848.30 | +1.83% | 91.81 → 89.39 | -2.81% | — |
| JSON | 1,024 | Required | 611.11 → 617.22 | +1.25% | 132.42 → 129.96 | -2.73% | -2.05% |

## linux-x86-64-2 · AMD EPYC 9V74 80-Core Processor

AuthenticAMD, x86_64. 240 verified attempts. Producer and consumer CPUs 1, 3.

![Paired throughput and delivery p99 changes](destination-reuse-2.svg)

| Payload | Bytes | Ack mode | Baseline → candidate completed throughput (k msg/s) | Paired throughput change | Baseline → candidate delivery p99 (µs) | Paired p99 change | Paired ack p99 change |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: |
| FIX | 72 | None | 1,638.20 → 1,585.64 | -3.19% | 45.83 → 47.61 | +1.81% | — |
| FIX | 72 | Required | 905.60 → 911.22 | +0.99% | 97.98 → 97.45 | -4.44% | -4.35% |
| FIX | 256 | None | 1,504.17 → 1,356.67 | -9.53% | 51.15 → 57.29 | +10.13% | — |
| FIX | 256 | Required | 869.62 → 823.93 | -5.38% | 97.39 → 100.83 | +3.53% | +3.57% |
| FIX | 512 | None | 1,327.74 → 1,129.17 | -15.33% | 56.23 → 68.45 | +27.73% | — |
| FIX | 512 | Required | 809.70 → 731.41 | -9.35% | 102.01 → 112.80 | +10.91% | +11.02% |
| FIX | 1,024 | None | 1,097.39 → 838.77 | -23.58% | 64.29 → 98.92 | +51.65% | — |
| FIX | 1,024 | Required | 714.13 → 603.65 | -15.47% | 114.21 → 132.21 | +13.94% | +14.11% |
| JSON | 72 | None | 1,645.27 → 1,570.45 | -4.55% | 47.97 → 52.02 | +3.38% | — |
| JSON | 72 | Required | 907.50 → 911.51 | -0.35% | 94.90 → 99.79 | +2.60% | +2.60% |
| JSON | 256 | None | 1,496.32 → 1,354.61 | -9.90% | 51.57 → 58.65 | +18.45% | — |
| JSON | 256 | Required | 871.86 → 827.46 | -5.08% | 98.03 → 100.67 | +0.48% | +0.56% |
| JSON | 512 | None | 1,334.27 → 1,123.02 | -16.05% | 55.63 → 72.69 | +26.31% | — |
| JSON | 512 | Required | 808.87 → 732.24 | -9.33% | 104.94 → 111.25 | +3.35% | +3.45% |
| JSON | 1,024 | None | 1,102.72 → 839.58 | -23.65% | 64.36 → 94.52 | +43.77% | — |
| JSON | 1,024 | Required | 716.79 → 606.18 | -15.61% | 113.83 → 131.09 | +17.16% | +17.34% |
