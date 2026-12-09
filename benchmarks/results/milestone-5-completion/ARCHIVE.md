# Completion guard archive

The permanent maintainer archive is **`2026-11-30-step-5-7-completion`**. It contains **220 payloads / 78,450,172 bytes**, excluding its four index files. Every copied payload was checked against its original size/SHA256 and reread from the archive before finalization. The original acquisition controllers and the strengthened post-collection verifier both reconstructed all 18 collector process runs from the retained XML/stdout/build evidence on the archive. No timings were rerun during that check.

- `cohorts/mac`: three original baseline/candidate pairs (six measured runs).
- `cohorts/mac-confirmation`: three separate confirmation pairs (six measured runs).
- `cohorts/controller-functional-preflight`: six same-baseline controller checks, excluded from revision comparisons.
- `preparation`: standalone baseline preflight, configuration/build logs, environment preparation and object-comparison evidence.
- `source-evidence`: small incremental source bundles, exact generated version headers and the changed version-owning runtime object. Full source/binary/configuration hashes and retained binaries/static libraries also live inside each cohort’s provenance.
- `correctness`: the available final local correctness logs.
- `post-collection-verifier`: reviewed verifier/schema sources, nine-case local validation output and fresh strict reconstruction of the original archived cohorts. This supplement changes no original acquisition data or main archive index.

The [catalog](archive-catalog.json) provides the standard checkout-relative restore path, archive-relative path, byte count and SHA256 for every payload. Private mount locations and transport routes are not part of the public restoration contract.

## Restore and verify

Use the [common restoration command](../README.md#restore-archived-evidence). Set `ANGARIA_BENCHMARK_ARCHIVE` to the local archive root, its first argument to `milestone-5-completion`, and its second argument to `benchmarks/results/milestone-5-completion/archive-catalog.json`. This restores only catalog-listed files into ignored `raw/` paths and refuses differing existing bytes.

Then reconstruct the original evidence with the current stricter verifier:

```sh
python3 -B benchmarks/completion_guard_study.py verify \
  benchmarks/results/milestone-5-completion/raw/cohorts/mac
python3 -B benchmarks/completion_guard_study.py verify \
  benchmarks/results/milestone-5-completion/raw/cohorts/mac-confirmation
python3 -B benchmarks/completion_guard_study.py verify \
  benchmarks/results/milestone-5-completion/raw/cohorts/controller-functional-preflight
```

Verification checks original XML/exit status, workload/coverage, command-to-variant binding, pair order, source/runtime identity and retained source/build/binary hashes. Published summaries alone are insufficient. The per-cohort summary can be regenerated from `reconstruct()` followed by `summarize()` in the same helper; retain the initial and confirmation populations separately.

## Immutable index checksums

| Index | Bytes | SHA256 |
|---|---:|---|
| `MANIFEST.json` | 39643 | `94c2cd04ec691c749d3c0b93f5877fdbbbf6a3e8e07f023bb67a1f96a636193c` |
| `SHA256SUMS` | 24602 | `29f051599a169b616100e977d36d4cd329ab0a12616f2887cebf9f86df3bc96c` |
| `post-collection-verifier/MANIFEST.json` | 1622 | `fd2dc383dbc9b5c3e7ea8ade4bd9da54ec2f716279861185b55b75bb1e6d3e9e` |
| `post-collection-verifier/SHA256SUMS` | 897 | `7524c09e7b1b10da1c93ccbf35e02359cf0c013849551bf0dde01521fa003ede` |

The original acquisition controller is SHA256 `19ad6330a6c694cff113d650c1edad7d576b8e96b21242db0be181e4b797bd8c`; the reviewed post-collection verifier is `0b1ffd40c574a4c8610ba8036f3c80f9139345f229295e0cdbdfc7952ce42fda`. Both are retained. The measured implementation remains `8182fbee6e26d050167abbfa2e44e365e738f1b7`; stricter analysis introduced no new runtime or timing population.
