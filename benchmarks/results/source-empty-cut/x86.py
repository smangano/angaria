"""Collect and reconstruct paired Linux x86-64 Source timings."""

import argparse
from itertools import permutations
import json
from pathlib import Path
import sys

import collect

source = collect.source
PACED = ("distinct-2-paced", 2, "distinct", 1)
CASES = (*collect.CASES, PACED)
COHORTS = ("smoke", "formal", "control")


def topology(text, allowed):
    return {
        cpu: (core, socket)
        for cpu, core, socket in (
            map(int, line.split(",")[:3]) for line in text.splitlines() if not line.startswith("#")
        )
        if cpu in allowed
    }


def placement(rows):
    eligible = (
        (hot, consumer, cold)
        for hot, consumer, cold in permutations(rows, 3)
        if rows[consumer] not in (rows[hot], rows[cold])
    )
    hot, consumer, cold = max(eligible, key=lambda cpus: (
        len({rows[cpu] for cpu in cpus}), cpus[:2] == (2, 3), cpus,
    ))
    return dict(hot=hot, consumer=consumer, cold=cold, cold_shares_hot_core=rows[hot] == rows[cold])


def plan(cohort):
    cases, rounds = {
        "smoke": ((CASES[2], PACED), 1),
        "formal": (CASES, 6),
        "control": ((CASES[0], CASES[2], PACED), 4),
    }[cohort]
    cells = [(case, mode) for case in cases for mode in collect.shared.PROFILES]
    result = []
    for index in range(rounds):
        for cell in cells if index % 2 == 0 else reversed(cells):
            (name, inputs, layout, skew), profile = cell
            arms = ("stock", "candidate") if (index + cells.index(cell)) % 2 == 0 else ("candidate", "stock")
            for arm in arms:
                result.append(dict(attempt=len(result) + 1, round=index + 1, name=name, profile=profile,
                                   arm=arm, inputs=inputs, layout=layout, skew=skew))
    return result


def case(row, cohort):
    values = collect.case(row, cohort)
    if row["name"] == PACED[0]:
        values.update(ring_slots=1, burst_messages=1, burst_gap_us=50)
    return values


def cpus(row, pinned):
    source.require(pinned, "Hosted benchmark requires CPU affinity")
    producers = row["inputs"] if row["layout"] == "distinct" else 1
    result = {"consumer": mapping["consumer"], "producer-0": mapping["hot"]}
    result.update({f"producer-{i}": mapping["cold"] for i in range(1, producers)})
    return result


def load_placement(host):
    chosen = json.loads((host / "placement.json").read_text())
    rows = topology((host / "topology.csv").read_text(), chosen["allowed"])
    source.require(chosen == dict(allowed=sorted(rows), **placement(rows)), "Invalid hosted placement")
    return chosen


def verify(root, cohort, output):
    from reconstruct import shared as reconstruction

    reconstruction.collect = sys.modules[__name__]
    manifest = source.load_json((root / cohort / "manifest.json").read_text())
    expected = plan(cohort)
    source.require(manifest["version"] == "0.10.9" and manifest["cohort"] == cohort
                   and manifest["pin"] and manifest["attempts"] == expected, "Wrong hosted trial roster")
    source.require(
        set((root / cohort).glob("attempt-*")) == {root / cohort / f"attempt-{r['attempt']:03d}" for r in expected},
        "Missing or extra attempts",
    )
    for arm, binary in manifest["binaries"].items():
        expected_binary = "source-stock" if cohort == "control" else f"source-{arm}"
        source.require(Path(binary).name == expected_binary, "Wrong frozen worker")
        source.require(source.sha256(root / "bin" / expected_binary) == manifest["hashes"][arm],
                       "Wrong frozen worker digest")
    source.require((manifest["hashes"]["stock"] == manifest["hashes"]["candidate"]) == (cohort == "control"),
                   "Wrong stock/candidate relationship")
    rows = [reconstruction.measure(root / cohort / f"attempt-{r['attempt']:03d}", r, manifest) for r in expected]
    source.write_json(output, dict(cohort=cohort, placement=mapping, hashes=manifest["hashes"], rows=rows))
    print(f"{cohort}: verified {len(rows)} trials and {sum(r['metrics']['delivered'] for r in rows):,} completions")


if __name__ == "__main__":
    command, location = sys.argv[1:3]
    host = Path(location)
    if command == "placement":
        import os

        allowed = sorted(os.sched_getaffinity(0))
        rows = topology((host / "topology.csv").read_text(), allowed)
        source.write_json(host / "placement.json", dict(allowed=allowed, **placement(rows)))
    elif command == "collect":
        mapping = load_placement(host)
        collect.shared.plan = plan
        collect.shared.case = case
        collect.shared.cpus = cpus
        sys.argv = [sys.argv[0], *sys.argv[3:], "--pin"]
        collect.shared.main()
    else:
        parser = argparse.ArgumentParser(description=__doc__)
        parser.add_argument("cohort", choices=COHORTS)
        parser.add_argument("output", type=Path)
        args = parser.parse_args(sys.argv[3:])
        source.require(command == "verify", "Expected placement, collect, or verify")
        mapping = load_placement(host)
        verify(host.parent, args.cohort, args.output)
