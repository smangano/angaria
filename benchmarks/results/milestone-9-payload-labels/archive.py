"""Apply the shared evidence archive tool to the payload-label study layout."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    qualification = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification")
    spec = spec_from_file_location("angaria_qualification_archive", qualification / "archive.py")
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-m9-payload-labels-archive-v1"
    archive.RAW_PATH = "benchmarks/results/milestone-9-payload-labels/raw"
    archive.main()
