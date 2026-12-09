# Fixed-total input comparison

This follow-up to [step 5.6 qualification](../milestone-5-allowed-loss/REPORT.md) addresses the original control's topology and burst-length confounds. It uses the current **0.5.7** runtime, without performance changes to the framework. Results from the old short, multiplexed control remain historical observations and must not be presented as measurements of independent nanomsg input connections.

Read the [results and plots](REPORT.md), [per-input comparison](comparison.csv), [provenance](provenance.json) and [raw restoration instructions](ARCHIVE.md) together. The plan below was committed in `978716be12fd0fda608cc379c42ec8945475d750` before the timed population began.

The [glossary](../../../docs/glossary.md) defines Queue, Source, transport credit and processing acknowledgment. The [Source selection contract](../../../docs/source-selection-contract.md) defines RoundRobin.

## Plan recorded before timing

Run the same fixed workload on local macOS ARM64 and Linux ARM64 (Linux ARM64) before final hosted CI validation:

| Setting | Value |
| --- | --- |
| Measured messages | **1,048,576 total**, divided equally over one or two inputs |
| Warmup | **8,192 total**, divided equally over the same inputs and fully drained before timing |
| Payload | 64 bytes, including input/sequence/clock identity and independently verified byte contents |
| Processes | One producer and one consumer, each started with exec; control pipes carry barriers only |
| Angaria topology | One shared producer log, one or two Queues, one RoundRobin Source |
| nanomsg topology | One PUSH socket and distinct IPC connection per input; one PULL socket binds every input endpoint |
| Profiles | RecoverFromLog with acknowledgment None; RecoverFromLog with acknowledgment Required; classic nanomsg 1.3.0 |
| Capacity settings | 64-message Angaria credit window per Queue; nanomsg send/receive buffer requests explicitly 131,072 bytes, applied per IPC pipe |
| Ordering | Alternate input-count case order by rotation; six cyclic profile rotations per input count give each profile every position twice |
| Expected population | 36 timed attempts per host, 72 total; retain any additional preflight, failed or interrupted attempts separately |
| Placement | Linux producer CPU 2, consumer CPU 3; local macOS ARM64 ordinary scheduler |

Every nanomsg sending socket must report writable on its sole connection before READY. The retained READY transcripts identify topology, logical input count, socket/connection count and configured buffer bytes. The collector checks them alongside commands and independent process identities. Warmup and measured send counts are fixed across both topology sizes; opening endpoints, connection establishment, warmup and writing raw sidecars are outside the measured interval.

This comparison matches input connections, offered message count, payload and application process layout. Byte-buffer options and Angaria's message-credit windows have different meanings; they do not establish identical buffering. Two Queues expose 128 total credits, while two nanomsg connections introduce two configured IPC pipes. Nanomsg 1.3.0 passes its buffer requests to each pipe's operating-system socket. Effective capacity depends on the OS: Linux AF_UNIX honors `SO_SNDBUF` but ignores `SO_RCVBUF`, as documented in [unix(7)](https://man7.org/linux/man-pages/man7/unix.7.html). Therefore 131,072 is a requested option value, not a measured kernel capacity or combined PULL budget. Angaria retains accepted messages for replay, and Required also certifies processing. Nanomsg provides neither behavior. AllowLoss is excluded from this follow-up so every accepted message must be delivered; the earlier study retains its separate loss/catch-up coverage.

## Checks and expected direction

Lead with verified completed-message throughput and per-input delivery p50/p99. Required throughput ends after successful acknowledgment, and its processing-completion latency is reported separately from delivery latency. Count no skipped, unaccepted or duplicate messages as completed.

Throughput uses the interval from the first actual producer/consumer activation until both peers complete, including the final send return, producer lead and consumer waiting. Required consumer completion follows its final successful acknowledgment. The earlier study used consumer completion alone; retain that metric separately rather than silently relabeling its results. Retain planned start, actor skew, CPU and original clocks rather than removing slow starts. Report medians, every run and observed ranges; six runs do not support a hard real-time or universal capacity claim. Do not pool message samples across runs or combine hosts.

The longer fixed-total runs should reduce short-burst startup sensitivity. A second real nanomsg input introduces another sending socket/IPC pipe and receive arbitration. Angaria adds Queue selection and per-input traversal of its shared producer log. Neither system is assumed to become faster with a second input. This is a workload comparison, not a measured runtime speedup over the prior PR head.

Validate complete accepted/delivered populations, per-input FIFO order, payload bytes/hash, identities, clock/barrier bounds, acknowledgment mode and topology. First exercise small cases and one long resource preflight on each host, keeping those attempts outside headline timing. Freeze the harness/source and executable before the balanced timed population. Changes after an attempted collection create a separately retained population; never overwrite an attempt.

Keep Session mappings and active working files on each host's local temporary storage. Transfer raw samples, archives, binaries, source/build evidence and all failed attempts to the maintainer archive after timing. Reports, plots, compact summaries, provenance, catalog and restoration instructions remain in Git. Strict reconstruction and figure regeneration require the original raw inputs. Review the primer for relevance; this benchmark-only follow-up changes no public API, so its runnable lessons remain unchanged.

## Collect a new comparison

Use a clean source checkout with all implementation inputs committed. Keep the build under the ignored `build/` directory or outside the checkout; untracked C++ inputs are deliberately rejected by source freezing.

```sh
cmake -S . -B build/matched-inputs -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_CXX_FLAGS='-Wall -Wextra -Werror' \
  -DANGARIA_BUILD_IPC_COMPARISON=ON -DANGARIA_ENABLE_DIAGNOSTICS=OFF
cmake --build build/matched-inputs --target angaria_loss_comparison --parallel 3
python3 -B benchmarks/matched_input_study.py collect \
  build/matched-inputs/angaria_loss_comparison \
  --source-commit "$(git rev-parse HEAD)" --host-label local-linux-arm64 \
  --cpu-pair 2,3 --output /tmp/new-matched-input-study
python3 -B benchmarks/matched_input_study.py verify /tmp/new-matched-input-study
```

Choose suitable Linux CPUs for that host. Omit `--cpu-pair` on macOS and supply the installed dependency prefix if needed by CMake. Select a new output directory for every collection; the tool refuses to overwrite original evidence. The full payload validation and lossless archival take longer than the timed exchange. The [historical restoration commands](ARCHIVE.md) use this study's original inputs instead of collecting replacements.
