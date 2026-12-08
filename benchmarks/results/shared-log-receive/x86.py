"""Map the hosted x86-64 cases onto three distinct guest cores."""

import json
from pathlib import Path
import sys

import collect
from collect import source

# The hosted runners have four vCPUs. Keep both distinct producers and the
# consumer on separate cores, while retaining all shared producer shapes.
collect.CASES = (collect.CASES[0], ("distinct-2", 2, "distinct", 1), *collect.CASES[2:])


def affinity(row, pinned):
    source.require(pinned, "Hosted runs require explicit CPU affinity")
    result = {"producer-0": placement["producer"], "consumer": placement["consumer"]}
    if row["name"] == "distinct-2":
        result["producer-1"] = placement["second_producer"]
    return result


if __name__ == "__main__":
    operation, mapping = sys.argv[1:3]
    placement = json.loads(Path(mapping).read_text())
    collect.cpus = affinity
    if operation == "collect":
        sys.argv = [sys.argv[0], *sys.argv[3:], "--pin"]
        collect.main()
    elif operation == "verify":
        from reconstruct import measure

        cohort, output = map(Path, sys.argv[3:5])
        manifest = source.load_json((cohort / "manifest.json").read_text())
        name = cohort.name
        expected = collect.plan(name)
        source.require(
            manifest["version"] == "0.10.8"
            and manifest["pin"]
            and manifest["cohort"] == name
            and manifest["attempts"] == expected
            and len(list(cohort.glob("attempt-*"))) == len(expected),
            "Wrong or incomplete hosted benchmark cohort",
        )
        source.require(
            (manifest["hashes"]["stock"] == manifest["hashes"]["candidate"]) == (name == "control"),
            "Incorrect frozen stock/candidate identities",
        )
        rows = [measure(cohort / f"attempt-{row['attempt']:03d}", row, manifest) for row in expected]
        source.write_json(
            output, dict(cohort=name, placement=placement, hashes=manifest["hashes"], rows=rows)
        )
        print(
            f"Linux x86-64 {name}: verified {len(rows)} trials and "
            f"{sum(row['metrics']['delivered'] for row in rows):,} measured completions"
        )
    else:
        raise ValueError("Choose collect or verify")
