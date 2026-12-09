# PR #133 benchmark archive and replay

Archive ID `2026-12-09-pr133-matched-f8e64a5` contains the dedicated macOS ARM64 and Linux ARM64 runs. Each host bundle retains the 450 measured IPC attempts, 90 smoke attempts, 72 operator observations, original per-process timing samples and transcripts, the machine load snapshot, and build provenance. A separate macOS bundle retains all 36 QueueFull confirmation attempts. Each raw attempt has a recorded SHA-256 in its cohort manifest. [Archive checksum catalog](benchmark-evidence.json)

| Dedicated system | OS | CPU | RAM | Release compiler |
| --- | --- | --- | ---: | --- |
| macOS ARM64 | macOS 27.2 (26B123) | Apple M3 Ultra, 32 physical cores | 512 GiB | Apple Clang 21.0.0 |
| Linux ARM64 | Ubuntu 22.04.5 LTS | ARM Neoverse-N1, 128 physical cores, up to 2.60 GHz | 93 GiB visible to the OS | GCC 11.4.0 |

Both revisions used `-O3 -DNDEBUG -Wall -Wextra -Werror`, with diagnostics and Cachegrind instrumentation disabled. The classic nanomsg 1.3.0 source pin and actual linked archive hash are preserved. The fixed and ephemeral cohorts used the checked-in Source comparison worker. The text and mixed cohorts used the same [frozen FIX/JSON fixture adapter](https://github.com/smangano/angaria/tree/d5c13c73c30f2dd50a8dfff7207370d665565444/benchmarks) built with the flags and libraries of each measured revision. The same public operator worker was compiled against the two static libraries. The tool bundle preserves the adapter, compile and link drivers, collection programs, and replay tools.

## Restore and regenerate

From the Angaria repository root, point `ANGARIA_BENCHMARK_ARCHIVE` to the archived cohort. The replay uses the raw worker records and transcripts to recheck commands, CPU placement, message bytes, completion accounting, and latency. It also checks the per-attempt hashes and provenance file membership. It reconstructs the plotted medians from those verified observations. The operation does not need the original measurement hosts.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-pr133-replay.XXXXXX")
mkdir "$scratch/tools" "$scratch/macos-arm64" "$scratch/linux-arm64"
tar -xzf "$archive/benchmark-tools.tar.gz" -C "$scratch/tools"
for host in macos-arm64 linux-arm64; do
  tar -xzf "$archive/$host.tar.gz" -C "$scratch/$host"
  for cohort in core text; do
    python3 -B "$scratch/tools/angaria-pr133-benchmark.py" verify "$PWD" \
      "$scratch/tools/angaria-pr133-text-overlay" "$scratch/$host/$cohort" --jobs 4
  done
done
tar -xzf "$archive/macos-arm64-queuefull-repeat.tar.gz" -C "$scratch/macos-arm64"
python3 -B benchmarks/tier2_transport_ab.py verify --output "$scratch/macos-arm64/queuefull-repeat"
python3 -B "$scratch/tools/angaria-pr133-replay.py" "$PWD" \
  "$scratch/macos-arm64/operator" "$scratch/linux-arm64/operator"
python3 -B benchmarks/results/milestone-10-independent-review/render_benchmarks.py \
  "$scratch" "$scratch/figures"
```

The smoke cohorts can be checked with the same replay command using `smoke-core` and `smoke-text` as the cohort names. Figure regeneration requires Matplotlib.

[Matched benchmark report](BENCHMARKS.md) · [Original remediation report](REPORT.md)
