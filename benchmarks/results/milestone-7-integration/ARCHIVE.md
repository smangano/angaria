# Restore the Milestone 7 integration evidence

Archive **`2026-12-05-m7-integration-7cf8144`** contains the fresh macOS ARM64 runs, background-load samples, strict test output, build provenance, the exact benchmark runner and the Step 7.6 revalidation logs. Independent SHA-256 readback verified **546 payloads** totaling **389,054,101 bytes**, plus the index and checksum file. [Archive catalog](archive-catalog.json) · [Integration report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. Restore `milestone-7-integration` using `benchmarks/results/milestone-7-integration/archive-catalog.json` and the [common restoration procedure](../README.md#restore-archived-evidence).

From the repository root, replay the smoke, the six-round comparison and the eight-round confirmation. The renderer requires Matplotlib and verifies the original samples and transcripts before plotting.

```sh
study="$PWD/benchmarks/results/milestone-7-integration"
raw="$study/raw"
python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/mac/smoke"
for cohort in qualification confirmation; do
  PYTHONPATH="$raw/runner-source" python3 -B "$study/plot_integration.py" \
    "$raw/mac/$cohort" "/tmp/angaria-m7-mac-$cohort.png" || exit
done
```

The Step 7.6 input collections retain their original paths and checksums. Use the [Step 7.6 archive guide](../milestone-7-native-qualification/ARCHIVE.md) to restore and verify the macOS ARM64 and Linux ARM64 qualification cohorts and the macOS ARM64 confirmation.
