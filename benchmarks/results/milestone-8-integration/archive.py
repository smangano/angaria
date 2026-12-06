"""Use the Milestone 8 evidence tool with the integration archive layout."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    qualification = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification")
    spec = spec_from_file_location("m8_qualification_archive", qualification / "archive.py")
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-m8-integration-archive-v1"
    archive.RAW_PATH = "benchmarks/results/milestone-8-integration/raw"
    archive.main()
