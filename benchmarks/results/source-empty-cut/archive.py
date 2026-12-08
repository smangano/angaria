"""Seal and restore the unchanged-cut Source evidence."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

if __name__ == "__main__":
    script = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("qualification_archive", script)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-source-empty-cut-v1"
    archive.RAW_PATH = "benchmarks/results/source-empty-cut/raw"
    archive.main()
