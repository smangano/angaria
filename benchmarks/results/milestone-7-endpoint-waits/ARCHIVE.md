# Restore Step 7.4 endpoint-wait evidence

Archive **`2026-12-02-step-7-4-2e48d8f`** is in the maintainer Angaria benchmark archive. The [catalog](archive-catalog.json) records byte counts and SHA-256 digests for the stored payloads, checksum file and archive index.

An independent archive readback verified all **630 payloads**, totaling **311,617,027 bytes**.

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-7-endpoint-waits` and catalog `benchmarks/results/milestone-7-endpoint-waits/archive-catalog.json`. The restored tree lives under `benchmarks/results/milestone-7-endpoint-waits/raw/`. Verify the stored payloads in place with `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux, run from the archive root.

Use the archived runner to reconstruct the benchmark summaries and regenerate the figure. Rendering requires Matplotlib and repeats raw verification of both host cohorts.

```sh
raw="$PWD/benchmarks/results/milestone-7-endpoint-waits/raw"
runner="$raw/runner-source/endpoint_wait_study.py"
for host in mac Linux ARM64; do
  python3 -B "$runner" verify "$raw/$host/benchmarks/smoke" || exit
  python3 -B "$runner" verify "$raw/$host/benchmarks/qualification" || exit
done
PYTHONPATH="$raw/runner-source" python3 -B \
  "$raw/mac/benchmarks/setup/receive_spin_control.py" verify \
  "$raw/mac/benchmarks/qualification" "$raw/mac/benchmarks/spin-control"
python3 -B "$runner" render "$raw/mac/benchmarks/qualification" \
  "$raw/neo/benchmarks/qualification" --output /tmp/angaria-step-7-4-waits.png
```

The archive retains original attempts, setup and build logs, reviewer diagnostics, and strict CTest transcripts and JUnit files for both hosts. The Git bundles under `raw/repository/` preserve the measured implementation and subsequent qualification fixes as a chain from staging commit `9171f24`.
