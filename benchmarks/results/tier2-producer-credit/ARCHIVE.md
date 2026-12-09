# Hosted timing and correctness evidence

Archive ID **2026-12-08-tier2-producer-credit-2b9f378** preserves **303 files** from [GitHub Actions run 48203056208](https://github.com/smangano/angaria/actions/runs/48203056208) including original raw samples, sender and receiver transcripts, collected stdout and stderr, build records, and strict suite logs. The durable NAS copy was SHA-256 verified before replay. The SHA-256 of the archive checksum ledger is `af785b83b45b4af60db8a47d31b026ec3aa41feefb6c27397f0f06d1ef81cc34`.

The three timing jobs each completed and replayed 72 attempts for **216 verified attempts**. The frozen source commits and binary checksums are in the [manifests](provenance). [Strict suite status](provenance/strict-correctness.txt) and the GitHub job and artifact records are also retained.

To replay, set `ANGARIA_BENCHMARK_ARCHIVE` to the archive directory in the maintainer archive. From the root of this branch, verify the archive ledger, then reconstruct each host's summary from the raw attempts.

```sh
(cd "$ANGARIA_BENCHMARK_ARCHIVE" && shasum -a 256 -c SHA256SUMS)
for host in linux-x86-64 linux-arm64 macos-arm64; do
  python3 -B benchmarks/tier2_transport_ab.py verify \
    --output "$ANGARIA_BENCHMARK_ARCHIVE/48203056208-1/artifacts/timing-$host/cohort"
done
```

The verifier checks every raw attempt's checksum, replays the retained source or Publishing validator, and compares the reconstructed metrics and summary with the original records. To restore files to the ignored local raw directory, use the [common archive restoration instructions](../README.md) with collection `tier2-producer-credit` and this study's [catalog](archive-catalog.json).

Render from the verified summaries with Matplotlib.

```sh
cd benchmarks/results/tier2-producer-credit
python3 -B render.py producer-credit summaries results.png
python3 -B report_tables.py summaries TABLES.md
```
