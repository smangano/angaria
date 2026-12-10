# Restore Step 7.5 producer credit evidence

Archive **`2026-12-02-step-7-5-bcbd531`** is in the maintainer Angaria benchmark archive. A readback verified all **564 payloads** totaling **283,921,789 bytes**, plus the checksum file and archive index. The [catalog](archive-catalog.json) records their SHA-256 digests.

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. Follow the [common restoration procedure](../README.md#restore-archived-evidence) with collection `milestone-7-credit-waits` and catalog `benchmarks/results/milestone-7-credit-waits/archive-catalog.json`. The restored files live under `benchmarks/results/milestone-7-credit-waits/raw/`. From the archive root, `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux verifies the stored payloads in place.

From the repository root, use the archived runner to reconstruct the cases from original producer and consumer rows. Figure rendering repeats raw verification of both qualification cohorts. The committed figure used Matplotlib 3.10.6.

```sh
raw="$PWD/benchmarks/results/milestone-7-credit-waits/raw"
runner="$raw/runner-source/credit_wait_study.py"
for host in mac Linux ARM64; do
  python3 -B "$runner" verify "$raw/$host/benchmarks/smoke" || exit
  python3 -B "$runner" verify "$raw/$host/benchmarks/qualification" || exit
done
PYTHONPATH="$raw/runner-source" python3 -B \
  "$raw/mac/benchmarks/setup/publishing_tail_confirmation.py" verify \
  "$raw/mac/benchmarks/publishing-tail-confirmation"
PYTHONPATH="$raw/runner-source" python3 -B \
  benchmarks/results/milestone-7-credit-waits/plot_credit_waits.py \
  "$raw/mac/benchmarks/qualification" \
  "$raw/neo/benchmarks/qualification" --output /tmp/angaria-step-7-5-credit.png
```

The archive includes the setup and toolchain logs, smoke and qualification attempts, earlier failed attempts, and strict CTest/JUnit evidence. The Git bundle under `raw/repository/` keeps the measured implementation based on staging commit `139d5d1`.
