#!/usr/bin/env python3
"""Run the Step 9.3 codec controls unchanged against the Step 9.6 build."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    prior = Path(__file__).resolve().parent.with_name("milestone-9-compound-fields") / "codec-study.py"
    spec = spec_from_file_location("angaria_compound_study", prior)
    study = module_from_spec(spec)
    spec.loader.exec_module(study)
    study.BASELINE = "53f6894d5c803fb7acc9b31b402a2c8f21410cd7"
    study.VERSIONS = {"baseline": "0.9.5", "candidate": "0.9.6"}
    study.main()
