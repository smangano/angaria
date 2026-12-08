# Producer tail validation evidence

The [hosted comparison](https://github.com/smangano/angaria/actions/runs/48051390522) ran two independent timing jobs and a separate strict Linux x86-64 test job. The baseline is the unchanged benchmark worker at `60f58e839715a7bbbae3281494c2776b065c5079`, with Angaria 0.10.10 at merged Milestone 10. The candidate is `ee6f286520173cef3f3ceb5d32acfb8bb2616248`. Both builds use the same FIX and JSON bytes, compiler flags, and artifact verifier. [Preserved transport comparison](https://github.com/smangano/angaria/blob/3e71cff3634db6de7c58eb4e43c6cc1b3c213e83/benchmarks/results/fix-json-linux-ipc/REPORT.md)

The maintainer archive is `/Volumes/Angaria/benchmarks/2026-12-08-producer-tail-study-ee6f286`. SHA-256 readback verified 545 files totaling 189,733,602 bytes. It holds the original trial bundles, build and executable provenance, CPU affinity and host observations, stdout and stderr, and strict test output. [Checksum catalog](archive-catalog.json)

Run from the checkout root to verify and replay the archive.

```sh
study=benchmarks/results/producer-tail-study
archive=/Volumes/Angaria/benchmarks/2026-12-08-producer-tail-study-ee6f286
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

Replay authenticates the original command records and worker samples, independently checks each message's FIX or JSON payload hash, verifies completed delivery and acknowledgment counts, and regenerates the trial summaries and figures.
