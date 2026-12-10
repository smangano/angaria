# PR #133 matched benchmarks

Milestone 10 base `2a6306e1e0b6bd485bc52de332ab061bda05634f` (0.10.14) and PR #133 `f8e64a552f5f5f563dbfcd6150e6e4ed0f040fee` (0.10.15).
Both revisions used same-host Release builds with diagnostics disabled. The report plots medians across five independent runs per cell. Percent changes are medians of within-round PR/base changes. The CSV gives the full measured ranges, including p50, acknowledgment, scheduled latency, retries, and CPU when available.

[Finding-by-finding report](REPORT.md) · [Complete benchmark table](benchmark-cells.csv) · [Archive and replay](BENCHMARK-ARCHIVE.md)

## Results that affect review

- Static saturated fixed-message throughput changed by about −2% to +1.4% across both hosts. Linux ARM64 had a 22% paired delivery p99 increase in 64-byte None, with four of five rounds higher. The separate absolute medians were 54.72 and 57.96 µs. The five paired changes ranged from −45.8% to +46.6%.
- On Linux ARM64, PR None completed 1.08–1.63× nanomsg throughput across the eight FIX and JSON size cells. Delivery p99 was lower at 256–1,024 bytes, and higher for both 72-byte cases. macOS ARM64 results depended on format and size. Large PR/base shifts in individual text cells varied across rounds.
- The macOS one-credit throughput loss repeated in all nine pairs across two cohorts. The 64-credit p99 increase from the first cohort did not separate from same-binary variation in the repeat. Linux ARM64 one-credit throughput improved 4.0%.
- The 512-Queue operator case used about 86% less peak memory on macOS ARM64 and 80% less on Linux ARM64. Rendering 1,000 records against 512 registered Fields fell from 17.88 to 1.18 ms on macOS ARM64 and from 52.96 to 3.68 ms on Linux ARM64, with byte-identical output.

The expected effect is lower operator memory and render cost. The recorded workload serves as a steady-state regression check. The QueueFull diagnostic change was intended to reduce allocation work, and the original qualification measured zero allocations across 1,000 rejections. The end-to-end retry workload can respond differently.

## Reading the comparisons

- **Completed throughput** counts validated messages. **Delivery p99** starts at logical send and ends on receive return. **Scheduled delivery p99** also counts delay from the intended offer time. **Processing acknowledgment p99** applies to Required mode.
- **Angaria None** records accepted messages. **Angaria Required** also confirms consumer processing. **nanomsg 1.3.0** uses PUSH/PULL IPC without either guarantee. The nanomsg buffer and Angaria Queue credits represent different backpressure mechanisms.
- Each fixed or ephemeral attempt in the main matrix verifies 16,384 measured messages after 512 warmups. Each text or mixed attempt verifies 8,192 measured messages after 512 warmups. Exact source, per-attempt commands, binary hashes, original samples, and verifier output are archived.
- Linux used different physical cores for producer and consumer, CPUs 120 and 121. Its coordinator ran on CPU 122. macOS used native scheduling. Values compare revisions on the same host.

## Recorded IPC against nanomsg

Fixed payloads cover 64 and 1,024 bytes at saturation and at 100,000 offered messages/s. A 64-credit Queue was used for both Angaria modes. Base and PR each include static and shared builds. The tables show static results and the graphs and CSV include both linkage modes.

### macOS ARM64

![Recorded IPC throughput and latency on macOS ARM64](recorded-macos-arm64.svg)

| Payload | Offer rate | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |
| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 B | Saturation | None | 1,480.17 | 1,483.92 | +0.2% | 1,395.69 | 30.00 | 30.00 | +0.0% | 9.00 |
| 64 B | Saturation | Required | 1,122.65 | 1,131.80 | -1.9% | 1,395.69 | 150.00 | 175.00 | -16.3% | 9.00 |
| 64 B | 100,000/s | None | 100.00 | 100.00 | +0.0% | 100.00 | 5.00 | 4.00 | -20.0% | 12.00 |
| 64 B | 100,000/s | Required | 100.00 | 100.00 | +0.0% | 100.00 | 39.00 | 33.00 | -56.9% | 12.00 |
| 1,024 B | Saturation | None | 372.18 | 372.28 | +0.3% | 564.01 | 39.00 | 42.00 | +5.0% | 242.00 |
| 1,024 B | Saturation | Required | 390.93 | 384.77 | -1.5% | 564.01 | 190.00 | 194.00 | +2.6% | 242.00 |
| 1,024 B | 100,000/s | None | 100.00 | 100.00 | +0.0% | 99.99 | 27.00 | 29.00 | +7.4% | 13.00 |
| 1,024 B | 100,000/s | Required | 100.00 | 100.00 | +0.0% | 99.99 | 43.00 | 38.00 | -19.0% | 13.00 |

### Linux ARM64

![Recorded IPC throughput and latency on Linux ARM64](recorded-linux-arm64.svg)

| Payload | Offer rate | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |
| ---: | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 64 B | Saturation | None | 810.45 | 826.30 | +1.4% | 616.92 | 54.72 | 57.96 | +22.0% | 24.40 |
| 64 B | Saturation | Required | 474.56 | 470.70 | -0.9% | 616.92 | 176.92 | 179.76 | +3.4% | 24.40 |
| 64 B | 100,000/s | None | 100.00 | 100.00 | +0.0% | 99.99 | 6.00 | 6.16 | +1.6% | 23.56 |
| 64 B | 100,000/s | Required | 100.00 | 100.00 | +0.0% | 99.99 | 9.52 | 9.84 | +0.8% | 23.56 |
| 1,024 B | Saturation | None | 225.03 | 225.10 | -0.0% | 212.70 | 32.96 | 34.36 | +0.7% | 540.48 |
| 1,024 B | Saturation | Required | 196.54 | 195.52 | -0.4% | 212.70 | 369.24 | 370.48 | +0.3% | 540.48 |
| 1,024 B | 100,000/s | None | 99.99 | 99.99 | +0.0% | 99.98 | 17.96 | 19.76 | +10.4% | 27.36 |
| 1,024 B | 100,000/s | Required | 99.99 | 99.99 | -0.0% | 99.98 | 44.52 | 44.92 | +0.1% | 27.36 |

## FIX, JSON, and mixed bytes against nanomsg

FIX TagValue and JSON are pre-encoded and sized at 72, 256, 512, and 1,024 bytes. Angaria uses the bounded FIX TagValue format for FIX and bounded OpaqueBytes for JSON. Encoding and parsing are outside timing. The mixed workload interleaves 64, 129, 511, and 1,024 bytes and uses precomputed payloads. The same benchmark fixture is applied to both revisions. All these runs are saturated and static.

### macOS ARM64

![FIX, JSON and mixed-byte throughput and latency on macOS ARM64](text-and-mixed-macos-arm64.svg)

| Workload | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| FIX 72 B | None | 461.73 | 464.29 | +1.0% | 397.38 | 52.00 | 51.00 | +1.9% | 25.00 |
| FIX 72 B | Required | 388.04 | 391.87 | +1.0% | 397.38 | 180.00 | 322.00 | +60.6% | 25.00 |
| FIX 256 B | None | 434.57 | 440.05 | +1.2% | 396.25 | 58.00 | 61.00 | +1.7% | 28.00 |
| FIX 256 B | Required | 410.63 | 381.96 | -7.0% | 396.25 | 124.00 | 159.00 | +7.3% | 28.00 |
| FIX 512 B | None | 394.66 | 397.15 | +0.6% | 419.80 | 71.00 | 70.00 | -1.4% | 28.00 |
| FIX 512 B | Required | 359.49 | 373.64 | +6.0% | 419.80 | 184.00 | 141.00 | +0.0% | 28.00 |
| FIX 1,024 B | None | 334.35 | 345.26 | +1.1% | 399.61 | 85.00 | 117.00 | -3.9% | 1,056.00 |
| FIX 1,024 B | Required | 323.50 | 465.38 | +45.1% | 399.61 | 149.00 | 144.00 | -10.1% | 1,056.00 |
| JSON 72 B | None | 472.13 | 464.29 | -1.1% | 397.17 | 50.00 | 53.00 | +8.9% | 26.00 |
| JSON 72 B | Required | 394.66 | 380.33 | -3.0% | 397.17 | 292.00 | 346.00 | -3.9% | 26.00 |
| JSON 256 B | None | 442.05 | 432.07 | +0.8% | 400.43 | 60.00 | 63.00 | -1.7% | 30.00 |
| JSON 256 B | Required | 388.84 | 388.17 | -1.8% | 400.43 | 140.00 | 169.00 | +10.5% | 30.00 |
| JSON 512 B | None | 393.11 | 387.07 | -0.0% | 402.20 | 72.00 | 69.00 | +2.8% | 30.00 |
| JSON 512 B | Required | 356.90 | 365.37 | +3.3% | 402.20 | 145.00 | 132.00 | -11.7% | 30.00 |
| JSON 1,024 B | None | 348.63 | 366.58 | -0.4% | 390.36 | 81.00 | 122.00 | +10.0% | 7,962.00 |
| JSON 1,024 B | Required | 337.66 | 448.83 | +22.8% | 390.36 | 147.00 | 137.00 | -6.8% | 7,962.00 |
| Mixed bytes | None | 398.00 | 405.89 | +1.4% | 376.59 | 36.00 | 37.00 | +2.7% | 44.00 |
| Mixed bytes | Required | 377.77 | 380.33 | -0.6% | 376.59 | 123.00 | 137.00 | -4.5% | 44.00 |

### Linux ARM64

![FIX, JSON and mixed-byte throughput and latency on Linux ARM64](text-and-mixed-linux-arm64.svg)

| Workload | Angaria mode | Base throughput (kmsg/s) | PR throughput (kmsg/s) | PR throughput change | nanomsg throughput (kmsg/s) | Base p99 (µs) | PR p99 (µs) | PR p99 change | nanomsg p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| FIX 72 B | None | 646.70 | 725.72 | +11.8% | 502.83 | 137.88 | 142.40 | +3.3% | 104.20 |
| FIX 72 B | Required | 449.90 | 438.19 | -3.1% | 502.83 | 280.56 | 303.44 | +8.2% | 104.20 |
| FIX 256 B | None | 664.40 | 717.91 | +6.2% | 443.44 | 147.92 | 129.32 | -8.7% | 603.36 |
| FIX 256 B | Required | 435.26 | 431.81 | -3.0% | 443.44 | 290.56 | 305.36 | +9.2% | 603.36 |
| FIX 512 B | None | 675.56 | 558.97 | -18.2% | 414.84 | 119.36 | 151.80 | +42.2% | 745.76 |
| FIX 512 B | Required | 420.37 | 394.10 | -4.3% | 414.84 | 254.96 | 264.00 | +17.7% | 745.76 |
| FIX 1,024 B | None | 489.00 | 412.65 | -8.5% | 324.72 | 159.80 | 166.76 | -11.2% | 612.56 |
| FIX 1,024 B | Required | 327.26 | 334.96 | +2.4% | 324.72 | 357.44 | 296.12 | -17.2% | 612.56 |
| JSON 72 B | None | 513.43 | 552.39 | +5.8% | 511.87 | 173.32 | 190.48 | +9.3% | 113.16 |
| JSON 72 B | Required | 375.47 | 347.69 | -7.4% | 511.87 | 346.52 | 369.96 | +6.9% | 113.16 |
| JSON 256 B | None | 643.45 | 687.59 | +2.1% | 450.94 | 128.92 | 129.44 | +0.4% | 511.56 |
| JSON 256 B | Required | 355.58 | 351.06 | +1.8% | 450.94 | 400.28 | 390.88 | +1.8% | 511.56 |
| JSON 512 B | None | 474.83 | 649.97 | +38.1% | 415.33 | 208.52 | 129.72 | -38.3% | 754.96 |
| JSON 512 B | Required | 385.13 | 382.33 | -6.9% | 415.33 | 295.64 | 305.76 | -0.5% | 754.96 |
| JSON 1,024 B | None | 469.77 | 459.17 | -3.7% | 318.34 | 186.40 | 192.04 | -0.7% | 613.44 |
| JSON 1,024 B | Required | 319.76 | 331.65 | -0.1% | 318.34 | 337.76 | 302.32 | -2.1% | 613.44 |
| Mixed bytes | None | 459.21 | 444.10 | -3.3% | 512.01 | 126.44 | 167.64 | +13.9% | 101.80 |
| Mixed bytes | Required | 359.64 | 347.31 | -3.6% | 512.01 | 383.20 | 368.32 | +1.4% | 101.80 |

## Static and shared linkage

Shared/static comparisons use the same workload and completion boundary on each revision. Positive p99 change means a longer tail. The original Linux linkage experiment remains in the [initial report](REPORT.md).

| Platform | Angaria mode | Build | 64 B saturated shared throughput vs static | 64 B saturated shared p99 vs static | 1,024 B saturated shared throughput vs static | 1,024 B saturated shared p99 vs static |
| --- | --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | None | Milestone 10 base | +1.9% | -3.2% | +1.0% | +2.3% |
| macOS ARM64 | None | PR #133 | +3.2% | -3.1% | -0.2% | +6.8% |
| macOS ARM64 | Required | Milestone 10 base | -2.1% | -3.8% | -2.5% | -8.8% |
| macOS ARM64 | Required | PR #133 | -1.7% | -6.6% | +1.5% | +2.1% |
| Linux ARM64 | None | Milestone 10 base | -2.1% | -7.5% | -0.9% | +6.9% |
| Linux ARM64 | None | PR #133 | -2.2% | +40.6% | -0.5% | +17.0% |
| Linux ARM64 | Required | Milestone 10 base | -5.9% | +7.1% | -2.0% | +2.0% |
| Linux ARM64 | Required | PR #133 | -6.1% | +3.9% | -2.3% | +3.3% |

## Ephemeral QueueFull

The one-credit case forces the producer to encounter QueueFull. The 64-credit cases measure saturation and 100,000 offered messages/s. The Base repeat runs the same executable as the Base and shows trial-to-trial variation. Use the recorded IPC comparisons for the nanomsg reference. The retry counts in this section apply to Angaria’s QueueFull result. Ephemeral p99 changes use absolute time because the macOS clock can report the same timestamp at offer and receipt.

![Ephemeral QueueFull throughput, latency, CPU and retries](ephemeral-queuefull.svg)

| Platform | Workload | PR throughput change | Base repeat throughput variation | PR delivery p99 change (µs) | Base repeat p99 variation (µs) | PR CPU per delivery change |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | One credit, saturation | -6.7% | 0.8% | +0.00 | 0.00 | +7.3% |
| macOS ARM64 | 64 credits, saturation | -3.2% | 2.7% | +6.00 | 0.00 | +3.2% |
| macOS ARM64 | 64 credits, paced | +0.0% | 0.0% | +0.00 | 0.00 | +0.0% |
| Linux ARM64 | One credit, saturation | +4.0% | 0.2% | -0.08 | 0.00 | -3.8% |
| Linux ARM64 | 64 credits, saturation | -0.8% | 0.3% | +0.52 | 0.76 | +0.8% |
| Linux ARM64 | 64 credits, paced | +0.0% | 0.0% | +0.00 | 0.00 | +0.0% |

### Independent macOS QueueFull repeat

The repeat used the checked-in QueueFull protocol with 2,048 warmups and 16,384 measured messages. Each cell had four base/PR pairs and a same-binary control. The stable one-credit throughput loss coincided with more producer retries and more producer CPU per delivery. Each rejected offer takes the worker through a yield before retrying the same ID. The cause of the extra retries remains open.

![Mac confirmation of the QueueFull throughput and latency results](ephemeral-macos-repeat.svg)

| Workload | Base throughput (Mmsg/s) | PR throughput (Mmsg/s) | Paired throughput change | Base p99 (µs) | PR p99 (µs) | Base repeat p99 (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| One credit, saturation | 2.326 | 2.188 | -8.2% | 1.0 | 1.0 | 1.0 |
| 64 credits, saturation | 4.547 | 4.757 | +4.6% | 1.0 | 2.0 | 3.0 |
| 64 credits, paced | 0.100 | 0.100 | +0.0% | 0.0 | 0.0 | 0.0 |

One-credit retry counts increased 27.7% and producer CPU per completed delivery increased 8.9% by paired medians. At 64 credits the PR latency median was 2 µs and the base-repeat median was 3 µs.

## Operator pressure and rendered replay

Pressure measures the first query, the immediate repeat, and peak process resident memory at 4, 64, and 512 Queues. Replay renders 1,000 records with 1, 64, or 512 registered Fields and one Field in each replayed schema. All render outputs were byte-identical between revisions. These Registry and replay measurements apply to Angaria.

![Cold and repeated pressure time, peak resident memory, and replay rendering](operator-scaling.svg)

| Platform | Peak RSS at 512 Queues (MiB), base → PR | First pressure at 512 Queues (ms), base → PR | Replay with 512 Fields (ms), base → PR |
| --- | ---: | ---: | ---: |
| macOS ARM64 | 96.26 → 13.82 | 65.48 → 58.91 | 17.88 → 1.18 |
| Linux ARM64 | 87.14 → 17.09 | 199.22 → 157.55 | 52.96 → 3.68 |
