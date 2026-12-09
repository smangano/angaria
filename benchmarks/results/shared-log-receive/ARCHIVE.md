# Shared-log receive evidence and reproduction

benchmark archive `2026-12-07-shared-log-receive-4416ed0` contains the macOS ARM64 and Linux ARM64 timing cohorts, the two frozen native workers for each host, original actor samples and transcripts with stderr, strict correctness logs, source and compiler provenance, and the controller output. The four payloads total 920,956,936 bytes. The host bundles have independent per-file SHA-256 ledgers. The macOS ARM64 tar also contains AppleDouble filesystem metadata. Replay verifies its file markers and associations and authenticates the metadata with the bundle checksum. The Linux ARM64 archive retains the first candidate build failure, when CMake was absent from the shell path, and the associated setup traceback. The successful retry used the executable from the frozen build's cache. [Checksum catalog](archive-catalog.json) · [Report](REPORT.md)

Use Python 3.12 or newer, NumPy 1.26.4 and Matplotlib 3.10.6. The original figures use the Agg backend and DejaVu Sans. Run from the experiment checkout and use a fresh scratch directory for each replay.

```sh
study=benchmarks/results/shared-log-receive
archive="${ANGARIA_BENCHMARK_ARCHIVE:?Set the directory for archive 2026-12-07-shared-log-receive-4416ed0}"
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
python3 -B "$study/replay.py" /path/to/fresh-replay-directory
```

Replay checks the bundle and original member hashes, the loaded code inputs and binary identities, both test reports, and the executed worker commands and process barriers. It independently reconstructs each packet digest, then checks accepted counts, per-input order, identities, delivery and acknowledgment from the raw sidecars. It regenerates the metric JSON and both PNGs and compares them byte-for-byte.

To collect again, configure Release with `ANGARIA_BUILD_IPC_COMPARISON=ON` and diagnostics disabled. Build and freeze `angaria_source_selection_comparison` at `4416ed07f305c8f2f1319df1d105f6a583f10c52`, then apply [the candidate patch](cached-direct-route.patch) and rebuild into a second frozen copy. Use the same flags for both. The candidate changes only the two runtime source files, their private header and the focused test. Take a host load sample before each timed cohort. Keep worker binaries and per-trial logs until every attempt is archived.

```sh
python3 -B "$study/collect.py" shared-formal "$stock" "$candidate"
python3 -B "$study/collect.py" shared-confirm "$stock" "$candidate" --cohort confirm
python3 -B "$study/collect.py" shared-control "$stock" "$stock" --cohort control
```

On Linux ARM64 the runs add `--pin`, which assigns the consumer to CPU 3, the first producer to CPU 2, and any other producers to CPUs 4 through 10. The original macOS ARM64 workers were unpinned. Use `benchmarks/run_with_log.sh` to retain the controller's stdout and stderr.
