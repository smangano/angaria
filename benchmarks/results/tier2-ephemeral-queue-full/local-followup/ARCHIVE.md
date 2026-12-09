# macOS ARM64 QueueFull follow-up evidence

The Angaria maintainer archive **2026-12-08-tier2-queuefull-local-mac-2b9f378** preserves the results for all 132 attempts, including raw samples, actor transcripts, collection and verification logs, background-load snapshots, and the original send-function disassembly. Its 250 payloads and both archive index files were SHA-256 verified. The SHA-256 of the archive checksum ledger is `3230cddc3023af018d4641f861edce7e8f52881d54e546e28cf98f9d14c07a4b`.

Set `ANGARIA_BENCHMARK_ARCHIVE` to that archive directory. Run these commands from this experiment branch's repository root.

```sh
(cd "$ANGARIA_BENCHMARK_ARCHIVE" && shasum -a 256 -c SHA256SUMS)
result=benchmarks/results/tier2-ephemeral-queue-full/local-followup
bash "$result/replay.sh" "$ANGARIA_BENCHMARK_ARCHIVE" /path/to/fresh-replay-logs
python3 -B "$result/summarize.py" "$ANGARIA_BENCHMARK_ARCHIVE" \
  benchmarks/results/tier2-ephemeral-queue-full/summaries/macos-arm64.json "$result/summary.json"
python3 -B "$result/render.py" "$result/summary.json" "$result/results.png"
```

The raw verifier recomputes each attempt's checksums and payload identity and rebuilds its metrics before comparing them with the retained results. For a worktree copy of the raw evidence, use [the common restoration procedure](../../README.md) with collection `tier2-ephemeral-queue-full/local-followup` and the [archive catalog](archive-catalog.json).
