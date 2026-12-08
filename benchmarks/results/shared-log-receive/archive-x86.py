"""Seal or restore the independent hosted x86-64 comparisons."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

if __name__ == "__main__":
    original = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("shared_log_x86_archive", original)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-shared-log-receive-x86-v1"
    archive.RAW_PATH = "benchmarks/results/shared-log-receive/raw/x86"
    archive.main()
