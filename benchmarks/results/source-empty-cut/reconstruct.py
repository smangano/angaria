"""Validate the trial roster and reconstruct each measurement from raw samples."""

import argparse
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

import collect

spec = spec_from_file_location("shared_log_reconstruct", collect.SHARED / "reconstruct.py")
shared = module_from_spec(spec)
spec.loader.exec_module(shared)
source = collect.source

COHORTS = ("smoke", "formal", "control")


def reconstruct(root, host, cohort, output, duplicate_stock, single_input):
    trial_root = root / cohort
    if single_input:
        spec = spec_from_file_location("collect_single", Path(__file__).with_name("collect-single.py"))
        single = module_from_spec(spec)
        spec.loader.exec_module(single)
        trial_root = root / "single-repeat" / cohort
        expected = single.plan(cohort)
    else:
        expected = collect.plan(cohort)
    manifest = source.load_json((trial_root / "manifest.json").read_text())
    source.require(manifest["cohort"] == cohort and manifest["version"] == "0.10.9", "Wrong cohort or version")
    source.require(manifest["pin"] == (host == "neo"), "Wrong CPU placement")
    source.require(manifest["attempts"] == expected, "Changed trial roster")
    paths = {trial_root / f"attempt-{row['attempt']:03d}" for row in expected}
    source.require(set(trial_root.glob("attempt-*")) == paths, "Unexpected attempt directories")
    same_binary = manifest["hashes"]["stock"] == manifest["hashes"]["candidate"]
    source.require(same_binary == (cohort == "control" or duplicate_stock), "Unexpected A/B binary identity")
    for arm, binary in manifest["binaries"].items():
        name = "source-stock" if cohort == "control" else f"source-{arm}"
        source.require(Path(binary).name == name, "Wrong executed binary name")
        source.require(source.sha256(root / name) == manifest["hashes"][arm], "Wrong executed binary hash")
    rows = [
        shared.measure(trial_root / f"attempt-{r['attempt']:03d}", r, manifest) for r in expected
    ]
    source.write_json(output, dict(host=host, cohort=cohort, hashes=manifest["hashes"], rows=rows))
    delivered = sum(row["metrics"]["delivered"] for row in rows)
    label = "duplicate-stock " if duplicate_stock else "single-input repeat " if single_input else ""
    print(f"{host} {label}{cohort}: {len(rows)} trials, {delivered:,} measured messages", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("host", choices=("mac", "neo"))
    parser.add_argument("cohort", choices=COHORTS)
    parser.add_argument("output", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--duplicate-stock", action="store_true", help="Validate the excluded Neo setup run")
    mode.add_argument("--single-input", action="store_true", help="Validate the single-input repeat on Mac")
    args = parser.parse_args()
    reconstruct(args.root, args.host, args.cohort, args.output, args.duplicate_stock, args.single_input)
