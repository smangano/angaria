# Receipt-page evidence and reproduction

The maintainer archive `2026-12-07-receipt-page-experiment-19c6277` contains **10 SHA-256-verified bundles, 245,079,475 bytes and 3,315 member files**. Each bundle has its own member inventory, sizes and SHA-256 hashes. The archive retains the baseline and candidate executables, compiler flags, source delta, all original actor sidecars and transcripts, perf.data, map and process-stat snapshots, progress-file headers, resource measurements, native load snapshots and correctness logs. [Catalog](archive-catalog.json) · [Performance report](REPORT.md)

The collection includes 80 headline timing attempts, 16 long timing attempts, 24 Neo trace or uninstrumented control attempts, and 96 startup READY observations across 48 fresh Sessions. Separate Mac smoke attempts are preserved. The first startup smoke was denied access to `ps`. The second exposed the probe's expectation for its intentional end-of-input. Their original combined controller traceback streams and provenance are archived. The formal Neo controller exited successfully with empty combined output. Separate controller streams were unavailable for that invocation. Each actor has its own stdout and stderr.

## Restore and verify

From the repository root, point `ANGARIA_BENCHMARK_ARCHIVE` at the named archive directory. Choose a new scratch directory for extraction and figure generation. Replay uses Python 3 and Matplotlib. The published figures used Matplotlib 3.10.6.

```sh
study=benchmarks/results/receipt-page-experiment
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
ANGARIA_BENCHMARK_PYTHON=python3 bash "$study/replay.sh" /path/to/new-replay-directory
```

Replay checks the native perf sample addresses and timestamps against mapped file identities, receipt offsets, raw producer and consumer rows, and independent process fault counts. It reconstructs the timing, startup and long-stream summaries, compares them with the published JSON and regenerates five figures. For the candidate's functional coverage it checks the original progress, storage and reopen suite logs on each host.

## Repeat the experiment

Create a clean source archive from `19c627761af98218015f7a962025daf668f3302d`. The build helper takes a fresh output directory, an absolute source archive path, the candidate patch, a CMake cache identifying the available toolchain and dependencies, and a parallel build count. It builds stock, freezes the executable and build metadata, applies the patch to the isolated source, and rebuilds in place. Both workers use Release, warnings as errors and runtime diagnostics disabled.

```sh
study=benchmarks/results/receipt-page-experiment
git archive --format=tar.gz --output=/fresh/base-source.tar.gz 19c627761af98218015f7a962025daf668f3302d \
  -- . ':(exclude)benchmarks/results/**'
bash "$study/build-pair.sh" /fresh/pair /fresh/base-source.tar.gz "$PWD/$study/bounded-prefix.patch" /path/to/CMakeCache.txt 8
base=/fresh/pair/baseline/angaria_loss_comparison
candidate=/fresh/pair/candidate/angaria_loss_comparison
bash benchmarks/run_with_log.sh /fresh/timing.log python3 -B "$study/paired.py" collect \
  "$base" "$candidate" /fresh/timings --host-label Neo --fixed-interval-ns 4009 --mixed-interval-ns 5222 --cpu-pair 2 3
bash benchmarks/run_with_log.sh /fresh/long.log python3 -B "$study/paired.py" collect \
  "$base" "$candidate" /fresh/long --host-label Neo --fixed-interval-ns 4009 --mixed-interval-ns 5222 \
  --cpu-pair 2 3 --long-mixed --messages 131072
bash benchmarks/run_with_log.sh /fresh/startup.log python3 -B "$study/startup.py" /fresh/pair /fresh/startup
```

The Mac timing runs used 1,485 ns fixed and 2,127 ns mixed with no CPU pinning. Linux trace collection requires a task-accessible perf major-fault event, the monotonic sample clock and valid actor CPU placement. Run it separately from ordinary timing. Both builds also ran uninstrumented controls.

```sh
bash benchmarks/run_with_log.sh /fresh/baseline-trace.log python3 -B "$study/fault_trace.py" \
  "$base" /fresh/fault-baseline-01 --pair-source /fresh/pair/source
bash benchmarks/run_with_log.sh /fresh/candidate-trace.log python3 -B "$study/fault_trace.py" \
  "$candidate" /fresh/fault-candidate-01 --pair-source /fresh/pair/source
```

The initial attribution used the previous study's archived debug-symbol worker. Its separate raw cohort is `fault-trace-01`. The optimized stock and candidate cohorts supplied the patch comparison. [Previous profiling evidence](../benchmark-overhead/ARCHIVE.md)
