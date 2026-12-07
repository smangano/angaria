#!/usr/bin/env python3
"""Run the Step 9.3 codec controls unchanged against the Step 9.5 build."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    prior = Path(__file__).resolve().parent.with_name("milestone-9-compound-fields") / "codec-study.py"
    spec = spec_from_file_location("angaria_compound_study", prior)
    study = module_from_spec(spec)
    spec.loader.exec_module(study)
    study.BASELINE = "99c712d1e76f12b1dfa98b2d5e9609bf36a3258d"
    study.VERSIONS = {"baseline": "0.9.4", "candidate": "0.9.5"}
    study.main()
