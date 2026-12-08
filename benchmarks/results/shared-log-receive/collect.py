"""Collect matched stock and cached-route comparisons with public Source workers."""

import argparse
from pathlib import Path
import platform
import sys
import traceback

BENCH = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(BENCH))
import source_selection_study as source  # noqa: E402

CASES = (
    ("distinct-1", 1, "distinct", 1),
    ("distinct-8", 8, "distinct", 1),
    ("shared-2", 2, "shared", 1),
    ("shared-4", 4, "shared", 1),
    ("shared-8", 8, "shared", 1),
    ("shared-8-skewed", 8, "shared", 16),
)
PROFILES = ("rr-none", "rr-required")


def plan(cohort):
    cases = CASES
    rounds = 6
    if cohort == "smoke":
        cases, rounds = (CASES[-1],), 1
    if cohort == "control":
        cases, rounds = (CASES[0], CASES[4]), 4
    if cohort == "confirm":
        cases = (CASES[0], CASES[2], CASES[4], CASES[5])
    rows = []
    ordered = [(case, profile) for case in cases for profile in PROFILES]
    for index in range(rounds):
        for case_row, profile in ordered if index % 2 == 0 else reversed(ordered):
            name, inputs, layout, skew = case_row
            stock_first = (index + ordered.index((case_row, profile))) % 2 == (
                1 if cohort == "confirm" else 0
            )
            arms = ("stock", "candidate") if stock_first else ("candidate", "stock")
            for arm in arms:
                rows.append(
                    dict(
                        attempt=len(rows) + 1,
                        round=index + 1,
                        name=name,
                        profile=profile,
                        arm=arm,
                        inputs=inputs,
                        layout=layout,
                        skew=skew,
                    )
                )
    return rows


def case(row, cohort):
    values = dict(
        inputs=row["inputs"],
        layout=row["layout"],
        payload_bytes=64,
        messages=512 if cohort == "smoke" else 8192,
        warmup=128 if cohort == "smoke" else 512,
        budget_ms=30000,
        ring_slots=64,
    )
    if row["skew"] != 1:
        values["skew"] = row["skew"]
    return values


def cpus(row, pinned):
    if not pinned:
        return None
    producers = row["inputs"] if row["layout"] == "distinct" else 1
    return {"consumer": 3, **{f"producer-{i}": cpu for i, cpu in enumerate([2, *range(4, 11)][:producers])}}


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("output", type=Path)
    ap.add_argument("stock", type=Path)
    ap.add_argument("candidate", type=Path)
    ap.add_argument("--cohort", choices=("formal", "smoke", "control", "confirm"), default="formal")
    ap.add_argument("--pin", action="store_true", help="Use CPU 3 for consumer and 2, 4–10 for producers")
    args = ap.parse_args()
    binaries = {
        name: path.resolve(strict=True)
        for name, path in (("stock", args.stock), ("candidate", args.candidate))
    }
    out = args.output.resolve()
    out.mkdir(parents=True)
    rows = plan(args.cohort)
    hashes = {name: source.sha256(path) for name, path in binaries.items()}
    source.write_json(
        out / "manifest.json",
        dict(
            cohort=args.cohort,
            attempts=rows,
            pin=args.pin,
            version=(BENCH.parent / "VERSION").read_text().strip(),
            platform=platform.platform(),
            hashes=hashes,
            binaries={name: str(path) for name, path in binaries.items()},
        ),
    )
    for row in rows:
        path = out / f"attempt-{row['attempt']:03d}"
        path.mkdir()
        source.write_json(path / "request.json", row)
        try:
            source.execute(
                binaries[row["arm"]], row, case(row, args.cohort), path, 45, 50, cpus(row, args.pin)
            )
        except BaseException:
            (path / "failure.txt").write_text(traceback.format_exc())
            raise
        print(path.name, row["name"], row["profile"], row["arm"], flush=True)
    source.require(
        {name: source.sha256(path) for name, path in binaries.items()} == hashes,
        "Timing worker changed during collection",
    )


if __name__ == "__main__":
    main()
