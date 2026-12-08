"""Seal, verify or restore the Required progress publication experiment's original evidence."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path


if __name__ == "__main__":
    script = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("progress_archive", script)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-required-progress-publication-archive-v1"
    archive.RAW_PATH = "benchmarks/results/required-progress-publication/raw"
    archive.main()
