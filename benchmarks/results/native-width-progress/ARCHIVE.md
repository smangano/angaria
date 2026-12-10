# Evidence and reproduction

The qualification archive `2026-12-07-native-width-progress-a671857` contains the original and inlined x86-64 GitHub Actions runs and their independent repeats, all macOS ARM64 timing cohorts and file probes, both macOS ARM64 strict suites, Linux ARM64 executable comparisons and correctness logs, and the pinned source needed to replay them. Each workload has per-attempt worker commands, both output streams, actor timing records and per-message verification data. The macOS ARM64 investigation’s two new None cohorts are labeled `repeat-1` and `repeat-2`. The original cohort is labeled `prior-none` and carries its member hashes from the earlier verified benchmark archive. The final rebuilt macOS ARM64 encoder has another 72 transport trials and 32 long None trials under `mac-inline`. Linux ARM64’s original, byte-identical worker cohort comes from its original verified archive bundle, retained verbatim as `neo-original.tar.gz`. The archive includes the first macOS ARM64 sandbox load-check error and the Linux ARM64 log-check error after the unaligned test passed, alongside their successful follow-ups. [SHA-256 catalog](archive-catalog.json) · [Original experiment archive](https://github.com/smangano/angaria/blob/03a280d4141b1bfdf61a8fc9ff7f3326c282bedf/benchmarks/results/required-progress-publication/ARCHIVE.md)

The archive contains **12 payloads totaling 1,488,303,908 bytes**, plus its two verified index files. The four x86-64 jobs account for **288 transport trials and 32 direct-operation trials**. The hosted benchmark source and runtime implementation were bound to the frozen executable and source hashes on each runner. [First implementation](https://github.com/smangano/angaria/actions/runs/47976204944/attempts/1) · [Independent repeat](https://github.com/smangano/angaria/actions/runs/47976204944/attempts/2) · [Inlined encoder](https://github.com/smangano/angaria/actions/runs/47977376286/attempts/1) · [Inlined repeat](https://github.com/smangano/angaria/actions/runs/47977376286/attempts/2)

From the repository root, set `ANGARIA_BENCHMARK_ARCHIVE` to the named benchmark archive. Use Python with NumPy, Matplotlib and Pillow, plus Bash, `patch`, and LLVM tools supporting x86-64 ELF and ARM64 Mach-O. The original figures used Matplotlib 3.10.6 and Homebrew LLVM 22.1.2 provided the disassembly. For exact pixel comparison, use the same plotting environment and fonts.

```sh
study=benchmarks/results/native-width-progress
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
LLVM_NM=llvm-nm LLVM_OBJDUMP=llvm-objdump python3 -B "$study/replay.py" /path/to/fresh-work-directory
```

Replay checks restored bundle hashes before extraction and each measured file against its member ledger. It reconstructs the encoder from the frozen source and patch, compares it with the native builds, checks raw actor rows and clock stamps, and reproduces the published JSON and figure pixels. The x86 study also verifies the pinned cores, executable identities, direct-call progress receipts and recovery suites. The macOS ARM64 verifier checks all three None cohorts, the positive and negative progress-file controls and the original split-timestamp records.

## Collect new measurements

The two-process benchmark and focused operation fixture are pinned at `03a280d4141b1bfdf61a8fc9ff7f3326c282bedf`. On Linux x86-64, the first candidate used a local word-writing helper. The refinement explicitly inlines the same stores in the shared byte helper. Each workflow builds stock and its own candidate sequentially against one CMake configuration and freezes each binary before changing the source. The runtime sources in the stock benchmark match milestone-10 at `25e63b77825354a86f4139e349473f5e8406e138`. Its precomputed-payload worker comes from the experiment branch. The macOS ARM64 repeats deliberately use the original executables so compiler and link layout match the first observation. [Original build and collection commands](https://github.com/smangano/angaria/blob/03a280d4141b1bfdf61a8fc9ff7f3326c282bedf/benchmarks/results/required-progress-publication/ARCHIVE.md) · [First hosted collection script](https://github.com/smangano/angaria/blob/95558d719420c89cb3607fb3fe50cebb549328cf/benchmarks/results/native-width-x86/collect.sh) · [Inlined hosted workflow](https://github.com/smangano/angaria/actions/runs/47977376286)

For the macOS ARM64 repeat, point `ANGARIA_STUDY_REFERENCE` to the pinned checkout and set `stock` and `candidate` to the respective `angaria_loss_comparison` executables. Create a new raw directory. Record background load immediately before each repeat. The final command runs the smaller Required/None controls and snapshots the live file at worker barriers.

```sh
original="$ANGARIA_STUDY_REFERENCE/benchmarks/results/required-progress-publication"
for name in repeat-1 repeat-2; do
  top -l 2 -s 1 -n 16 -o cpu > "$raw/$name-load.log"
  bash benchmarks/run_with_log.sh "$raw/$name.log" python3 -B "$original/none_control.py" collect \
    "$stock" "$candidate" "$raw/$name" --host-label 'macOS ARM64'
done
bash benchmarks/run_with_log.sh "$raw/probes.log" python3 -B "$study/mac_qualification.py" probes "$stock" "$candidate" "$raw"
```
