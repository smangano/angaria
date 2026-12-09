# Hosted timing and correctness evidence

Archive ID **2026-12-08-tier2-fanout-validation-2b9f378** preserves **375 files** from [GitHub Actions run 48203054622](https://github.com/smangano/angaria/actions/runs/48203054622) including original raw samples, sender and receiver transcripts, collected stdout and stderr, build records, and strict suite logs. The durable NAS copy was SHA-256 verified before replay. The SHA-256 of the archive checksum ledger is `1764971a452103eb25682c2fc66145f31dc091f273a06aa2c2d632e27617788a`.

The three timing jobs each completed and replayed 96 attempts for **288 verified attempts**. The frozen source commits and binary checksums are in the [manifests](provenance). [Strict suite status](provenance/strict-correctness.txt) and the GitHub job and artifact records are also retained.

To replay, set `ANGARIA_BENCHMARK_ARCHIVE` to the archive directory in the maintainer archive. From the root of this branch, verify the archive ledger, then reconstruct each host's summary from the raw attempts.

```sh
(cd "$ANGARIA_BENCHMARK_ARCHIVE" && shasum -a 256 -c SHA256SUMS)
for host in linux-x86-64 linux-arm64 macos-arm64; do
  python3 -B benchmarks/tier2_transport_ab.py verify \
    --output "$ANGARIA_BENCHMARK_ARCHIVE/48203054622-1/artifacts/timing-$host/cohort"
done
```

The verifier checks every raw attempt's checksum, replays the retained source or Publishing validator, and compares the reconstructed metrics and summary with the original records. To restore files to the ignored local raw directory, use the [common archive restoration instructions](../README.md) with collection `tier2-fanout-validation` and this study's [catalog](archive-catalog.json).

Render from the verified summaries with Matplotlib.

```sh
cd benchmarks/results/tier2-fanout-validation
python3 -B render.py fanout-validation summaries results.png
python3 -B report_tables.py summaries TABLES.md
```
