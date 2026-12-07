"""Seal, verify, or restore the original AMD receive study evidence."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    qualification = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification")
    spec = spec_from_file_location("angaria_qualification_archive", qualification / "archive.py")
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.__doc__ = __doc__
    archive.FORMAT = "angaria-fix-json-amd-archive-v1"
    archive.RAW_PATH = "benchmarks/results/fix-json-amd/raw"
    archive.main()
