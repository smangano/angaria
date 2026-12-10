# Step 10.1 operator inspection cost

Batching current ownership checks cuts the median time to observe 16 Tasks by about 92% and 64 Tasks by about 98% on both hosts. The benchmark expects the batch to reduce whole-catalog work as the Task count grows. The one-Task median is comparable. Its batch p99 was higher in both runs on both hosts. Use the point API when checking a single known Task.

The timed operation returns every Task's current ownership information from one Session. The control loops over the existing point API, and the candidate calls `Registry::task_statuses()` once. The batch loads the Task catalog once and checks the same native ownership rules. Each fixture has one live Process owner and the remaining Tasks are registered and offline. The native tests separately cover a live Thread and its parent. The timer excludes Session setup, attaching the observer, equality checks, and writing samples. Each cell has 120 paired samples after one warmup pair. The order alternates, and every result is compared field by field.

Both hosts used strict Release builds with diagnostics disabled for timing. macOS ARM64 is Apple M3 Ultra on macOS 27.2 with Apple Clang 21.0.0. Linux ARM64 is Linux ARM64 on Neoverse-N1 with GCC. Spotlight and media analysis were active at the initial macOS ARM64 preflight, so we rechecked load before running. The timed runs' surrounding snapshots showed roughly 66–75% of CPU capacity idle. Comparisons are paired within each host and run. [Measured source](https://github.com/smangano/angaria/commit/4045118be654297f381b42c1297f58a05ce9b311)

| Host | Run | Tasks | Point p50 (µs) | Batch p50 (µs) | Point p99 (µs) | Batch p99 (µs) | Median paired batch Δ |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Initial | 1 | 30.00 | 30.12 | 35.83 | 41.00 | +0.07% |
| macOS ARM64 | Initial | 16 | 510.40 | 38.85 | 605.42 | 61.12 | -92.66% |
| macOS ARM64 | Initial | 64 | 4,092.98 | 77.54 | 4,286.29 | 88.67 | -98.10% |
| macOS ARM64 | Confirmation | 1 | 25.96 | 25.85 | 28.12 | 31.04 | +0.16% |
| macOS ARM64 | Confirmation | 16 | 537.31 | 39.50 | 622.50 | 47.54 | -92.65% |
| macOS ARM64 | Confirmation | 64 | 4,088.94 | 77.04 | 4,238.62 | 106.50 | -98.11% |
| Linux ARM64 | Initial | 1 | 54.16 | 54.12 | 114.52 | 140.68 | -0.13% |
| Linux ARM64 | Initial | 16 | 1,258.68 | 94.40 | 1,273.32 | 103.80 | -92.50% |
| Linux ARM64 | Initial | 64 | 12,227.73 | 242.92 | 12,291.89 | 253.64 | -98.01% |
| Linux ARM64 | Confirmation | 1 | 53.60 | 53.50 | 114.16 | 134.60 | -0.22% |
| Linux ARM64 | Confirmation | 16 | 1,316.42 | 99.80 | 1,333.36 | 104.16 | -92.42% |
| Linux ARM64 | Confirmation | 64 | 12,258.15 | 242.56 | 12,294.09 | 253.00 | -98.02% |

A strict diagnostics-enabled macOS ARM64 build passed 40 focused tests and the full suite with 1,338 passed and one opt-in disk-capacity test skipped. The diagnostics test establishes that the batch performs one Task slot scan. The release walkthrough also passed on Linux ARM64. It checks observation through process replacement, compares topology against the public Registry lesson, verifies recorded and ephemeral limits, and checks that the healthy Session's files retain their bytes after inspection. [Operator contract](../../../docs/operator-inspection.md) · [Evidence and replay](ARCHIVE.md)
