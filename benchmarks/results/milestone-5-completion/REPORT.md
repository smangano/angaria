# Milestone 5 completion performance qualification

Framework **0.5.8** adds a public multi-process lesson and supported-profile qualification. Its focused diagnostic guards pass, while measured cycle costs are mixed. Higher None/history medians remain unresolved. This step makes no new IPC latency, throughput or speedup claim.

The baseline is `d7a84cb93363eae3a5e09216c0bf54e04393d606` (**0.5.7**). The measured candidate is `8182fbee6e26d050167abbfa2e44e365e738f1b7` (**0.5.8**). Three pairs ran on the same macOS ARM64, using pair orders baseline-first, candidate-first, baseline-first. A separately declared three-pair confirmation followed with the same order. All **12 measured process runs** passed. Six same-baseline collector preflight runs and one standalone baseline preflight are retained separately and excluded from revision comparisons.

## What the checks establish

Both builds use strict Release flags and enabled diagnostic counters. Each guard execution checks four selection policies, 1/2/4/8 inputs, both acknowledgment modes, shared/distinct producer logs and fresh/resumed Sources. Its **128 multi-input timing rows** use recover-from-log delivery and complete 32 messages per input. Their measured work includes ID issuance, buffered sending, receiving and the selected acknowledgment; it performs no unconditional acceptance lookup.

The **four single-input cases** combine both acknowledgment modes with 0 or 128 prior messages. Each follows `prior_history + 32` warmup cycles with five blocks of 256 cycles. These cycles also perform acceptance lookup. Each printed cycle value divides a block's elapsed time by 256; the executable reports the median, minimum and maximum block means. These are same-process test costs with small fixture payloads, rather than independent-process message latency or transport throughput.

The deterministic assertions pass: captured warmed operations perform no heap allocation, Session-gate acquisition, topology/history reconstruction or counted native resource work such as metadata reads, mapping and file growth. The separate loss-discovery guard checks its aggregate 32-record probe bound with one/two inputs sharing a producer log, RoundRobin selection and both acknowledgment modes. Setup, cold recovery, page faults and host scheduling are outside a promise of zero warmed resource calls.

Linux PID interception belongs to that platform's executable. **No new local Linux measurement was made for this step** because the maintainer explicitly deferred it. Hosted Linux correctness checks remain separate evidence.

Expected behavior is unchanged bounded hot work. The `src` and `include` tree identities match the baseline and previously measured 0.5.7 runtime. The performance-test source and its fixtures are unchanged, and compile definitions/optimization flags match. Of 44 runtime object files, 43 are byte-identical. `runtime_session.cpp.o`, which incorporates the generated framework version during Session creation, differs. This object/layout difference has not been isolated as a timing cause; source equality does not establish equal executable timing.

## Observed macOS ARM64 cycle costs

Tables show microseconds per completed single-input diagnostic cycle. Each value is the median across **three process-run median block means**. Brackets contain the minimum and maximum of those three reported observations, not within-run block extrema or per-message latency quantiles. Both collections remain separate, with no wall-clock pass threshold.

### Initial population

| Mode | Prior messages | Baseline µs [range] | Candidate µs [range] | Median cost change |
|---|---:|---:|---:|---:|
| none | 0 | 0.756 [0.682–0.960] | 0.683 [0.668–2.697] | -9.6% |
| none | 128 | 0.634 [0.614–0.664] | 0.738 [0.690–1.633] | +16.4% |
| required | 0 | 1.131 [1.096–1.194] | 1.150 [0.940–1.214] | +1.7% |
| required | 128 | 1.182 [1.092–1.296] | 1.637 [1.485–3.610] | +38.5% |

### Separate confirmation

| Mode | Prior messages | Baseline µs [range] | Candidate µs [range] | Median cost change |
|---|---:|---:|---:|---:|
| none | 0 | 0.667 [0.665–0.722] | 0.682 [0.664–0.774] | +2.2% |
| none | 128 | 0.699 [0.609–1.488] | 0.945 [0.928–1.095] | +35.2% |
| required | 0 | 1.155 [0.895–1.671] | 0.976 [0.970–1.080] | -15.5% |
| required | 128 | 1.236 [0.972–1.648] | 1.000 [0.852–1.272] | -19.1% |

Required mode with 128 prior messages rises 38.5% initially and falls 19.1% in confirmation. That particular increase does not repeat. None with 128 prior messages has higher candidate medians in **both** collections, +16.4% and +35.2%. Its confirmation ranges overlap and paired directions vary, but the higher medians remain an **unresolved cost observation**. Passing work guards do not explain or erase it. No implementation cause or IPC regression is established by these diagnostic measurements.

The multi-input observations are also mixed. Of 128 cells, the initial collection has 73 lower candidate medians, 54 higher and one unchanged, with changes ranging from **−66.4% to +149.0%**. Confirmation has 56 lower and 72 higher, ranging from **−65.9% to +250.1%**. These counts are descriptive, rather than independent statistical votes or an aggregate throughput measure. Short 32-message-per-input blocks and ordinary scheduling limit causal interpretation. Large unfavorable cells remain visible and are not dismissed as proven noise.

[The complete 264-cell CSV](guard-cycle-costs.csv) retains all three-run value vectors for the four single-input and 128 multi-input cells in both collections, plus Source reopen/catch-up observations. [Compact measurements](measurements.json) retain the single-input summaries and source identities. Independent review reconstructed original XML/stdout/build evidence and matched all **528 baseline/candidate value vectors** to the published values. No measured case or unfavorable run was excluded.

## Current IPC evidence

The [0.5.7 matched Mac/Linux comparison](../milestone-5-matched-inputs/REPORT.md) remains the current independent-process reference: 1,048,576 total measured messages, one/two real input connections and six rotations of recorded None/Required Angaria and unrecorded nanomsg. It retains its original source, guarantees, latency and completed-throughput populations. Matching runtime/header source trees support carrying that evidence forward without relabeling it as a new 0.5.8 Linux run. The [milestone completion review](../../../docs/milestones/milestone-5-current-completion.md) records the broader correctness matrix, public application and remaining performance work.

The higher diagnostic None/history medians remain open alongside the earlier IPC concerns. This example/test/documentation step does not claim that they were fixed or add a new transport optimization.

## Retention and reconstruction

Original acquisition controllers remain pinned to `8182fbe`. A post-collection verifier tightening binds the 256×5 public workload, warmup history, exact pair order and recorded executable identity. The same original 12 measured and six functional runs pass stricter reconstruction without retiming. Nine schema/mutation tests cover incomplete populations, changed workload/variants/plans/runtime identity, invalid timing scopes and failed XML. Implementation-head CI passed; [PR 84's checks](https://github.com/smangano/angaria/pull/84/checks) record final-head validation separately.

See [archive catalog and restoration](ARCHIVE.md) for retained acquisition code, provenance, preflights and both original collections. Restore the original evidence and rerun strict XML/stdout/build checks before regenerating summaries. Published summary files alone do not validate the measurements. Permanent-copy verification is recorded in that archive guide after the copy is checked.
