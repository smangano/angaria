# Restore the Milestone 7 native qualification evidence

Archive **`2026-12-03-step-7-6-2290a41`** in the maintainer Angaria benchmark archive holds the original tuning and qualification attempts, including failures, plus local strict test results and build provenance. A SHA-256 readback verified **1,488 payloads** totaling **1,049,854,656 bytes**, along with the index and checksum file. [Archive catalog](archive-catalog.json) · [Benchmark report](REPORT.md)

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory. From the repository root, follow the [common restoration procedure](../README.md#restore-archived-evidence) with these arguments.

- Collection: `milestone-7-native-qualification`
- Catalog: `benchmarks/results/milestone-7-native-qualification/archive-catalog.json`

Verify the stored payloads in place with `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux. Run the archived verifier from the repository root after restoring the raw attempts. Figure generation uses Matplotlib and repeats raw verification.

```sh
results="$PWD/benchmarks/results/milestone-7-native-qualification"
raw="$results/raw"
for host in mac Linux ARM64; do
  for cohort in tuning/tuning-smoke tuning/native-smoke tuning/tuning-comparison \
      owner/tuning-comparison benchmarks/qualification; do
    python3 -B "$raw/runner-source/credit_wait_study.py" \
      verify "$raw/$host/$cohort" || exit
  done
done
python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/mac/owner/native-qualification"
python3 -B "$raw/runner-source/credit_wait_study.py" verify "$raw/neo/owner/tuning-smoke"
PYTHONPATH="$raw/runner-source" python3 -B "$raw/mac/confirmation/mac_tail_confirmation.py" \
  verify "$raw/mac/confirmation/cohort"
PYTHONPATH="$raw/runner-source" python3 -B "$results/plot_native_waits.py" \
  "$raw/mac/benchmarks/qualification" "$raw/neo/benchmarks/qualification" \
  --output-dir /tmp/angaria-step-7-6-plots
```

The bundled Git commits preserve the benchmarked source. Manifests retain the exact matched adapter, tool and executable hashes. Raw replay checks the producer and consumer rows, publication identities, sequences, payload hashes, applicable acknowledgments and benchmark process transcripts. [Independent Linux ARM64 replay result](provenance.json)
