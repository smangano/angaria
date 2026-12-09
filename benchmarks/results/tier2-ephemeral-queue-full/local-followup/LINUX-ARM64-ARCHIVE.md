# Linux ARM64 QueueFull follow-up evidence

The Angaria maintainer archive **2026-12-08-tier2-queuefull-local-neo-2b9f378** preserves all 108 attempts, original timing and build output, CPU snapshots, both transfer attempts and the transfer checksum. Its **185 payloads** and both index files were SHA-256 verified. The SHA-256 of the archive checksum ledger is `47e61f542ee2195538fac504364cf89400d65493e44d4ee12dffb0cb2d13c88a`.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the Linux ARM64 archive directory and run from this experiment branch's repository root.

```sh
(cd "$ANGARIA_BENCHMARK_ARCHIVE" && shasum -a 256 -c SHA256SUMS)
result=benchmarks/results/tier2-ephemeral-queue-full/local-followup
bash "$result/replay.sh" "$ANGARIA_BENCHMARK_ARCHIVE" /path/to/fresh-replay-logs Linux ARM64
python3 -B "$result/summarize.py" "$ANGARIA_BENCHMARK_ARCHIVE" \
  benchmarks/results/tier2-ephemeral-queue-full/summaries/linux-arm64.json "$result/neo-summary.json" --platform Linux ARM64
python3 -B "$result/render_linux_arm64.py" "$result/neo-summary.json" "$result/linux-arm64-results.png"
```

The raw checker verifies the checksums, retained actor transcripts, and the complete accepted and delivered message identities before rebuilding metrics. To restore evidence into the ignored local raw directory, use [the common restoration instructions](../../README.md) with this [archive catalog](neo-archive-catalog.json).
