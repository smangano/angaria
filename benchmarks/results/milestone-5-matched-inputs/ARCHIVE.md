# Raw evidence and restoration

Archive ID: **`2026-11-29-step-5-6-matched-inputs`**. The archive location is configured locally. The [catalog](archive-catalog.json) maps retained payloads to their archive-relative paths, byte counts and SHA-256 hashes, and binds the immutable archive index/checksum files. Reports, plots, compact measurements and provenance stay in Git. Raw sidecars, compressed attempts, complete source/build evidence, binaries and original preflight diagnostics remain on the archive.

The completed archive retains **664 payloads / 3,571,241,711 bytes**, with every copied payload reread and checked against its original size/SHA-256. The main snapshot has 644 payloads; its separate 20-file publication-preparation supplement preserves later workflow diagnostics and final rendering logs without rewriting the main indexes. Both hosts' manifests and all 72 compressed raw-attempt hashes match the checked-in derived provenance and catalog.

The timed cohorts are `cohorts/mac` and `cohorts/neo`, using frozen source **`978716be12fd0fda608cc379c42ec8945475d750`**, framework **0.5.7**. Each has 36 planned attempts. Raw verification checks every accepted message against an independently constructed payload hash and every delivered message against its exact accepted row. It also verifies per-input FIFO order, complete coverage, processing acknowledgment, process/command identities, clocks, placement and separate nanomsg topology.

Functional preflights and environmental failures are retained separately from the headline population. In particular, the original sandbox-denied socket bind, its errno diagnostic, pre-/post-fence wiring checks and full-size resource checks are evidence, not discarded or substituted timings. A preflight wrapper's initial missing `raw/` directory did not cause a second message run; the successful original process data and wrapper error were both preserved. Do not pool preflights with the six-rotation timed comparisons.

Source-backup preparation encountered an unavailable local Git pack. The complete frozen source from the independent Linux checkout was used instead; a fresh publication checkout reproduced its entire 192,092,160-byte source tree with SHA-256 `3a1ec89a1eb56d5ed241bcdfc1db25ffa763894848afc7d0ccdf5c52be788694`. The failed local archive and diagnostics remain retained. An SMB file-flag error during copying was handled by verifying existing payloads and copying remaining bytes without host-specific flags. These preparation/copy failures caused no benchmark reruns or discarded samples.

During collection, each original sidecar is validated before compression. Every compressed member is then byte-verified against its original before removing the uncompressed duplicate. The final plotter independently reconstructs the compressed cohorts again. This bounds local temporary storage while retaining every original byte; it does not authorize deleting archives, weakening raw checks or rewriting Git history.

## Restore original inputs

Use the [common restoration command](../README.md#restore-archived-evidence). Set `ANGARIA_BENCHMARK_ARCHIVE` to this archive's local root, the first command argument to `milestone-5-matched-inputs`, and its second argument to `benchmarks/results/milestone-5-matched-inputs/archive-catalog.json`. Only catalog-listed files are restored under the ignored `raw/` directory. The command checks size/hash and refuses to overwrite differing existing bytes; it does not replace checked-in reports with older copies.

For one host only, use the prefix `milestone-5-matched-inputs/raw/cohorts/neo`. After restoring it:

```sh
python3 -B benchmarks/matched_input_study.py verify \
  benchmarks/results/milestone-5-matched-inputs/raw/cohorts/neo
```

After restoring both original cohorts, reproduce the figures and compact comparison with Python and Matplotlib:

```sh
MPLCONFIGDIR=/tmp/angaria-matched-mpl python3 -B benchmarks/plot_matched_inputs.py \
  benchmarks/results/milestone-5-matched-inputs/raw/cohorts \
  /tmp/angaria-matched-regenerated
```

The plotter verifies all raw archive hashes, reconstructs each report, requires the fixed one-million-message totals and complete six-rotation population, and checks that both hosts used the same frozen source. Quantiles remain per input and per run; no samples are pooled across runs or hosts. Required completion latency is separate from delivery latency. Raw verification can take much longer than the measured message exchange and runs outside its timing interval.

Rebuilding a historical adapter requires its archived source, build flags and pinned nanomsg 1.3.0 dependency. A new source, host, payload, buffer policy or workload creates a new comparison. Hosted CI provides functional adapter/core validation; it does not replace these permanent local performance inputs.
