# Configured allowed-loss qualification

Step **5.6**, framework **0.5.7**, adds `DeliveryPolicy::AllowLoss` while preserving recorded replay and the default recover-from-log policy. Read the [results](REPORT.md) and [raw-evidence restoration instructions](ARCHIVE.md) together. These are local measurements before hosted correctness validation, following the Mac/Linux ARM64 workflow.

The nanomsg control in this historical study uses **one PUSH/PULL socket pair and one IPC connection**, including the cases labeled two inputs. Those cases carry two input tags through that stream and double total traffic. Angaria uses two actual Queues. The [fixed-total follow-up](../milestone-5-matched-inputs/README.md) instead gives nanomsg a separate sending socket/connection per input and keeps total measured/warmup traffic fixed. Keep the original numbers and raw evidence; use the follow-up to assess independent-input scaling.

## Scope and expected direction

The public API comparison runs separate producer and consumer processes, with RoundRobin selection, one or two input Queues sharing a producer log, 64-byte messages, 64 transport slots per Queue, 256 warmup messages per input and 4,096 measured messages per input. Each Source is already open before warmup. The consumer either starts immediately or pauses for 50 ms. Both acknowledgment modes are exercised. Required completion includes the successful processing acknowledgment; None completion verifies delivery without acknowledging processing.

The existing recover-from-log profiles should remain broadly comparable to staging. Allowed loss should let a paused consumer skip stale messages and resume at a protected fresh message, while retaining every producer record for replay. Fewer delivered messages are a policy change, not an unchanged-workload throughput speedup. The collector reconciles every accepted sequence with exactly one delivered message or an explicit, nonoverlapping gap; gaps never count as completed messages.

The staging runtime is `9e3832afce0e3a62c2d8fbfd5d3f014524dcab66`. Its local benchmark-only overlay is `329c6d5c67fa331da45732bcc774ce59cf8711e8`; it changes the adapter and collector, not the runtime. The initial candidate is `3e3ff4d572716b3cc10850c29d19eaa589216fa3`, the routing refinement is `5c63acd87ecff897abe0aa0dfecb298fc3804468`, and the final measured runtime is `f733e6666ec026e543b613d934f8391a645285e4`. Archived patches, source snapshots, executable/library hashes and compiler evidence bind these versions independently of later report commits.

Classic nanomsg **1.3.0** supplies a PIPELINE IPC control with a 131,072-byte socket buffer. It provides neither producer recording nor processing acknowledgment nor gap notifications. Its buffering is different from Angaria's 64-message window. These runs compare observed workloads and cannot establish equivalent semantics or universal transport capacity.

## Collection and reconstruction

Both hosts use strict Release builds with diagnostics off for timing. Linux ARM64 uses GCC 11.4 on Linux ARM64, with the producer on CPU 2 and consumer on CPU 3. Local macOS ARM64 uses AppleClang and ordinary scheduling. Final broad comparisons alternate the staging and candidate source blocks for each of three rotations; profile order rotates within each block. The rotations do not fully balance all profile positions. Focused confirmation runs are reported separately.

The collector checks independent process identities, affinity, actual clocks, payload bytes and hashes, per-Queue FIFO order, acknowledgment completion, exact loss ranges and complete accepted-message coverage. It retains original stdout, control transcripts and binary sidecars. Reconstructing a cohort verifies its manifest and every raw archive, then recomputes and compares every report.

For a new collection from a clean source checkout:

```sh
cmake -S . -B build-loss -DCMAKE_BUILD_TYPE=Release \
  -DANGARIA_BUILD_IPC_COMPARISON=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Werror'
cmake --build build-loss --target angaria_loss_comparison --parallel 3
python3 -B benchmarks/loss_study.py collect build-loss/angaria_loss_comparison \
  --source-commit "$(git rev-parse HEAD)" --host-label local-linux-arm64 \
  --cpu-pair 2,3 --output /tmp/new-allowed-loss-study
python3 -B benchmarks/loss_study.py verify /tmp/new-allowed-loss-study
```

Omit `--cpu-pair` on macOS. Pick Linux CPUs appropriate to that host; a different host, placement, workload or source is a new comparison. Restore this study's original raw inputs before reproducing its historical figures, as described in [ARCHIVE.md](ARCHIVE.md). Summary-only regeneration is not supported.

## Metrics and limits

Live completed-message throughput divides the verified delivered count by the interval from the **first actual producer or consumer activity** to consumer completion. This includes producer lead and consumer waiting. The frozen original collector also retains planned-start and consumer-active rates. Planned-start rates can include wakeup lateness; consumer-active rates can omit producer work that preceded activation. Neither is silently substituted for the live comparison.

Paused-consumer catch-up time starts at actual consumer activation after the pause. It can include producer feeding still in progress. This is warm-Source resumption, not cold restart. Report individual input latency separately; sample populations can differ greatly in loss mode. A delayed loss run delivers only 64 messages per input, so the collector omits p99 for that small population. Three-run medians and observed ranges are descriptive, not confidence intervals or hard timing guarantees.

Focused C++ guards separately check the shared 32-record probe limit, no hot allocations, no native metadata queries, no Session gate, no direct PID calls on Linux, and no redundant warmed credit refresh. Recovery and fault tests check behavior independently of noisy wall-clock performance.
