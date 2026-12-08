"""Replay the qualification from restored checksummed timing, executable and test evidence."""

import argparse
from concurrent.futures import ThreadPoolExecutor
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
from xml.etree import ElementTree

from PIL import Image

STUDY = Path(__file__).resolve().parent
CANDIDATE_SHA256 = "2d894e9603ce936b84bf75cd9718e5c713038d786616b4417fb2b13f1f4c6872"


def digest(path):
    result = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def unpack(work):
    catalog = json.loads((STUDY / "archive-catalog.json").read_text())["files"]
    raw = STUDY / "raw"
    if {entry["archive_path"] for entry in catalog} != {p.name for p in raw.iterdir()}:
        raise ValueError("Restored archive file set differs from the catalog")
    for entry in catalog:
        name = entry["archive_path"]
        blob = raw / name
        if (
            Path(name).name != name
            or not name.endswith(".tar.gz")
            or blob.is_symlink()
            or blob.stat().st_size != entry["bytes"]
            or digest(blob) != entry["sha256"]
        ):
            raise ValueError(f"Invalid or incomplete restored bundle: {name}")

    # This is a git archive of the original benchmark tools and runtime source.
    reference = work / "reference"
    reference.mkdir()
    with tarfile.open(raw / "reference.tar.gz") as archive:
        if (
            archive.pax_headers.get("comment")
            != "03a280d4141b1bfdf61a8fc9ff7f3326c282bedf"
        ):
            raise ValueError("Unexpected benchmark reference revision")
        for member in archive.getmembers():
            path = Path(member.name)
            if (
                path.is_absolute()
                or ".." in path.parts
                or not (member.isfile() or member.isdir())
            ):
                raise ValueError("Unexpected reference member")
        archive.extractall(reference, filter="data")
    original = json.loads(
        (
            reference
            / "benchmarks/results/required-progress-publication/archive-catalog.json"
        ).read_text()
    )
    (previous,) = [
        entry
        for entry in original["files"]
        if entry["archive_path"] == "neo-host.tar.gz"
    ]
    if digest(raw / "neo-original.tar.gz") != previous["sha256"]:
        raise ValueError(
            "Historical Neo bundle differs from the original published catalog"
        )
    unpacker = reference / "benchmarks/results/benchmark-overhead/bundle.py"
    for blob in sorted(raw.glob("*.tar.gz")):
        if blob.name != "reference.tar.gz":
            subprocess.run(
                [sys.executable, "-B", unpacker, "unpack", blob, work / blob.name[:-7]],
                check=True,
            )
    return reference


def compare_file(results, name):
    if name.endswith(".png"):
        with (
            Image.open(STUDY / name) as published,
            Image.open(results / name) as rendered,
        ):
            if (
                published.size != rendered.size
                or published.convert("RGBA").tobytes()
                != rendered.convert("RGBA").tobytes()
            ):
                raise ValueError("Rendered pixels differ: " + name)
    elif (STUDY / name).read_bytes() != (results / name).read_bytes():
        raise ValueError("Replayed result differs: " + name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "work", type=Path, help="New directory for authenticated unpacking and replay"
    )
    args = parser.parse_args()
    work = args.work.resolve()
    work.mkdir()
    reference = unpack(work)
    env = {
        **os.environ,
        "ANGARIA_STUDY_REFERENCE": str(reference),
        "MPLBACKEND": "Agg",
        "MPLCONFIGDIR": str(work / "matplotlib"),
    }
    results = work / "results"
    results.mkdir()

    def run(script, *args):
        subprocess.run(
            [sys.executable, "-B", STUDY / script, *args], env=env, check=True
        )

    candidate = work / "candidate-recorded_progress.cpp"
    baseline = reference / "src/recorded_progress.cpp"
    patch = (
        reference
        / "benchmarks/results/required-progress-publication/native-width-progress.patch"
    )
    subprocess.run(["patch", "-s", "-o", candidate, baseline, patch], check=True)
    if digest(candidate) != CANDIDATE_SHA256:
        raise ValueError("Reconstructed encoder differs from the measured runtime")

    mac = work / "mac/barriers"
    for arm, source in (
        ("baseline", reference / "src/recorded_progress.cpp"),
        ("candidate", candidate),
    ):
        if (mac / arm / "recorded_progress.cpp").read_bytes() != source.read_bytes():
            raise ValueError(f"Mac {arm} source differs from its expected source")
    run(
        "mac_layout.py",
        mac / "baseline/angaria_loss_comparison",
        mac / "candidate/angaria_loss_comparison",
        results / "mac-layout.json",
        "--nm",
        os.environ.get("LLVM_NM", "llvm-nm"),
        "--objdump",
        os.environ.get("LLVM_OBJDUMP", "llvm-objdump"),
    )
    refined = work / "variant/recorded_progress.cpp"
    header = work / "variant/byte_operations.h"
    if (
        digest(refined)
        != "834418bb073598a351fdd80fcbe19f03781e62c38d1a21c68dd282ae1a58c26a"
        or digest(header)
        != "9018b6656007f96f838e9e352a07b2df92d411097699f2d01d9895934ef8ec43"
    ):
        raise ValueError("Wrong force-inlined encoder evidence")
    cohorts = (
        ("x86", "Original · first VM", "linux-results.json"),
        ("x86-repeat", "Original · second VM", "repeat-results.json"),
        ("x86-inline", "Inlined · third VM", "inline-results.json"),
        ("x86-inline-repeat", "Inlined · fourth VM", "inline-repeat-results.json"),
    )
    plot_args = []
    jobs = [
        ("mac_qualification.py", "verify", work / "mac", results),
        ("mac_inline.py", "verify", work / "mac-inline", results),
        (
            "neo_inline/verify_neo.py",
            work / "neo-inline",
            reference,
            work / "neo-original",
            results / "neo-inline.json",
        ),
    ]
    for cohort, label, filename in cohorts:
        is_refined = cohort.startswith("x86-inline")
        options = ["--candidate-header", header] if is_refined else []
        jobs.append(
            (
                "linux_results.py",
                work / cohort,
                reference,
                refined if is_refined else candidate,
                results / filename,
                *options,
            )
        )
        plot_args.extend(["--cohort", label, results / filename])
    # Each subprocess verifies an independent host cohort and writes distinct outputs.
    with ThreadPoolExecutor(max_workers=4) as pool:
        checks = [pool.submit(run, *job) for job in jobs]
        for check in checks:
            check.result()
    run("plot_linux.py", results / "linux-x86.png", *plot_args)

    for cohort, filename in (
        ("x86", "x86-codegen.json"),
        ("x86-inline", "inline-codegen.json"),
    ):
        run(
            "x86_codegen.py",
            work / cohort / "builds",
            results / filename,
            "--nm",
            os.environ.get("LLVM_NM", "llvm-nm"),
            "--objdump",
            os.environ.get("LLVM_OBJDUMP", "llvm-objdump"),
        )
    for validation in ("validation", "validation-inline"):
        root = work / validation
        junit = ElementTree.parse(root / "ctest.xml")
        tests = junit.findall(".//testcase")
        if not tests or any(
            t.find("failure") is not None or t.find("error") is not None for t in tests
        ):
            raise ValueError("Failed or incomplete local strict suite")
        counts = junit.getroot().attrib
        if counts["failures"] != "0" or len(tests) != int(counts["tests"]):
            raise ValueError("JUnit test totals differ")
        if (
            f"100% tests passed, 0 tests failed out of {len(tests)}"
            not in (root / "ctest.log").read_text()
        ):
            raise ValueError("JUnit result differs from CTest log")
        if (root / "VERSION").read_text().strip() != "0.10.7":
            raise ValueError("Wrong version in local strict build")
        print(
            f"{validation}: {len(tests) - int(counts['skipped'])} passed, {counts['skipped']} skipped",
            flush=True,
        )
    for name in (
        "mac-results.json",
        "mac-none.png",
        "mac-layout.json",
        "linux-results.json",
        "repeat-results.json",
        "inline-results.json",
        "inline-repeat-results.json",
        "linux-x86.png",
        "x86-codegen.json",
        "inline-codegen.json",
        "neo-inline.json",
        "mac-inline.json",
        "mac-inline.png",
    ):
        compare_file(results, name)
    print(
        "Verified the native measurements, correctness suites, code generation and all figures"
    )


if __name__ == "__main__":
    main()
