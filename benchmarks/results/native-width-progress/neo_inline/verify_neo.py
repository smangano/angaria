"""Verify Neo's refined executables against the original verified measurements and replay both workers."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory

from elf_compare import derive

PATCH_DIGEST = "493c62c46b1ef432c4c6d6967398c21478a8fc410c58e43205bda2a94ed4942c"
ARMS = ("baseline", "candidate")
SOURCE_FILES = ("src/recorded_progress.cpp", "include/angaria/detail/byte_operations.h")


def read(path):
    return json.loads(path.read_text())


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def check(value, reason):
    if not value:
        raise ValueError(reason)


def check_sources(raw, reference, previous):
    patch = raw / "builds/native-width-progress.patch"
    check(digest(patch) == PATCH_DIGEST, "Unexpected runtime patch")
    with TemporaryDirectory() as scratch:
        root = Path(scratch)
        for rel in SOURCE_FILES:
            original = reference / rel
            (root / rel).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(original, root / rel)
            for fresh in ("builds", "historical"):
                check(digest(raw/fresh/"baseline"/original.name) == digest(original), "Baseline source differs")
        subprocess.run(["patch", "-s", "-p1", "-i", str(patch.resolve())], cwd=root, check=True)
        check(all(digest(raw/"builds/candidate"/Path(rel).name) == digest(root/rel) for rel in SOURCE_FILES),
              "Frozen refined sources do not reproduce the measured patch")
    for arm in ARMS:
        check(digest(raw/"historical"/arm/"recorded_progress.cpp") == digest(previous/"builds"/arm/"recorded_progress.cpp"),
              "Historical runtime source differs from original host archive")
        check(digest(raw/"historical"/arm/"byte_operations.h") == digest(reference/SOURCE_FILES[1]),
              "Original candidate changed the shared byte helper")
    return {arm: {s:digest(raw/"builds"/arm/Path(s).name) for s in SOURCE_FILES} for arm in ARMS}


def check_tests(raw):
    result = {}
    for suite, count in (("progress", 309), ("storage", 5), ("attachment", 2), ("unaligned", 1)):
        log = (raw / "validation" / (suite + ".log")).read_text()
        ran = re.findall(r"^\[==========\] (\d+) tests? from .* ran\.", log, re.M)
        passed = re.findall(r"^\[  PASSED  \] (\d+) tests?\.", log, re.M)
        check(ran == passed == [str(count)], "Incomplete or unsuccessful suite: " + suite)
        if suite == "unaligned":
            check("[       OK ] SharedHelpersTest.NativeWidthProgressFieldsPreserveUnalignedLittleEndianBytes" in log,
                  "Wrong unaligned field test")
        result[suite] = count
    return result


def verify(raw, reference, previous):
    original = reference / "benchmarks/results/required-progress-publication"
    sys.path.insert(0, str(original))
    import ops
    import transport
    import render_transport

    sources = check_sources(raw, reference, previous)
    verified_images = derive(raw)
    check(read(raw / "elf.json") == verified_images, "ELF section evidence differs from the native files")
    old_elf = read(original / "codegen-neo.json")
    old_ops = read(original / "operation-costs.json")["hosts"]["neo"]
    binaries = {}
    for worker, archive_kind, linked in (
        ("angaria_loss_comparison", "transport", {a:old_elf[a]["binary_sha256"] for a in ARMS}),
        ("angaria_progress_ops", "ops", old_ops["build_sha256"]),
    ):
        manifest = read(previous/archive_kind/"manifest.json")
        binaries[worker] = {}
        for arm in ARMS:
            actual = digest(raw/"builds"/arm/worker)
            digests = [digest(raw/"historical"/arm/worker), digest(previous/"builds"/arm/worker),
                       manifest["builds"][arm]["binary_sha256"], linked[arm]]
            check(all(d == actual for d in digests), f"{worker} {arm} differs across original and refined builds")
            binaries[worker][arm] = actual
        for tag in ("stock_rebuild", "native_vs_refined"):
            comparison = verified_images[worker][tag]
            check(comparison["identical_elf"] and comparison["identical_entry"] and
                  comparison["identical_load_headers"] and comparison["mismatched_allocated_sections"] == [],
                  "Machine code equivalence check failed")
    check((raw / "measurement-choice").read_text().strip() == "identical", "Unexpected measurement path")
    tests = check_tests(raw)
    transport.verify(previous/"transport")
    cells = render_transport.aggregate(previous/"transport")
    check(cells == read(original/"transport-results.json")["Neo"], "Replay differs from published Neo transport figures")
    direct = ops.summarize(previous/"ops")
    check(direct == old_ops, "Replay differs from published Neo direct operation figures")
    # Keep the full measurement tables in the original report. This verifier
    # extracts the focused comparison after strict replay of the original rows.
    keys = ("baseline", "candidate", "median_paired_pct")
    selected = {}
    for cell, metrics in cells.items():
        selected[cell] = {k:{name: m[name] for name in keys} for k, m in metrics.items()
                          if k in ("completed_per_s", "delivery_p99_us", "ack_p99_us",
                                   "scheduled_ack_latency_p99_us")}
    return dict(format="angaria-native-width-neo-equivalence-v1", sha256=binaries, sources=sources,
                new_tests=tests, original_transport=selected,
                original_direct={k:direct["metrics"][k]["mean_ns"] for k in ("issue", "acknowledge")})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("raw", "reference", "previous", "output"):
        parser.add_argument(name, type=Path)
    args = parser.parse_args()
    data = verify(args.raw, args.reference, args.previous)
    args.output.write_text(json.dumps(data, sort_keys=True, indent=2) + "\n")
