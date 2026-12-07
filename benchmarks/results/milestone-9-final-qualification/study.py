#!/usr/bin/env python3
"""Run the measured Milestone 9 workloads on the final qualification build."""

import argparse
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path
import sys


VERSION = "0.9.7"
COLLECTORS = {
    "mixed": "milestone-9-payload-labels/study.py",
    "codec": "milestone-9-compound-fields/codec-study.py",
    "pool": "milestone-9-text-pools/pool-study.py",
    "serialization": "milestone-9-serialization/serialization-study.py",
}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("study", choices=COLLECTORS)
    parser.add_argument("arguments", nargs=argparse.REMAINDER)
    options = parser.parse_args()

    source = Path(__file__).resolve().parents[1] / COLLECTORS[options.study]
    spec = spec_from_file_location("angaria_qualification_study", source)
    study = module_from_spec(spec)
    spec.loader.exec_module(study)
    if options.study == "mixed":
        study.CANDIDATE_VERSION = VERSION
    elif options.study == "codec":
        study.BASELINE = "b68aaacc03122e1c291588e739b67ef77f17d573"
        study.VERSIONS = {"baseline": "0.9.6", "candidate": VERSION}
    else:
        study.VERSION = VERSION

    sys.argv = [f"{Path(__file__).name} {options.study}", *options.arguments]
    study.main()


if __name__ == "__main__":
    main()
