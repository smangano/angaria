# Milestone 4 final public-runtime qualification

Step **4.40**, framework **0.4.42**, qualifies the producer-owned public runtime against the [current completion gate](milestones/milestone-4-current-completion.md#integration-gate). This step adds benchmark workloads and evidence; it does not change the message transport, mapped format or processing guarantees.

## Frozen study plan

The Linux qualification consists of three separately retained populations, fixed before timing:

| Population | Attempts | Meaning |
| --- | ---: | --- |
| Matched historical-workload controls | 108 | Six adjacent BASE/HEAD pairs for each of three profiles and each 64/256/1,024-byte saturation case. BASE is merged public admission, `ee200f06d2f757bfeb6cd7cddbe1b03eb328714b` / 0.4.39, before the ownership optimization. HEAD is the exact committed 0.4.42 candidate. |
| Current historical public workload | 207 | The unchanged public ID/send/status/receive workload, both acknowledgment modes and nanomsg, across the complete public case matrix. |
| Current ordinary-send workload | 207 | Public ID/send/receive without unconditional status lookup after known acceptance, both acknowledgment modes and nanomsg, across that same matrix. |

The matched preset alternates BASE-first and HEAD-first and rotates profile order. Each payload/profile has six same-round ratios, three in each revision order. Build both revisions before timing with matching Release compiler flags, diagnostics and Cachegrind disabled, and the same pinned nanomsg dependency. The ordinary-send profiles have no counterpart in the older executable; they are not substituted into the historical BASE/HEAD comparison.

The two full matrices remain separate populations. Each includes six orders of its three profiles for eleven main cases, plus three rotations of the longer-stream case. Each saturation attempt measures 16,384 messages after 4,096 live warmup messages. The longer case measures 131,072 after 8,192 warmup messages. Cases cover payload size, retained prior history, offered load, credit, delayed consumers and a paused consumer. Counts, capacity and timing definitions follow the [end-to-end methodology](end-to-end-qualification.md).

Local native macOS ARM64 runs use the same frozen controls and full matrices for performance regression coverage. Linux ARM64 and hosted macOS ARM64 additionally run both short correctness matrices; their 32-message measured suffixes do not establish performance tails. Normal platform CI continues to qualify the supported runtime. macOS x86_64 remains request-only.

## Distinct producer workloads

| Profile | Producer path | Consumer completion |
| --- | --- | --- |
| `public-recorded` | Issue ID, buffered send, acceptance-status lookup. | Verify the public header and payload; no processing acknowledgment. |
| `public-acknowledged` | The same historical producer path. | Verify header/payload and explicitly acknowledge the exact Delivery token. |
| `public-send-recorded` | Issue ID and buffered send. Known acceptance completes without status lookup. | The same recorded, unacknowledged consumer behavior. |
| `public-send-acknowledged` | The same ordinary-send producer path. | The same explicit processing acknowledgment. |
| `nanomsg` | Existing classic libnanomsg 1.3.0 IPC PUSH/PULL send. | Verify the same application envelope and payload. |

An uncertain send still retains its original ID and resolves acceptance before proceeding. Known Queue-full rejection follows the existing same-ID retry path. The added workload does not treat uncertainty as rejection, regenerate accepted IDs or omit required processing acknowledgments.

Ordinary producer samples explicitly distinguish a known accepted send from status resolution. Independent reconstruction checks the actual lookup/uncertainty accounting, timing boundaries, identities, payloads and selected acknowledgment counts. A shorter producer path from omitting a benchmark status call is a workload difference, not a transport-code speedup.

Both Angaria modes record every accepted message for replay. Nanomsg provides neither that log nor Angaria's processing acknowledgment. Ring credit, processing completion and retained log capacity remain separate. These are finite streams on nonexclusive hosts; neither a good p99 nor a completed stream establishes a hard latency bound or indefinite recording capacity.

## Collection and reconstruction

The on-demand `qualify-milestone-4` PR label requests the Linux study and native correctness jobs. Its workflow builds both frozen revisions before timing and retains all attempts as temporary Actions artifacts. Run the same collectors locally from a committed candidate, using a new output directory for each population:

```sh
python3 -B benchmarks/ownership_performance.py collect --preset closeout \
  --base-root /absolute/baseline-checkout \
  --base-executable /absolute/baseline-build/angaria_ipc_comparison \
  --base-commit ee200f06d2f757bfeb6cd7cddbe1b03eb328714b \
  --head-executable /absolute/candidate-build/angaria_ipc_comparison \
  --head-commit "$(git rev-parse HEAD)" \
  --output build/closeout-paired --host-label "actual host and architecture" --no-plots

python3 -B benchmarks/run_end_to_end.py collect /absolute/candidate-build/angaria_ipc_comparison \
  --runtime public --source-commit "$(git rev-parse HEAD)" \
  --output build/closeout-status --host-label "actual host and architecture" --no-plots

python3 -B benchmarks/run_end_to_end.py collect /absolute/candidate-build/angaria_ipc_comparison \
  --runtime public-send --source-commit "$(git rev-parse HEAD)" \
  --output build/closeout-send --host-label "actual host and architecture" --no-plots
```

Do not rebuild or change implementation/collector inputs during collection. Keep other heavy local work outside timed studies. The paired collector authenticates each revision through its own checkout's source/build helpers, rather than assigning the candidate's metadata to the baseline.

After collection, `ownership_performance.py verify` reconstructs raw attempts and checks its aggregate summaries. `run_end_to_end.py verify` reconstructs raw attempts and checks per-attempt reports; `end_to_end_report.py <output> --validate-only` additionally checks its aggregate summaries and comparison table. The `render` commands perform reconstruction and aggregate checks before plotting. Reports distinguish per-run quantiles, same-round paired ratios and ratios of revision medians; samples from different runs or workloads are not pooled.

Publish completed messages/s and delivery p50/p99 first, with consumer-ACK latency separate. Use the longer run's sample-supported p99.9 and maxima, scheduled latency/lateness for offered load, and CPU/fault/retry counts as explanatory evidence. Keep host, payload, wait policy, history and credit explicit. No run is discarded because of its timing.

## Evidence retention and completion

Keep raw attempts, sidecars, control transcripts, complete logs and build/source metadata in the verified maintainer archive under the [benchmark retention policy](../benchmarks/results/README.md). Git contains the human-readable report, plots, compact tables, provenance and archive references/checksums. The archive is copied and independently checked before local staging data is removed or a compact report is published.

The current completion review remains the authority for integration. This methodology alone does not mark its pending qualification items complete. The final report must account for every attempt, describe any significant repeatable regression or internal stall, and separate measured limits from the milestone-5/7/8 backlog. Integration into `main` is a separate PR with its own final CI checks.

## Completed evidence

The [final report](../benchmarks/results/milestone-4-final-qualification/README.md) retains **1,200 complete attempts**, including the separately planned unchanged-source macOS ARM64 confirmation. The measured candidate is `ba8d97d48af8333139a94b8874efa99447913b6f`; later report-only commits keep its runtime and collector inputs unchanged. The full Linux study and both native correctness jobs pass in [workflow 46174049530](https://github.com/smangano/angaria/actions/runs/46174049530). Raw data is verified in archive `2026-11-28-ba8d97d48af8`; its [catalog](../benchmarks/results/milestone-4-final-qualification/archive-catalog.json) records restore paths and checksums. See the report for mixed latency/throughput results and retained macOS ARM64 outliers. The separate milestone integration still needs its own version, review and final-head CI.
