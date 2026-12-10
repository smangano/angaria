# QueueFull yield cadence evidence

The cohort `2026-12-09-pr133-yield-after-n` preserves **392 measured trials and 6,422,528 deliveries** across the dedicated macOS ARM64 and Linux ARM64 systems. It also preserves 42 smoke attempts, focused helper test output, worker stdout and stderr, per-attempt timing samples, setup and control transcripts, the experiment patch, original compiler and link commands, and process load snapshots. Both original comparison workers and the probe are identified by executable and runtime library hashes. [Checksum catalog](evidence.json)

| Dedicated system | OS | CPU | RAM | Compiler |
| --- | --- | --- | ---: | --- |
| macOS ARM64 | macOS 27.2 (26B123) | Apple M3 Ultra, 32 physical cores | 512 GiB | Apple Clang 21.0.0 |
| Linux ARM64 | Ubuntu 22.04.5 LTS | ARM Neoverse-N1, 128 physical cores, up to 2.60 GHz | 93 GiB visible to the OS | GCC 11.4.0 |

Each benchmark uses strict Release flags and ordinary static linkage. The modified worker links against the exact PR runtime archive. The macOS operating system's indexing process occupied about one core during the run. Interleaved same-binary runs show the observed variation. The Linux producer and consumer were pinned to different cores. Both hosts passed 14 focused IPC helper tests, including the yield cadence and its edge intervals.

## Reconstruct the report

Run from the repository root, with Matplotlib installed. Point `ANGARIA_BENCHMARK_ARCHIVE` to the cohort. Replay restores the original worker samples, verifies the exact commands and requested CPU placement where pinned, checks all attempt checksums, and reconstructs metrics independently of the report.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-yield-replay.XXXXXX")
for platform in macos-arm64 linux-arm64; do
  mkdir "$scratch/$platform"
  tar -xzf "$archive/$platform.tar.gz" -C "$scratch/$platform"
  for cohort in smoke full; do
    python3 -B "$scratch/$platform/study.py" replay "$PWD" "$scratch/$platform/$cohort" --jobs 4
  done
done
mkdir "$scratch/charts"
python3 -B benchmarks/results/queuefull-yield-after-n/render_yield_study.py \
  "$scratch/macos-arm64/full/verified.json" "$scratch/linux-arm64/full/verified.json" "$scratch/charts"
```

The benchmark worker accepts `--queue-full-yield-after 1` through `4` for these runs. The option applies to `ephemeral-none`. The ordinary benchmark behavior yields after every rejection by default.

[Results and figures](REPORT.md)
