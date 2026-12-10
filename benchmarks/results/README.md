# Benchmark results and raw archives

This directory keeps the reports, plots, summaries, source/build provenance and small supporting records used to review Angaria's performance. Large raw samples, compressed attempt archives and profiler dumps are retained in a separate maintainer archive. The [archive catalog](archive-catalog.json) identifies every payload removed from this checkout by original path, archive-relative path, byte count and SHA-256 hash.

Name test systems by architecture and operating system. Record CPU model, core count, frequency when known, and memory alongside each result, and say whether a runner is dedicated or hosted. See the [benchmark environments](../../docs/performance-environments.md) and use the recorded cohort metadata when comparing results.

Use separate table columns for throughput and latency, with the metric and units in each header. Name the latency percentile and the event that ends the measurement, such as delivery to the last destination or its acknowledgment.

Use the same series colors across benchmark figures. Use burnt orange (`#B3550A`) for nanomsg, blue (`#176DB2`) for Angaria Required, and green (`#15735E`) for Angaria None. Use markers or line styles to distinguish revisions of the same series.

The [1.0.0 release qualification](release-1-0-0/REPORT.md) records transport comparisons with nanomsg, the matched staging controls, and the composed application under pressure.

The [native-width progress qualification](native-width-progress/REPORT.md) compares Required delivery on Linux x86-64, follows up the macOS ARM64 None-mode tail, and links the original Linux ARM64 study.

The [paired payload-work study](benchmark-overhead/REPORT.md) compares benchmark generation and verification costs on Intel Linux, Linux ARM64 and macOS ARM64. Its [archive](benchmark-overhead/ARCHIVE.md) includes the same-binary controls, fixed-rate measurements and per-role Linux profiles.

The [ephemeral QueueFull study](tier2-ephemeral-queue-full/REPORT.md) compares the direct error return under backpressure on hosted runners, macOS ARM64, and Linux ARM64.

The [static and shared linkage qualification](library-linkage/REPORT.md) records native test coverage and the focused same-process costs of each linkage mode.

The [historical figure archive](HISTORICAL-FIGURES.md) preserves originals with their recorded labels and SHA-256 checksums.

The first archive is **`2026-11-28-332118be2291`**, captured from repository commit **`332118be2291264b4b64dcc53212e35c4d3998fa`**. It preserves all 26 original result collections, including failed attempts, scheduling outliers and unfavorable measurements. Later studies can keep their own archive catalog beside their report; the study index names its archive ID and catalog path. Moving the evidence does not change any published findings or original measurement manifests.

## Archive layout

The archive root is configured locally; its archive location is not recorded in Git. Its layout is:

```text
<archive-root>/
  archive.json
  SHA256SUMS
  results/
    milestone-4-fork-ownership/
      ...original complete result tree...
    ...other result collections...
  repository/
    angaria.bundle
```

`archive.json` and `SHA256SUMS` describe each preserved snapshot. Its checked-in catalog links the omitted payloads to that archive and retains the index hash. The first archive also includes the Git bundle shown above; later study indexes identify their own source snapshots. That bundle preserves the locally available source commits referenced by the original benchmark manifests. Temporary CI merge identifiers that were already absent locally are not recovered by this backup; the original provenance records remain intact. It can be checked with `git bundle verify` and used to create a separate historical checkout when a study requires its recorded source or renderer.

The raw archive is maintainer-managed and is not downloadable from this public repository. Reading the published reports and plots needs no archive access. Independently reconstructing their historical measurements requires the corresponding raw evidence; collecting a new study remains available through the documented benchmark commands.

## Restore archived evidence

Restore only the omitted files listed in the catalog. Keep their original relative paths and verify their recorded sizes and SHA-256 hashes. Do not copy the complete old result tree over this checkout: that could overwrite updated reports, archive notices or scripts.

For studies that verify collector or source hashes, replay from the recorded revision or the source snapshot supplied with the archive. The current checkout can have newer verification tools.

Several historical figure scripts use their directory location and import sibling study helpers. Restore into the original `benchmarks/results/<collection>/...` layout in this checkout or a disposable worktree, then run the study's documented commands. Running the copied archive scripts directly from another directory layout is not a universal substitute.

From the repository root, set `ANGARIA_BENCHMARK_ARCHIVE` to the matching local archive root shown above. The following standalone command restores one collection. An optional second argument selects a study's catalog; the default is the original cleanup catalog. A first argument naming a collection and cohort, such as `milestone-4-final-qualification/linux-x86_64/send-full`, restores just that cohort. It stages each copy, verifies its bytes, refuses to replace a different existing file, and publishes only catalog-listed payloads. Existing matching payloads are left in place; retained reports and documentation are not copied.

```sh
export ANGARIA_BENCHMARK_ARCHIVE=/path/to/2026-11-28-332118be2291
python3 -B - milestone-4-fork-ownership <<'PY'
import hashlib
import json
import os
from pathlib import Path
import shutil
import sys
import tempfile

archive = Path(os.environ["ANGARIA_BENCHMARK_ARCHIVE"]).expanduser().resolve(strict=True)
root = Path.cwd().resolve()
catalog_path = root / (sys.argv[2] if len(sys.argv) > 2 else "benchmarks/results/archive-catalog.json")
catalog = json.loads(catalog_path.read_text())
prefix = "benchmarks/results/" + sys.argv[1] + "/"
entries = [item for item in catalog["files"] if item["path"].startswith(prefix)]
if not entries:
    raise SystemExit("No archived payloads for that collection")

def matches(path, item):
    if path.is_symlink() or not path.is_file() or path.stat().st_size != item["bytes"]:
        return False
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(block)
    return digest.hexdigest() == item["sha256"]

for item in entries:
    source = archive / item["archive_path"]
    target = root / item["path"]
    if not source.resolve().is_relative_to(archive) or not target.resolve().is_relative_to(root):
        raise SystemExit("Catalog path leaves its archive or checkout")
    if target.exists() or target.is_symlink():
        if not matches(target, item):
            raise SystemExit("Refusing to overwrite: " + item["path"])
        continue
    target.parent.mkdir(parents=True, exist_ok=True)
    staged = None
    try:
        with tempfile.NamedTemporaryFile(dir=target.parent, prefix=".archive-restore-", delete=False) as temporary:
            staged = Path(temporary.name)
            with source.open("rb") as stream:
                shutil.copyfileobj(stream, temporary)
        if not matches(staged, item):
            raise SystemExit("Archive size/hash mismatch: " + item["archive_path"])
        os.link(staged, target)  # Fails rather than replacing a concurrently created file.
    finally:
        if staged is not None:
            staged.unlink(missing_ok=True)
print("Restored or verified", len(entries), "payloads for", sys.argv[1])
PY
```

A restored payload remains ignored by Git. The restore operation checks preservation and does not establish that a historical workload is valid against a later framework version. Use the recorded source/renderer when required; the original Git bundle preserves those revisions.

After restoring the example collection, use its existing strict checks:

```sh
python3 -B benchmarks/ownership_performance.py verify benchmarks/results/milestone-4-fork-ownership/linux-x86_64-confirmation
python3 -B benchmarks/ownership_performance.py render benchmarks/results/milestone-4-fork-ownership/linux-x86_64-confirmation
```

These commands reconstruct metrics from raw attempts and compare them with the published records before plotting. A summary or existing image alone is not independently verified raw evidence. Other studies retain their own commands in their report indexes; this guide does not weaken their checks.

## Retention for new studies

Collect complete evidence outside tracked result directories, or in ignored build output. Keep every attempt, including failures and regressions. Verify a durable external copy before publishing the small reports, plots, summaries, provenance and archive references in Git. GitHub Actions artifacts provide temporary transfer storage and currently expire after 14 days; they are not the permanent archive.

Wrap benchmark collection and verification commands with [the log launcher](../run_with_log.sh). It creates a fresh log before starting the command, shows stdout and stderr together, and returns a failure when the command or log write fails. Keep the logs with the raw evidence and choose a new log path for each retry. For example, with `release_build` set to the benchmark build directory and `source_commit` set to its revision:

```sh
run="$PWD/build/ephemeral-smoke"
mkdir -p "$run"
bash benchmarks/run_with_log.sh "$run/collect.log" \
  python3 -B benchmarks/ephemeral_queue_study.py collect --smoke \
  --build "$release_build" --commit "$source_commit" --host "macOS ARM64" \
  --output "$run/results"
bash benchmarks/run_with_log.sh "$run/verify.log" \
  python3 -B benchmarks/ephemeral_queue_study.py verify "$run/results"
```

Removing captured files from the current tree reduces checkout size and future growth. It does not remove their objects from existing Git history. History rewriting is a separate operation and is not part of this archive cleanup.
