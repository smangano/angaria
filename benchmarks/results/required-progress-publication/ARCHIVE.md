# Required progress evidence and replay

The maintainer NAS archive `2026-12-07-required-progress-publication-7f4e59c` holds seven bundles, 428,675,092 bytes and 3,159 member files. The Git catalog authenticates the bundles and both archive indexes. Each bundle contains a second inventory of original files, sizes and SHA-256 digests. The host bundles retain executable and source snapshots, compiler and linker evidence, per-attempt requests, worker transcripts, binary timing samples, sidecars and functional test logs. The candidate patch applies to the frozen baseline source from revision `7f4e59c5c8f9464ac68db31940f9185d794fb126`. [Archive catalog](archive-catalog.json) · [Study report](REPORT.md) · [Candidate patch](native-width-progress.patch)

The baseline call-chain analysis reuses the Neo ARM64 cycle samples, frame-pointer stacks and matching debug executable in the earlier archive `2026-12-07-benchmark-overhead-f198eaa`. The ELF build ID is `cf050f83126dda73c85830d528d369aa0f7ca3c1`. The phase summary records the SHA-256 of the prior cohort’s checksum inventory and the individual inputs used. [Original archive and retention instructions](../benchmark-overhead/ARCHIVE.md) · [Phase evidence](phase-summary.json)

The archive also preserves the first failed fixture compile and its stderr, the small fixture verification runs, and the early profile summary superseded by full DWARF attribution. The observer-dispatch patch and its static inspection are retained as an untimed alternative. All 176 formal transport attempts and 16 direct attempts completed.

## Restore and replay

Run these commands from the repository root. Set `ANGARIA_BENCHMARK_ARCHIVE` to the directory containing this study’s archive index and bundles. Supply a new working directory for replay. The scripts use Bash, patch, Python, Matplotlib, Pillow and LLVM tools with AArch64 support. The original JSON and plots used Homebrew LLVM 22.1.2 and Matplotlib 3.10.6. Using the original plotting environment also preserves font rasterization.

```sh
study=benchmarks/results/required-progress-publication
prior=benchmarks/results/benchmark-overhead
python3 -B "$study/archive.py" verify "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$ANGARIA_BENCHMARK_ARCHIVE" "$study/archive-catalog.json"
```

For a clean replay, set `ANGARIA_PRIOR_ARCHIVE` to the earlier archive directory and restore its bundles. The replay extracts the `neo-profiles` bundle and uses its `profiles-02` cohort. An existing extracted copy of that cohort can be supplied by setting `ANGARIA_PRIOR_PROFILE=/path/to/neo-profiles/profiles-02` and skipping the following two commands. The same raw evidence checks apply to an existing copy.

```sh
python3 -B "$prior/archive.py" verify "$ANGARIA_PRIOR_ARCHIVE" "$prior/archive-catalog.json"
python3 -B "$prior/archive.py" restore "$ANGARIA_PRIOR_ARCHIVE" "$prior/archive-catalog.json"
```

```sh
ANGARIA_BENCHMARK_PYTHON=python3 \
LLVM_SYMBOLIZER=llvm-symbolizer LLVM_NM=llvm-nm LLVM_OBJDUMP=llvm-objdump \
bash "$study/replay.sh" /path/to/new-replay-directory
```

Replay verifies the current bundles against the catalog and checks every member during extraction. It authenticates the original profile inputs, reconstructs phase attribution from the sampled call chains and matching executable, applies the patch to both hosts’ baseline snapshots, and compares the result with the measured candidate source. It checks that the archived host executables match those used by the direct operation and transport runs, and reads the progress, storage and attachment suites’ original pass counts.

The transport verifier reconstructs every trial from its two worker sidecars, checking payload hashes, publication identity, acknowledgement, credit, actor clocks, plan and process history. Each host contributes six alternating pairs for six conditions, including a same-binary control, with 65,536 measured messages per attempt. A separate 32-attempt Mac run checks the no-acknowledgment control under the same study. The direct operation renderer strictly verifies the raw per-call samples and clock controls before computing run-level comparisons. The replay also disassembles both frozen Neo Release executables, compares the four derived JSON result files with Git, and checks rendered pixels in the three figures. Replayed outputs are under `results/` in the selected working directory.

## Inspect an individual component

After extraction, the individual verifiers can run independently. Here `work` is the replay directory and `profile` is the extracted earlier `profiles-02` directory.

```sh
python3 -B "$study/transport.py" verify "$work/neo-host/transport"
python3 -B "$study/ops.py" verify "$work/mac-host/ops"
python3 -B "$study/none_control.py" verify "$work/mac-host/none" --output "$work/none-check.json"
python3 -B "$study/phase_profile.py" "$profile" "$study/phase-summary.json" --verify \
  --symbolizer llvm-symbolizer --objdump llvm-objdump
python3 -B "$study/codegen.py" "$work/neo-host/builds" "$work/neo-codegen-check.json" \
  --nm llvm-nm --objdump llvm-objdump
```

## Collect a new pair

Use an existing Release CMake cache to locate the host's CMake executable and dependencies. Run from the repository root with a new work directory, a host-local cache path and a shell that supports arrays. The build helper freezes the stock binaries and their source before applying the encoder patch in its isolated source tree.

```sh
study="$PWD/benchmarks/results/required-progress-publication"
base=7f4e59c5c8f9464ac68db31940f9185d794fb126
git archive --format=tar.gz --output="$work/source.tar.gz" "$base" -- . ':(exclude)benchmarks/results/**'
bash "$study/build.sh" prepare "$work/pair" "$study" 8 "$work/source.tar.gz" "$cache"
bash "$study/build.sh" baseline "$work/pair" "$study" 8
bash "$study/build.sh" candidate "$work/pair" "$study" 8
a="$work/pair/baseline"
b="$work/pair/candidate"
```

Check host load before timing. On Neo use `host=Neo`, `cpu=(--cpu 3)`, `pair=(--cpu-pair 2 3)`, `fixed=4009`, and `mixed=5222`. On Mac use `host='Mac Studio'`, empty `cpu=()` and `pair=()` arrays, `fixed=1485` and `mixed=2127`. The intervals are nanoseconds between scheduled offers. The wrapper preserves controller stdout and stderr. The transport workers write separate streams into fresh attempt directories.

```sh
bash benchmarks/run_with_log.sh "$work/ops.log" python3 -B "$study/ops.py" collect \
  "$a/angaria_progress_ops" "$b/angaria_progress_ops" "$work/ops" --host-label "$host" "${cpu[@]}"
bash benchmarks/run_with_log.sh "$work/transport.log" python3 -B "$study/transport.py" collect \
  "$a/angaria_loss_comparison" "$b/angaria_loss_comparison" "$work/transport" --host-label "$host" \
  --fixed-interval-ns "$fixed" --mixed-interval-ns "$mixed" "${pair[@]}"
bash "$study/validation.sh" "$work/pair" "$work/validation" 8
```

The additional Mac None control uses the same loss binaries with `none_control.py collect`. Record a new Mac load snapshot first. [Follow-up configuration](none_control.py)
