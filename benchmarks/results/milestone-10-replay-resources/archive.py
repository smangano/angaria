"""Seal, verify, or restore original targeted replay and resource evidence."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    shared = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("angaria_benchmark_archive", shared)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.__doc__ = __doc__
    archive.FORMAT = "angaria-m10-replay-resources-archive-v1"
    archive.RAW_PATH = "benchmarks/results/milestone-10-replay-resources/raw"
    archive.main()
