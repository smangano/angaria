# Restore Milestone 5 integration evidence

Archive ID **`2026-11-30-milestone-5-integration-d5a0325`**. The archive holds the original measured cohorts, build and test logs, and any interrupted or failed attempts. The private archive path is configured locally. Use the [archive catalog](archive-catalog.json) to check each archived file's SHA-256 and byte count.

The sealed snapshot lists **9,859 payloads** totaling **10,458,982,252 bytes**. A separate pass rereads the archived copy and verifies each payload against the source size and digest.

From the archive root, `shasum -a 256 -c SHA256SUMS` on macOS or `sha256sum -c SHA256SUMS` on Linux rechecks the payload digests. The catalog also binds the archive index and `SHA256SUMS` itself.

Run the [common restoration command](../README.md#restore-archived-evidence) from the repository root. Set `ANGARIA_BENCHMARK_ARCHIVE` to the local directory for this archive ID. Pass `milestone-5-integration` as the first argument and `benchmarks/results/milestone-5-integration/archive-catalog.json` as the second. To restore one cohort, use its path after `benchmarks/results/` as the first argument. The command restores files under the ignored `benchmarks/results/milestone-5-integration/raw/` tree and checks every copy before publishing it locally.

Run each strict validator against the restored cohort directory. The verified plots and compact summaries in Git are convenient for review. Reconstructing a result requires its archived raw attempts.

| Cohort | Strict verification | Regenerate derived results |
| --- | --- | --- |
| Ordinary one-input | `python3 -B benchmarks/run_end_to_end.py verify "$cohort"` | Run the same command with `render` for tables and figures. |
| Fixed-total one/two inputs | `python3 -B benchmarks/matched_input_study.py verify "$cohort"` | Run with `summarize` for a regenerated summary. The [matched-input plotter](../../plot_matched_inputs.py) accepts verified `mac` and Linux ARM64 cohorts of the same revision. |
| Skewed Source selection | `python3 -B benchmarks/source_selection_study.py verify "$cohort"` | Run with `render` for summary plots. |
| Configured allowed loss | `python3 -B benchmarks/loss_study.py verify "$cohort"` | Run with `summarize` for a regenerated summary. |
| Completion cost guards | `python3 -B benchmarks/completion_guard_study.py verify "$cohort"` | The verifier checks original commands, executable identity, XML and cycle observations. |

The measured revision is `d5a0325465213be6bb9ecccd94a39fd2da298567`. Use `476b68954c2f9fece9b7adb6f9dc5d87d28fef03` for staging and `9b2e1aa0d1019dbb0f282e60151ae3246facb6c3` for `main` when rebuilding their adapters. Use the flags, dependency versions and affinity in the original manifests. Classic nanomsg is pinned to 1.3.0, commit `73e89d2ca28d11cbd39bb15e8d2e1edeb7eec68a`, with source archive SHA-256 `acf65c0ef312f431aa3c4cb114326781c999ec0c977067f3a1f0c81b5ec8710f`.

The restored `tools/` directory contains the launchers and analysis code. Once the strict cohort verifiers succeed, rebuild the comparative tables and plots into fresh output directories. The analysis helpers use Python 3.10 or later. The plotters need Matplotlib.

```sh
evidence=benchmarks/results/milestone-5-integration/raw
python3 -B "$evidence/tools/summarize.py" "$evidence/mac" "$evidence/neo" \
  "$evidence/tools/compare.py" /path/to/new/summary
python3 -B "$evidence/tools/plot_integration.py" \
  /path/to/new/summary/comparison-complete.json /path/to/new/figures --verified
```

For the paired macOS ARM64 ordinary confirmation, use the archived `tools/ordinary_confirmation.py` with `--head-root` pointing to an exact `0.5.9` checkout, followed by `verify "$evidence/mac/ordinary-confirmation"`. The separate high-credit tail analysis reads the verified original sidecars in that directory.

```sh
python3 -B "$evidence/tools/ordinary_credit_tail.py" "$evidence/mac/ordinary-confirmation"
python3 -B "$evidence/tools/ordinary_credit_phase.py" "$evidence/mac/ordinary-confirmation"
```

Reconstruct the analogous Linux ARM64 boundary analysis with the canonical, serial one-input cohorts. The repository argument supplies both measured commit objects.

```sh
python3 -B "$evidence/tools/ordinary_canonical_phase.py" --repo . \
  --base "$evidence/neo/accelerated-artifacts/main-public-send" \
  --candidate "$evidence/neo/accelerated-artifacts/candidate-public-send"
```

The `mac-prefault/` directory contains the private diagnostic patch and incremental Git bundle. The bundle's prerequisite is the stock `0.5.9` measured commit. Restore the diagnostic commit in a disposable checkout, then use `mac-prefault/ordinary_confirmation.py --head-root <diagnostic-checkout> verify "$evidence/mac-prefault/paired"` to reconstruct its paired IPC results. The setup and sequence checks use the restored archive directly.

```sh
python3 -B "$evidence/mac-prefault/verify_setup.py" "$evidence/mac-prefault"
python3 -B "$evidence/mac-prefault/prefault_phase.py" "$evidence/mac-prefault/paired"
```

Use `tools/plot_credit_boundaries.py` with the sequence-aligned JSON from the ordinary and eager-init analyses, then the output PNG filename, to rebuild the receipt-boundary figure.

For the macOS ARM64's targeted selector and loss confirmations, run `source_selection_study.py verify` on each `mac-weighted/skew-*/` cohort and `loss_study.py verify` on each `mac/loss-confirmation/pair-*/` cohort. The original drivers and exit logs are retained beside them. The optional loss duplicate check in `neo/NEO-LOSS-DUPLICATES.json` records the equality of original uncompressed trials and their compressed members. The archive preserves both copies and the interrupted stock fixed-total files.
