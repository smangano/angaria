# Payload-work study evidence

The maintainer archive `2026-12-07-benchmark-overhead-f198eaa` contains eight bundles totaling 676,585,973 bytes. The outer catalog authenticates every bundle and both archive index files. The member ledger in each bundle authenticates each original file by path, byte count and SHA-256. There are 15,455 bundled files, including setup, actor, build and controller transcripts, original sidecars, failed attempts, profiler input and compiled worker provenance. [Catalog](archive-catalog.json) · [Measurement report](REPORT.md)

The first Linux ARM64 profile controller invocation failed before dispatch because the staged Python helper lacked the profiling hook. The next invocation completed all 16 stat and sampling trials, then failed converting the unsupported retired-branches counter. The raw transcripts retain both tracebacks. Offline replay reads the reported unsupported value, checks the available counters and reconstructs the original invocation's plan from its command. The additional cache and fault pass has eight trials. The first macOS ARM64 collector smoke predates the additional credit-window statistic. A second fresh smoke contains that statistic. The original inputs and outputs from both were retained.

The separate `2026-12-07-benchmark-overhead-validation-54226a9` supplement retains the final 0.10.6 build smoke, its local source delta, and the original archive replay log. Its 71 member files use the same verification procedure with `validation-catalog.json` and the supplement's archive directory. The supplement contains functional checks. The primary archive contains all measurements used in the performance comparisons. [Validation catalog](validation-catalog.json)

## Restore and replay

Set `ANGARIA_BENCHMARK_ARCHIVE` to the named archive directory and choose a new directory for unpacking. The replay requires Python 3 with Matplotlib and an LLVM symbolizer supporting JSON output. The published figures used Matplotlib 3.10.6. The source-line analysis used LLVM 22.1.2 and the archived ARM ELF with debug information.

```sh
study=benchmarks/results/benchmark-overhead
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
ANGARIA_BENCHMARK_PYTHON=python3 LLVM_SYMBOLIZER=llvm-symbolizer \
  bash "$study/replay.sh" /path/to/new-replay-directory
```

Replay verifies the original accepted and delivered rows, timestamp order, bounded credit, actor commands, process IDs, digests and acknowledgment rules. It checks the saturation calibration for every paced workload, reproduces the checked-in aggregate, and regenerates four figures. The profile replay checks barrier alignment, per-role counters, samples, build IDs and source attribution. Eight deliberately damaged evidence copies exercise the verifier. These operations read the restored archive inputs.

## Collect new measurements

Use a strict Release build with `-Wall -Wextra -Werror`, `ANGARIA_ENABLE_DIAGNOSTICS=OFF` and `ANGARIA_BUILD_IPC_COMPARISON=ON`. Build `angaria_loss_comparison`. Check host load and run one timing collection at a time per host. The script records before and after snapshots. Pass the producer and consumer CPU numbers on Linux. On macOS omit them. `full` includes the four-point rate curves and `confirm` runs the 75% paced control. For a historical comparison, measure the frozen benchmark revision and record its full commit in the manifest. [Timing source](https://github.com/smangano/angaria/commit/f198eaabf74565998a3cb40abcbaa77296fc822b)

```sh
study=benchmarks/results/benchmark-overhead
bash "$study/run-timing.sh" /absolute/build/angaria_loss_comparison /fresh/timings 'Linux ARM64' full 2 3
gh workflow run end-to-end-qualification.yml --ref BRANCH -f benchmark_overhead=true
```

Use a separate build with `-g -fno-omit-frame-pointer` for profiling. Run these commands sequentially with fresh output directories on a Linux host whose PMU supports the requested events. `--version` identifies the measured binary. ARM event names for the cache pass are listed in the driver. Capture the collector stream alongside each cohort.

```sh
bash benchmarks/run_with_log.sh /fresh/stat-record.log python3 -B "$study/profile.py" collect \
  /absolute/profile-build/angaria_loss_comparison /fresh/stat-record --cpus 2 3 --version 0.10.5 --kinds stat record
bash benchmarks/run_with_log.sh /fresh/cache.log python3 -B "$study/profile.py" collect \
  /absolute/profile-build/angaria_loss_comparison /fresh/cache --cpus 2 3 --version 0.10.5 --kinds cache
```

The macOS ARM64 diagnostic used `overhead.py collect` with `--compare-start --cases mixed-64-to-1024 --credits 64 --intervals-ns 2127 --rounds 6 --messages 8192 --warmup 512`. It held the precomputed worker and absolute offer rate fixed while alternating the start wait. [Diagnostic source](https://github.com/smangano/angaria/commit/54226a90d80594e99462080ba00c73cc84d96dca)
