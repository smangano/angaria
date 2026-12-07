"""Apply the shared evidence seal and restore tool to Step 9.7."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    qualification = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification")
    spec = spec_from_file_location("angaria_qualification_archive", qualification / "archive.py")
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.__doc__ = __doc__
    archive.FORMAT = "angaria-m9-final-qualification-archive-v1"
    archive.RAW_PATH = "benchmarks/results/milestone-9-final-qualification/raw"
    archive.main()
