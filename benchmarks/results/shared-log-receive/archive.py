"""Seal and restore the native shared-log receive evidence."""

from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

if __name__ == "__main__":
    script = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("shared_log_receive_archive", script)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-shared-log-receive-v1"
    archive.RAW_PATH = "benchmarks/results/shared-log-receive/raw"
    archive.main()
