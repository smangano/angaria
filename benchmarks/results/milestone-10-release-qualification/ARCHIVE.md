# Native release qualification evidence

The maintainer archive `2026-12-07-step-10-5-8d756de` contains **639 SHA-256-verified payloads** totaling **330,462,181 bytes**, plus the archive index and checksum ledger. It contains the matched transport and isolation attempts, recording-growth samples, early verifier failures and stderr, build and test logs, source and build identities, and load snapshots. The hosted artifact was transferred to the maintainer archive so verification can use the retained copy. [Checksum catalog](archive-catalog.json) · [Performance report](REPORT.md)

The initial growth attempts used a verifier expecting producer log format 3.2. The measured runtime uses format 3.3. Both original partial cohorts and their tracebacks are retained. The Step 10.5 driver verifies format 3.3 and its retention fields. The completed paired reruns supply the published growth measurements. Step 8.4 replay continues to use its sealed verifier copy.

## Restore and replay

Set `ANGARIA_BENCHMARK_ARCHIVE` to the matching archive directory and run these commands from the repository root. The disk-growth manifest records the verifier's source hashes. Use commit `55258a6674133d24e2bac29a8fce9d60a2ed041b`, which contains the recorded verifier and the expected summaries. Restore into a temporary source snapshot so the active checkout stays clean.

```sh
(
  set -e
  archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
  replay_dir=$(mktemp -d "${TMPDIR:-/tmp}/angaria-qualification.XXXXXX")
  git archive 55258a6674133d24e2bac29a8fce9d60a2ed041b | tar -xf - -C "$replay_dir"
  cd "$replay_dir"
  study=benchmarks/results/milestone-10-release-qualification
  python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
  python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
  bash "$study/replay.sh"
)
```

Replay checks all measured attempt hashes, reconstructs delivery and storage results from the original observations, and checks the isolated exhaustion test records. To regenerate the published plot, run the current `render-transport.py` with the three saved `*-transport.json` summaries in macOS ARM64, Linux ARM64, and hosted Linux x86-64 order, followed by an output PNG or SVG path. The renderer requires Matplotlib.

## Collect new data

Configure strict Release with `-Wall -Wextra -Werror`, `ANGARIA_ENABLE_DIAGNOSTICS=OFF` and `ANGARIA_BUILD_IPC_COMPARISON=ON`. Build `angaria_loss_comparison`, `angaria_m8_composed_qualification`, and `angaria_source_selection_comparison`.

```sh
study=benchmarks/results/milestone-10-release-qualification
commit=$(git rev-parse HEAD)
bash "$study/run-measurements.sh" BUILD_DIRECTORY NEW_MEASUREMENT_DIRECTORY HOST_LABEL "$commit"
bash benchmarks/run_with_log.sh DISK_GROWTH_LOG python3 -B "$study/disk_growth.py" collect \
  --build BUILD_DIRECTORY --commit "$commit" --host HOST_LABEL --cohort long --output NEW_GROWTH_DIRECTORY
gh workflow run end-to-end-qualification.yml --ref BRANCH -f release_qualification=true
```

Use an absolute build directory and choose fresh output paths. Use `--cpu-pair PRODUCER CONSUMER` on the transport command and `--cpus PRODUCER CONSUMER` on the growth command for Linux actor affinity. The GitHub workflow runs the matched and composed workloads and the isolated filesystem test. See the [functional qualification commands](../../../docs/milestones/milestone-10-native-qualification.md#reproduce-the-qualification) for native build and test procedures.
