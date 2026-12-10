# Restore Step 6.2 benchmark evidence

Archive ID **`2026-11-30-step-6-2-7ae3e91`**. The permanent copy is in the maintainer's Angaria benchmark archive. The [catalog](archive-catalog.json) records the path, byte count and SHA-256 of every preserved payload and binds the archive index and checksum file.

The primary evidence contains **1,458 payloads** totaling **15,566,702 bytes**. A separate pass reread the archived copy and matched the size and SHA-256 of every payload.

Set `ANGARIA_BENCHMARK_ARCHIVE` to the local directory for that archive ID. Follow the [common restoration procedure](../README.md#restore-archived-evidence), passing `milestone-6-private-publishing` and `benchmarks/results/milestone-6-private-publishing/archive-catalog.json`. The source tree restores under `benchmarks/results/milestone-6-private-publishing/raw/`. `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux rechecks the archive from its root.

After restoration, reconstruct both main cohorts from the original command, stdout, XML and result files. The archived verifier compares the reconstructed summaries with the published population.

```sh
evidence=benchmarks/results/milestone-6-private-publishing/raw
python3 -B "$evidence/mac/campaign/measurements/qualify_m62.py" verify "$evidence/mac/campaign/measurements"
python3 -B "$evidence/neo/campaign/measurements/qualify_m62.py" verify "$evidence/neo/campaign/measurements"
python3 -B "$evidence/mac/append-confirmation/confirm_m62.py" verify "$evidence/mac/append-confirmation"
python3 -B "$evidence/neo/queue-confirmation/confirm_m62.py" verify "$evidence/neo/queue-confirmation"
```

The original commands, preflights, build inputs and correctness logs are retained beside the measurement directories. The exact staging and candidate commits are recorded in both manifests and the [report](REPORT.md). The archived timings are local component evidence for those sources and hosts.

## Reopen diagnosis

Archive **`2026-11-30-step-6-2-reopen-diagnosis-7ae3e91`** holds the separate Linux ARM64 ablations, timed phase instrumentation and allocation traces. Restore it separately using the [diagnostic catalog](diagnostic-archive-catalog.json) and the same common restoration procedure. It restores under `raw/reopen-diagnosis/` beside the original cohorts. Pass both verified main `summary.json` files and an output PNG to `raw/reopen-diagnosis/tools/plot_m62_publishing.py` to regenerate the final figure with Matplotlib.

This second archive contains **1,070 payloads** totaling **6,156,758 bytes**. A separate size and SHA-256 reread passed for every payload. The instrumented source changes, object substitution proof, original failed tracer attempts and same-binary allocator environments are preserved beside the raw results. Reconstruct the six timed cohorts and the default/controlled allocation routes as follows.

```sh
diagnostic="$evidence/reopen-diagnosis/neo"
for cohort in index-contrast graft-contrast; do
  python3 -B "$diagnostic/driver/diagnose_reopen.py" verify "$diagnostic/$cohort"
done
python3 -B "$diagnostic/driver/phase_measure.py" verify "$diagnostic/phase-contrast"
for cohort in setup-contrast allocator-1048576-contrast allocator-32768-contrast; do
  python3 -B "$diagnostic/reopen-setup-driver/phase_setup_measure.py" verify "$diagnostic/$cohort"
done
python3 -B "$diagnostic/reopen-setup-driver/verify_allocator_routes.py" "$diagnostic/preparation" \
  | cmp - "$diagnostic/preparation/allocator-routes-reconstructed.json"
```

## Allocation origin

Archive **`2026-11-30-step-6-2-reopen-origin-7ae3e91`** holds the caller-specific padding experiment. The [catalog](reopen-origin-archive-catalog.json) records **156 payloads** totaling **43,132,287 bytes**. A separate reread matched their sizes and SHA-256 hashes. Restore it separately as `raw/reopen-origin/neo` using the same procedure. The trace labels use `R` for arena reuse, `M` for mmap and `G` for arena growth. Tracing and padding are diagnostic only.

```sh
cd "$evidence/reopen-origin/neo"
python3 -B summarize-sites.py baseline candidate consumer-options writer-state \
  reader-state source-options make-lambda make-source options states all \
  baseline-1 baseline-2 baseline-3 candidate-1 candidate-2 candidate-3 \
  options-1 options-2 options-3 states-1 states-2 states-3 \
  | awk '/ allocation events|^423936/' | cmp - routes.txt
```
