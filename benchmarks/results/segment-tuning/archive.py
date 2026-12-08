"""Store or restore the segment tuning tool's native validation logs."""
from importlib.util import module_from_spec, spec_from_file_location
from pathlib import Path

if __name__ == "__main__":
    script = Path(__file__).resolve().parent.with_name("milestone-8-final-qualification") / "archive.py"
    spec = spec_from_file_location("segment_tuning_archive", script)
    archive = module_from_spec(spec)
    spec.loader.exec_module(archive)
    archive.FORMAT = "angaria-segment-tuning-tool-validation-v1"
    archive.RAW_PATH = "benchmarks/results/segment-tuning/raw"
    archive.main()
