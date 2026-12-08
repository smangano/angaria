# FIX and JSON IPC evidence

The [first hosted pair](https://github.com/smangano/angaria/actions/runs/48034112754) used the comparison-only commit `d5c13c73c30f2dd50a8dfff7207370d665565444` on top of merged Milestone 10 revision `2b9f378313de52d2aeade4b7aa99de9258dbe1a5`. The [second hosted pair](https://github.com/smangano/angaria/actions/runs/48035071412) used `60f58e839715a7bbbae3281494c2776b065c5079`, which changed the matrix labels in the workflow. Each Ubuntu x86-64 runner retained its original producer and consumer samples, build provenance, CPU model, affinity, and stdout and stderr. Each comparison uses nanomsg and Angaria results from the same runner and round.

The NAS archive is `/Volumes/Angaria/benchmarks/2026-12-08-fix-json-linux-x86-64-d5c13c7`. Readback verified 648 payloads totaling 225,239,038 bytes. The [catalog](archive-catalog.json) records the original file inventory, sizes, and SHA-256 checksums. [Benchmark report](REPORT.md)

Run from the checkout root to verify and replay the measurements.

```sh
study=benchmarks/results/fix-json-linux-ipc
archive=/Volumes/Angaria/benchmarks/2026-12-08-fix-json-linux-x86-64-d5c13c7
python3 -B "$study/archive.py" verify "$archive" "$study/archive-catalog.json"
python3 -B "$study/archive.py" restore "$archive" "$study/archive-catalog.json"
bash "$study/replay.sh" "$PWD"
```

Replay rebuilds the expected FIX and JSON FIFO bytes independently, checks the raw hashes and delivery counts, reconstructs each trial, and compares the derived summaries with the hosted and published copies. It regenerates and checks the charts in the published runner order.
