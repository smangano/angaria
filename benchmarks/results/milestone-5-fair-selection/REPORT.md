# Fair Source selection results

The Linux ARM64 VM completed and independently reconstructed the 96-attempt **0.5.3** control, the 168-attempt initial **0.5.4** cohort, and the 60-attempt **0.5.4** confirmation after two correctness fixes. The 12 preflight attempts verified the process protocol and uneven workloads. The [qualification plan](README.md) defines the workload and expected direction. Timing is from an Ubuntu 24.04 ARM64 Docker VM on an ARM64 macOS host with GCC 13.3 and diagnostics off. Each reported value is a median of three attempts. Figures show each attempt and its full range.

## Fair compared with Strict and nanomsg

The final confirmation holds the runtime, workload and priority assignment constant when comparing Fair and Strict. The table shows the publication-to-receive p99 for the highest and last Queue IDs. The last Queue has the lowest rank in the eight-input cases.

| Inputs and layout | Profile | Completed M/s | Highest-rank p99 (µs) | Last Queue p99 (µs) | Last Queue share of first half |
| --- | --- | ---: | ---: | ---: | ---: |
| One, distinct | Strict, required | 1.342 | 10.33 | 10.33 | 100% |
| One, distinct | Fair, required | 1.352 | 10.96 | 10.96 | 100% |
| One, distinct | nanomsg | 1.613 | 36.83 | 36.83 | 100% |
| Eight, distinct | Strict, required | 0.896 | 19.88 | 1,660.00 | 3.89% |
| Eight, distinct | Fair, required | 0.923 | 42.38 | 226.62 | 9.09% |
| Eight, distinct | nanomsg | 2.136 | 1,085.42 | 1,146.04 | 12.50% |
| Eight, shared | Strict, required | 0.561 | 8.04 | 232.83 | 9.04% |
| Eight, shared | Fair, required | 0.615 | 62.50 | 137.75 | 9.07% |
| Eight, shared | nanomsg | 1.256 | 706.42 | 66.00 | 9.52% |

Fair gave low ranks more turns during the distinct-producer burst and reduced the last Queue's tail, while the highest rank waited longer. With the shared producer, enqueue order already interleaves high and low ranks. The first-half shares are therefore similar under both policies, while latency per input still shifts. The measured p50, p99, service-position gaps, first-half shares, and per-input completion rates for both acknowledgment modes are in the [confirmation summary](linux-confirmation/comparison.csv). First-half shares under concurrent offers illustrate delivered order. The deterministic tests establish exact quota behavior under known readiness.

The initial one-input Required Fair/Strict throughput difference was −14.1% with the distinct producer and −3.0% with the shared producer. The confirmation showed +0.8% and −1.8%, respectively. This supports retaining the singleton direct scan and budgeting one row. It does not establish a general singleton timing improvement or a repeatable distinct-producer regression. Nanomsg records no accepted messages and provides no application acknowledgment. The relative throughput and latency depend on buffering and the worker layout.

## Existing-policy regression checks

The initial candidate's Strict and RoundRobin median throughput changes across 32 matched cells ranged from −8.21% to +8.03%, with a median of +0.50%. Median changes across 120 per-input cells were +0.56% for delivery p50 and −0.20% for p99. Shared-log, four-input Strict with acknowledgment None had the lowest throughput change (1.228→1.127 M/s). In distinct-log Strict Required with two inputs, the low rank's p99 rose from 431 to 840 µs. All three samples in those two p99 cohorts separated.

The post-review subset repeated 8 matching Strict cells against the same 0.5.3 baseline. Median throughput change was −2.46% and the worst was −4.52% (distinct, eight inputs, Required). Median changes across 36 per-input cells were +1.80% for p50 and +10.51% for p99. Distinct eight-input Required input 5 had 177–1,552 µs p99 in the control versus 646–2,384 µs on the final runtime.

A focused follow-up repeated distinct two- and eight-input Strict Required in five alternating before/after pairs (20 attempts). The two-input low-rank p99 was higher in all five pairs. The baseline ranged from **429 to 445 µs**, median **436 µs**. The final runtime ranged from **442 to 842 µs**, median **821 µs**. Aggregate throughput rose from 1.200 to 1.225 M/s (group medians), and low-rank p50 went from 6.67 to 6.46 µs. The eight-input result did not repeat the same tail direction. Input 5 p99 had baseline and final medians of 1,069 and 677 µs, with wide overlapping ranges. The worst two-input tail remains a measured regression in this workload.

Every two-input paired attempt on both revisions recorded at least one stretch of exactly 512 high-rank deliveries between low-rank turns, often at the same high-rank sequence boundaries. Those complete stretches lasted about 406–444 µs across the attempts. Near-tail messages displaced the candidate p99 when they waited through about two such stretches. Several of those messages returned successfully from send in under 2 µs, so their delay was predominantly between accepted send and delivery. Strict's rank-first selection permits waiting behind ready higher-rank messages. The samples record the resulting order and elapsed time, without Queue readiness or scheduler traces that could attribute a specific implementation or host mechanism. The same run lengths in both revisions and mixed throughput results give no basis for altering Strict's scheduling semantics. Keep the matched two-input probe visible in future performance review.

Linux strict Release tests passed 968/968. The separate diagnostics-enabled guard passed in both acknowledgment modes, with 1/2/4/8 inputs, shared/distinct producer logs and warm/reopened Sources. The guard observes zero allocations, direct PID calls, native metadata work and administrative gate calls in the covered hot paths. It imposes no wall-clock threshold. The [macOS guard observations](MACOS-GUARDS.md) use a separate same-process workload.

The retained comparison figures show [distinct-producer throughput](linux-fair/distinct-aggregate_completed_per_second.svg), [distinct-producer p99](linux-fair/distinct-delivery_p99_us.svg), [shared-producer throughput](linux-fair/shared-aggregate_completed_per_second.svg) and [shared-producer p99](linux-fair/shared-delivery_p99_us.svg) from the initial candidate.
