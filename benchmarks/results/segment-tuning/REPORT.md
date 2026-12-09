# Segment-size tuning command

Framework **0.10.8** documents per-Task segment-size tuning and adds a comparison command for bounded recorded logs. The benchmark keeps the producer and consumer workload fixed while varying `producer_log_segment_bytes`. It reports scheduled-delivery p99 and p99.9 for a paced stream, actual-delivery p99, completed throughput, Required acknowledgment p99, the median of each trial's worst rotation send, and physical producer-log allocation. The command creates fresh Sessions on a user-selected filesystem. [User guide](../../../docs/public-runtime-performance.md#tune-producer-segment-size)

## Platform evidence

The full stock sweep ran at baseline `28f61d6` with 45,056 measured 1,024-byte messages per trial and six matched rounds. At 100,000 offers/s, increasing the segment size from 256 KiB to 4 MiB changed None scheduled-delivery p99 from 124 to 50 µs on Linux ARM64 and from 213 to 651 µs on macOS ARM64. Scheduled p99.9 rose from 144 to 179 µs and from 271 to 1,192 µs, respectively. In equal-length runs, the number of measured rotations fell from 213 to 13. At equal rotation counts, median worst rotation send grew from 122 to 171 µs on Linux ARM64 and from 298 to 430 µs on Mac. The original samples, controls, graphs and checksums are in benchmark archive `2026-12-07-stock-segment-sizes-28f61d6`. The stock sweep report is saved at local experiment commit `16f7fb797ece345084f8ff6f56a88b9c9829caa7`.

## Native command validation

The tuning command measures the stock runtime using the existing two-process Source worker. No runtime algorithm changed. The expected qualification result was that the tool would reproduce the direction of the host-specific scheduled-p99 tradeoff and verify all payloads, timestamps, segment identities, and measured counts in each sweep. The default run uses 41,340 measured messages per trial and three rounds. It serves as a command-level check alongside the longer six-round platform study. There is a separate short saturation check with Required acknowledgments, 256-byte payloads, and three custom sizes.

| Host | Scheduled delivery p99 at 256 KiB (µs) | At 1 MiB (µs) | At 4 MiB (µs) | Scheduled p99.9 at 256 KiB → 4 MiB (µs) |
| --- | ---: | ---: | ---: | ---: |
| macOS ARM64, APFS | 201.00 | 226.00 | 624.00 | 282.00 → 1,279.00 |
| Linux ARM64, ext4 | 125.57 | 122.83 | 49.46 | 146.68 → 177.47 |

Both hosts completed approximately 100,000 messages/s in the default comparison. Increasing segment size from 256 KiB to 4 MiB worsened scheduled p99 on macOS ARM64 and improved it on Linux ARM64. Scheduled p99.9 increased on both, as in the longer control. macOS ARM64 was 85.46% idle before the successful paced run. The runs used Release executables built with `-Wall -Wextra -Werror` and diagnostics disabled. Linux ARM64 pinned its producer and consumer to CPUs 2 and 3.

| Required saturation check | 64 KiB completed throughput (kmsg/s) | 256 KiB (kmsg/s) | 1 MiB (kmsg/s) |
| --- | ---: | ---: | ---: |
| macOS ARM64 | 375.14 | 625.45 | 801.10 |
| Linux ARM64 | 340.80 | 357.51 | 359.82 |

This exercise used two rounds and only 4,096 measured messages per trial to check the saturated, Required and custom-volume paths. At 1 MiB it crossed just two rotations per trial. The command displayed its short-run notice. Use the longer paced and equal-rotation study to compare rare stalls. The new command also rejects a message count that crosses no measured boundaries in the largest segment.

The first tool run collected timing samples but failed replay on both hosts. The verifier reconstructed command arguments in a different order from the saved transcript. The sweep now uses the same key order before execution and after reading its manifest. The first attempts and stderr are preserved. The 12 Source evidence tests include a regression for this case. The successful paced and saturation sweeps verified **793,272 measured messages across 30 trials**. [Archive index](archive-catalog.json)

## Restore and verify the native runs

Run from the experiment checkout. The bundles retain the original setup and worker commands, executable identities, host observations, raw samples, and both streams. The replay verifies the original transports and matches the per-trial JSON. The controller bundle contains the setup and error logs from Linux ARM64 transfer and command execution.

```sh
study=benchmarks/results/segment-tuning
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set the directory for archive 2026-12-07-segment-tuning-0.10.8}"
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
workspace="$(mktemp -d)"
for host in mac Linux ARM64; do
  mkdir "$workspace/$host"
  tar -xzf "$study/raw/$host.tar.gz" -C "$workspace/$host"
  for sweep in paced-retry saturation; do
    python3 -B benchmarks/tune_segment_size.py verify "$workspace/$host/$sweep" || exit
  done
done
```
