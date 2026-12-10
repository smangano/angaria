#!/usr/bin/env python3
"""Run release disk-growth qualification with the producer log 3.3 verifier."""

from pathlib import Path
import sys

DRIVER = Path(__file__).resolve()
sys.path.insert(0, str(DRIVER.parents[2]))
import producer_log_disk_limited_study as study


if __name__ == "__main__":
    study.main(producer_log_format=(3, 3), verifier_driver=DRIVER)
