# Raw evidence and restoration

Archive ID: **`2026-11-29-step-5-6-local`**. The archive location is configured locally and is not recorded here. The checked-in [catalog](archive-catalog.json) maps every omitted payload to its archive-relative path, byte count and SHA-256. It also binds each immutable phase's `MANIFEST.json` and `SHA256SUMS` hashes. Reports, figures, compact measurements and source/build provenance remain in Git; raw attempts, binaries and source snapshots are archive-only.

## Retained populations

| Archive phase | Population | Candidate runtime |
| --- | --- | --- |
| `initial` | 192 timed attempts plus five functional preflight profiles | `3e3ff4d` |
| `final` | 192 routing-revision attempts plus 40 focused confirmation attempts | `5c63acd` |
| `optimized-probe` | 20 macOS ARM64 one-input None/nanomsg pilot attempts | `f733e66` |
| `consumer-fast-path` | 192 final broad attempts, three alternating source rotations per host | `f733e66` |
| `consumer-fast-path-confirmation` | 20 Linux one-input None/nanomsg confirmation attempts, plus final local validation logs | `f733e66` |

The total is **656 timed attempts plus five functional preflight profiles**. All trials completed and passed strict raw reconstruction. The compact [confirmation summary](confirmation-metrics.json) covers all 80 focused confirmation/pilot attempts and retains their original cohort/archive hashes. It does not pool them into the broad tables.

The five immutable phases retain **1,504 payloads / 241,737,555 bytes**, all independently reread from the archive and checked against their size/SHA-256 before publication. Phase index hashes are in the catalog. The last phase also retains final local build/test logs and the confirmation-analysis source.

The directory named `final` is the historical name of the routing-revision campaign. It is not the final measured runtime. All staging controls use runtime parent `9e3832a` with benchmark-only overlay `329c6d5`. Original source snapshots and patches preserve that local overlay without requiring its Git object to remain available remotely. Full original manifests, raw attempts, build evidence and library/executable hashes stay with each cohort.

Every original attempt is retained, including scheduling outliers and unfavorable results. Superseded runs and focused confirmations remain separate from the final three-run population. Nothing is trimmed, pooled into a replacement campaign or removed from Git history. Both the collector and figure script reconstruct original raw sidecars before accepting reports; summaries are not a substitute for those inputs.

## Restore and verify

Use the [common restoration command](../README.md#restore-archived-evidence), with `ANGARIA_BENCHMARK_ARCHIVE` pointing to this archive's local root. Set its first argument to `milestone-5-allowed-loss` and second argument to `benchmarks/results/milestone-5-allowed-loss/archive-catalog.json`. This restores only catalog-listed payloads under the ignored `benchmarks/results/milestone-5-allowed-loss/raw/` directory, preserving their archive-relative layout. It verifies size/hash and refuses to overwrite different existing bytes. It does not copy old reports over current reports.

For a small verification, restore only `milestone-5-allowed-loss/raw/consumer-fast-path/cohorts/neo-loss-r1`, then run:

```sh
python3 -B benchmarks/loss_study.py verify \
  benchmarks/results/milestone-5-allowed-loss/raw/consumer-fast-path/cohorts/neo-loss-r1
```

After restoring the full collection, regenerate the historical broad comparisons and figures with Python and Matplotlib:

```sh
MPLCONFIGDIR=/tmp/angaria-loss-mpl python3 -B benchmarks/plot_loss_qualification.py \
  benchmarks/results/milestone-5-allowed-loss/raw \
  /tmp/angaria-loss-regenerated \
  --initial-directory initial \
  --final-directory consumer-fast-path/cohorts
```

The script verifies all cohort manifests and raw archive hashes, recomputes each original report, checks source/build compatibility across grouped rotations and derives actual-activity throughput from authenticated DONE transcripts. It leaves the frozen cohort reports unchanged. Output contains the comparison CSV, compact measurements, deduplicated provenance and PNG/SVG figures. The CSV identifies the number of runs supporting each p99; low-delivery loss runs may have no supported tail.

For standalone historical collection, use the archived source and pinned dependencies. A new host, source, workload or benchmark adapter creates a new study. Hosted CI test artifacts are temporary validation records, not the permanent store for these local raw measurements.
