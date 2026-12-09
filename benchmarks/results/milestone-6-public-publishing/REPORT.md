# Step 6.3 public Publishing qualification

Framework **0.6.3** admits all-destination Publishing in programmatic and TOML Sessions. The runtime, primer, and benchmark source is `ff95254cf7d57ba0054375af95a042d9a2529f69`. macOS ARM64 and Linux ARM64 each passed **1,163/1,163** strict Release tests with diagnostics enabled. Public tests exercise one-Queue backpressure, repeated and conflicting publication IDs, independent byte and record limits, output sizing, mixed direct and Publishing sequence order, independent Required and None Sources, and an archive filtered by either destination.

The expected cost is one producer-log payload write and one commit, with a credit check, outcome row and dependable delivery path per destination. Step 6.3 shares the immutable Publishing bindings among the Queue options for each producer and moves temporary single-input Source options into normalization to avoid a duplicate allocation and catalog copy. The direct controls check that these changes preserve established messaging costs and improve the Linux ARM64 cold reopen identified in Step 6.2.

## Direct path

On each host, 12 alternating pairs compare **0.6.3** against merged staging `e9b87c1` (**0.6.2**). The baseline executables are the archived `7ae3e91` builds, which have the same CMake, version, runtime and test input objects as staging. Both measured builds use strict Release with diagnostics off. Linux ARM64 runs the direct control on CPU 2. macOS ARM64 uses ordinary scheduling. Each host's verifier reconstructs 48 executable attempts from retained stdout, XML and build records.

| Host | Retained records | Consumer reopen (µs) | Paired change | Producer reopen (µs) | Paired change |
| --- | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | 64 | 95.36 → 92.90 | −2.21% | 69.80 → 69.76 | −0.17% |
| Linux ARM64 | 192 | 125.80 → 118.52 | −5.36% | 98.74 → 95.52 | −2.89% |
| Linux ARM64 | 4,160 | 1,026.88 → 1,039.72 | +1.01% | 1,001.18 → 1,012.76 | +0.42% |
| macOS ARM64 | 64 | 140.44 → 140.46 | +0.34% | 107.83 → 109.69 | +1.85% |
| macOS ARM64 | 192 | 160.69 → 162.90 | +1.26% | 136.44 → 136.29 | −0.06% |
| macOS ARM64 | 4,160 | 355.10 → 351.04 | −0.93% | 349.19 → 347.48 | +1.15% |

Linux ARM64's 192-record consumer and producer reopens were faster in every pair. The consumer's observed ranges were disjoint. This comparison qualifies the complete Step 6.3 revision with both setup changes in place. Across 132 public direct-path measurements, the median of the cell-level paired changes was **+0.36% on Linux ARM64** and **+0.19% on macOS ARM64**. Public direct-path ranges overlapped in every cell. [Linux ARM64 controls](neo-direct-summary.json) · [macOS ARM64 controls](mac-direct-summary.json)

## Public fan-out comparison

Each host ran **216 main attempts** and **36 pressure attempts**. The main matrix covers **1, 2, 4 and 8** destinations and **64, 256 and 1,024-byte** payloads. Each run creates a fresh Session, drains 8,192 preload and 4,096 warmup publications, then verifies 16,384 logical publications. Each cell uses all six orders of the three profiles. Linux ARM64 places the producer and destination processes on separate cores, beginning with CPU 2. macOS ARM64 uses ordinary scheduling.

The native profiles have eight recover-from-log credits per destination in the main matrix. The matched classic nanomsg 1.3.0 profile uses an IPC PUSH/PULL pair per destination and requests 131,072-byte send and receive buffers. A logical publication counts as complete when every required destination verifies its bytes. Last-destination latency starts when the producer begins that logical publication, including any credit or send retries. Native Required observes the last processing acknowledgment separately. Nanomsg provides independently buffered copies. Native Publishing commits one retained payload with one atomic acceptance decision.

[Archived figure · Verified logical throughput and last-destination p99 at 256 bytes, separately for Linux ARM64 and macOS ARM64](../HISTORICAL-FIGURES.md#milestone-6-public-publishing)

For 256-byte payloads, throughput counts thousands of verified logical publications per second (k pub/s), and delivery p99 measures latency to the last destination. Each value is the median of six complete runs with 16,384 measured logical publications per run.

| Host | Destinations | Required throughput (k pub/s) | Required delivery p99 (µs) | None throughput (k pub/s) | None delivery p99 (µs) | nanomsg throughput (k pub/s) | nanomsg delivery p99 (µs) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | 1 | 335.6 | 47.5 | 490.0 | 39.1 | 420.9 | 44.7 |
| Linux ARM64 | 2 | 301.4 | 52.6 | 410.2 | 33.5 | 232.1 | 30.2 |
| Linux ARM64 | 4 | 283.2 | 51.8 | 345.5 | 28.1 | 119.9 | 29.8 |
| Linux ARM64 | 8 | 251.0 | 64.1 | 258.9 | 45.2 | 32.7 | 52.8 |
| macOS ARM64 | 1 | 458.6 | 21.0 | 546.3 | 9.0 | 556.9 | 15.5 |
| macOS ARM64 | 2 | 432.2 | 28.0 | 501.0 | 10.0 | 368.3 | 37.0 |
| macOS ARM64 | 4 | 398.2 | 37.5 | 457.7 | 13.0 | 228.0 | 43.5 |
| macOS ARM64 | 8 | 326.1 | 46.5 | 337.1 | 26.5 | 109.0 | 84.0 |

The pressure comparison uses four destinations and 256-byte payloads.

| Host | Pressure case | Required throughput (k pub/s) | Required delivery p99 (µs) | None throughput (k pub/s) | None delivery p99 (µs) | nanomsg throughput (k pub/s) | nanomsg delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | Eight credits | 283.2 | 51.8 | 345.5 | 28.1 | 119.9 | 29.8 |
| Linux ARM64 | One credit | 239.4 | 18.5 | 285.6 | 15.9 | 121.2 | 33.5 |
| Linux ARM64 | 20 ms pause | 208.1 | 76.1 | 241.3 | 49.5 | 105.8 | 19,609.8 |
| macOS ARM64 | Eight credits | 398.2 | 37.5 | 457.7 | 13.0 | 228.0 | 43.5 |
| macOS ARM64 | One credit | 358.1 | 10.0 | 437.2 | 7.0 | 226.4 | 39.5 |
| macOS ARM64 | 20 ms pause | 236.5 | 30.0 | 255.6 | 9.5 | 163.1 | 29,560.0 |

The Required acknowledgment comparison uses 256-byte payloads.

| Host | Destinations | Required acknowledgment completions/s (thousands) | Last acknowledgment p99 (µs) |
| --- | ---: | ---: | ---: |
| Linux ARM64 | 1 | 335.6 | 49.2 |
| Linux ARM64 | 2 | 301.4 | 55.3 |
| Linux ARM64 | 4 | 283.2 | 53.4 |
| Linux ARM64 | 8 | 251.0 | 67.2 |
| macOS ARM64 | 1 | 458.6 | 22.0 |
| macOS ARM64 | 2 | 432.2 | 29.0 |
| macOS ARM64 | 4 | 398.2 | 38.5 |
| macOS ARM64 | 8 | 326.1 | 49.0 |

On Linux ARM64, Angaria None had higher median completed throughput than nanomsg in all 12 main cells and lower last-destination p99 in nine. Required had higher throughput in nine cells and higher p99 in ten. At 256 bytes and four destinations, Required completes **283.2k/s** with **51.8 µs p99** versus nanomsg's **119.9k/s** and **29.8 µs p99**. At one destination, Required throughput was lower than nanomsg for all three payload sizes on both hosts. This is the first public Publishing baseline.

Dropping from eight credits to one at four destinations lowers native throughput while reducing p99 in both modes on both hosts. The 20 ms pause lowers throughput for all profiles. Native bounds how many records can queue behind the paused consumer, and the ordinary p99 can hide a pause that affects fewer than one percent of publications. Nanomsg's buffer admits a larger backlog. Pause p99 and whole-run throughput should be read together.

[Complete Linux ARM64 matrix](neo-fanout-summary.json) · [Complete macOS ARM64 matrix](mac-fanout-summary.json) · [Source and build provenance](provenance.json)

## Evidence

The summaries record per-destination delivery distributions, producer API time, verified completion throughput, credit retries, process CPU and producer-log bytes. The raw verifier reconstructs the case and host summaries from the original process output, timestamps, payload evidence, and log-tail observations. Failed preliminary build and smoke attempts are retained with the completed runs. [Restoration and checksums](ARCHIVE.md)
