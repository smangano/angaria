# Step 10.4 five-process release walkthrough

The new walkthrough delivered all three recorded orders while the ephemeral telemetry Queue was full. The operator saw the Strategy producer reach three of its four configured record slots. The coordinator canceled Audit’s receive, confirmed all five role processes shut down, and retrieved the original three orders by Queue sequence after the processes exited. The ephemeral Queue reported that it had no retained history. [Walkthrough and configuration](../../../docs/trading-walkthrough.md)

## Whole-walkthrough wall time

| Host | Scenario | p50 wall time (ms) | p95 wall time (ms) |
| --- | --- | ---: | ---: |
| macOS ARM64 | Earlier walkthrough | 828.0 | 857.2 |
| macOS ARM64 | Release walkthrough | 897.8 | 927.8 |
| Linux ARM64 | Earlier walkthrough | 915.9 | 916.4 |
| Linux ARM64 | Release walkthrough | 1,016.1 | 1,016.7 |

The release walkthrough took a median **73.8 ms more per pair on macOS ARM64** (+8.9% median paired change) and **100.2 ms more on Linux ARM64** (+10.9%). We expected the expanded scenario to take longer because it adds telemetry sends and receives, operator subprocesses, cancellation, cooperative shutdown and replay. Both scenarios use the same executable and verify 16 accepted quotes, three orders, two executions and eight audit effects. The clock covers Session setup, process startup and replacement, orchestration, trace writes and effect verification. It measures the added work in the full demonstration. For per-message latency and completed-message throughput, see the separate transport measurements. [Public runtime transport measurements](../../../docs/public-runtime-performance.md)

Each host ran 20 timed pairs after one warmup pair. Scenario order alternated across timed pairs. macOS ARM64 used Apple M3 Ultra and Apple Clang 21.0. Linux ARM64 used Linux ARM64 Neoverse-N1 and GCC 11.4. The builds used strict Release with `-O3 -DNDEBUG`, warnings as errors and runtime diagnostics disabled. macOS ARM64 timing began after Spotlight activity subsided, with roughly 83% aggregate CPU idle at the start. Compare results within each host. [Measured source](https://github.com/smangano/angaria/commit/cda6a165f31af0598aef9c6e9137b18bbd890f31)

## Correctness and evidence

macOS ARM64’s strict suite passed 1,348 tests with one opt-in disk-capacity test skipped. Both hosts passed the earlier trading scenarios and the release walkthrough, and validated the release TOML through `angaria_config`.

The archived output verifies five live role processes, the rejected second telemetry send, all recorded order effects under telemetry pressure, credit return after Audit releases its borrowed view, and the capacity alert. It also verifies cooperative shutdown, the canceled receive, the retired ephemeral generation, and the original recorded publication identities and payload fields. [macOS ARM64 timing summary](mac-timings.json) · [Linux ARM64 timing summary](neo-timings.json) · [Evidence and restoration](ARCHIVE.md)
