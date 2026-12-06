#!/usr/bin/env python3
"""Run the Step 9.3 codec controls unchanged against the Step 9.4 build."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    prior = Path(__file__).resolve().parent.with_name("milestone-9-compound-fields") / "codec-study.py"
    spec = spec_from_file_location("angaria_compound_study", prior)
    study = module_from_spec(spec)
    spec.loader.exec_module(study)
    study.BASELINE = "b21e0eb9e8dcf879b7ee917f848f49ce2969c0a7"
    study.VERSIONS = {"baseline": "0.9.3", "candidate": "0.9.4"}
    study.main()
