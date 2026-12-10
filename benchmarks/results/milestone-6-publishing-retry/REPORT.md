# Step 6.5 Publishing retry qualification

Framework **0.6.5** retries selected rejected destinations using the original publication ID, payload and publication time. A successful retry commits one new record containing only the newly accepted destinations. Status and repeat calls return cumulative results. A frozen replay cut keeps its earlier results, while Queue replay follows acceptance order even when a retry delivers an older publication ID.

The measured runtime and workers are from `27fdb9f1c5c7e669c99016e19aaccbd4f7946255`. The strict test source is `2772ad5344c673ca3dc22f074c491159477fe2b0`, which changes only the test fixtures' aggregate initialization for GCC. macOS ARM64 and Linux ARM64 each passed **1,174/1,174** strict Release tests with diagnostics enabled. The tests cover credit, duplicate and invalid requests, distinct byte and record exhaustion, replacement, frozen replay, and independent native record bytes.

## Verified retry workload

The same worker compares a one-credit, two-Queue cycle in one process on each host. The blocked Queue holds a filler while a second publication reaches the other Queue. The worker probes the blocked route, receives the filler to return credit, completes the second publication, and checks the delivered bytes and Queue sequences. Required runs also verify acknowledgment. Each trial warms up with 128 cycles and measures 12,000 completed cycles. Its completion includes four verified deliveries, two for the filler and two for the second publication. The 108 attempts on each host balance order across six rounds, three payload sizes and both acknowledgment modes.

The 0.6.4 fallback sends the retained payload with a new direct publication ID after credit returns. Angaria 0.6.5 runs both that fallback and explicit retry. The two paths complete the same deliveries; only explicit retry preserves the original publication identity and updates its cumulative outcomes. The delivery interval starts at the initial partial publish and ends on verified receipt by the last destination. Rates and latency percentiles are medians across attempts. Paired changes are medians of same-round changes.

We expected explicit retry to cost more CPU at small payload sizes in exchange for reusing the retained message and eliminating a payload copy in the log. It saved exactly **64, 256 or 1,024 committed bytes per cycle** at the respective payload widths. Both paths still consume three record slots per cycle. No-op retry consumes zero slots. The existing-path controls were expected to remain close to 0.6.4.

| Host | Payload (B) | Ack | Direct fallback throughput (k cycles/s) | Retry throughput (k cycles/s) | Paired throughput change (%) | Direct fallback delivery p99 (µs) | Retry delivery p99 (µs) | Paired p99 change (%) |
| --- | ---: | --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Linux ARM64 | 64 | Required | 66.6 | 58.2 | -12.8 | 19.80 | 18.66 | -4.8 |
| Linux ARM64 | 64 | None | 95.1 | 79.8 | -16.6 | 15.96 | 15.64 | -2.6 |
| Linux ARM64 | 256 | Required | 60.6 | 54.3 | -10.1 | 23.38 | 20.10 | -14.5 |
| Linux ARM64 | 256 | None | 86.3 | 73.5 | -14.7 | 17.90 | 16.46 | -7.4 |
| Linux ARM64 | 1,024 | Required | 45.6 | 43.7 | -4.3 | 59.62 | 58.22 | -2.5 |
| Linux ARM64 | 1,024 | None | 59.2 | 55.5 | -6.3 | 55.90 | 54.10 | -2.8 |
| macOS ARM64 | 64 | Required | 199.4 | 170.5 | -15.2 | 5.44 | 5.96 | +8.7 |
| macOS ARM64 | 64 | None | 250.5 | 206.8 | -17.5 | 4.69 | 5.27 | +12.7 |
| macOS ARM64 | 256 | Required | 160.0 | 145.4 | -8.5 | 10.10 | 6.98 | -31.9 |
| macOS ARM64 | 256 | None | 195.3 | 173.0 | -12.8 | 7.42 | 6.06 | -16.0 |
| macOS ARM64 | 1,024 | Required | 102.2 | 101.7 | +0.0 | 102.48 | 39.79 | -62.3 |
| macOS ARM64 | 1,024 | None | 114.9 | 118.3 | +3.8 | 103.85 | 38.31 | -63.0 |

[Archived figure · Separate throughput and latency comparisons at 256 bytes](../HISTORICAL-FIGURES.md#milestone-6-publishing-retry)

Linux ARM64's explicit-retry cycle throughput was **4.3–16.6% lower** than the same-release fallback and its delivery p99 was **2.5–14.5% lower**. The retry commit itself took **1.32–1.36 µs at p50** across the six cases. Full and already-accepted retry probes each took about **0.9 µs at p50**. macOS ARM64's paired throughput change ranged from **−17.5% to +3.8%**. Its delivery p99 increased **8.7–12.7%** at 64 bytes and decreased at 256 and 1,024 bytes. These timings include the worker's receive, validation and, in Required mode, acknowledgment.

## Existing fallback and replacement

The same fallback workload on 0.6.5 ran **1.8–4.1% slower on Linux ARM64** and **2.3–5.6% slower on macOS ARM64** than on 0.6.4. Both fallback cohorts use a Partial-policy producer even though they complete the rejected route with a separate direct send. The native fan-out control below exercises the all-destination policy separately.

Every measured history reached **36,384 physical records** before producer writer replacement and outcome lookup. On Linux ARM64 the candidate fallback reopened in **16.7–21.1 ms** across the six cases and the retry profile with committed retry records took **20.8–25.4 ms**. The paired replacement cost increased **18.8–30.9%** for the mixed initial/retry history over the candidate fallback. macOS ARM64 paired increases ranged from **0.7% to 42.4%**. Rebuilding verifies references and destination progress. Retry-capable writers and readers reserve two additional native index positions per record slot, or **1 MiB per owner or reader** at the default 65,536 slots on these hosts. Archive capture builds a separate compact index of retry outcomes for its frozen cut.

Independent repeats reproduced the Linux ARM64 fallback throughput drop (**1.7–4.5%**) and replacement overhead when the log contains retries (**18.3–31.1%**). The repeat also reproduced the explicit-retry rate cost on Linux ARM64 (**4.5–17.3%**). On macOS ARM64 the 64-byte retry throughput penalty repeated at **16.0%** with Required and **18.0%** with None. The macOS ARM64 1 KiB throughput was mixed across runs, while the lower delivery p99 repeated.

[Linux ARM64 retry summary](neo-retry-summary.json) · [macOS ARM64 retry summary](mac-retry-summary.json)

## Independent-process all-destination control

The native control uses the existing all-destination profile and the pinned nanomsg 1.3.0 IPC comparator. Each of the 144 raw attempts per host verifies 16,384 logical publications with one or two independent consumer processes and 64- or 256-byte payloads. Each native destination has eight credits. The explicit-retry workload above uses one process and one credit per destination. The two experiments answer different questions.

| Host | 64-byte two-destination profile | 0.6.4 throughput (k pub/s) | 0.6.5 throughput (k pub/s) | 0.6.4 last-delivery p99 (µs) | 0.6.5 last-delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| Linux ARM64 | Required | 358.7 | 372.8 | 50.58 | 45.98 |
| Linux ARM64 | None | 560.3 | 550.8 | 28.94 | 31.88 |
| macOS ARM64 | Required | 547.9 | 539.4 | 13.00 | 12.50 |
| macOS ARM64 | None | 636.2 | 634.3 | 8.00 | 8.00 |

The candidate nanomsg cohort at two destinations and 64 bytes verified **268.2 k pub/s** on Linux ARM64 and **421.2 k pub/s** on macOS ARM64. Last-delivery p99 was **35.82 µs** and **39.00 µs**, respectively. Nanomsg used one delivery per route and has no Required processing acknowledgment.

On macOS ARM64, paired native throughput changes ranged from **−2.1% to +4.0%** across the control, with delivery p99 changes from **−14.7% to +7.8%**. The first macOS ARM64 run stopped at its initial nanomsg IPC attempt because the host sandbox denied UNIX sockets. The raw first attempt and its successful preceding runs are retained alongside the complete execution with socket access.

On Linux ARM64, the primary 64-byte two-destination None cohort showed a **+14.4%** paired delivery p99 change, positive in all six pairs. The same nanomsg comparator also had **+21.7%** paired tail movement in that cohort.

In the 72-attempt 64-byte confirmation, the two-destination None p99 moved from **32.16 to 30.48 µs**, a paired **−9.0%** change. The one-destination Required p99 also moved lower after its primary increase. Two-destination Required last-delivery p99 decreased in both cohorts, paired **−6.6%** and **−6.1%**, while throughput changed direction. The nanomsg tail also changed direction in the confirmation. The tested all-destination controls show sensitivity to run conditions.

[Linux ARM64 fan-out](neo-fanout-summary.json) · [macOS ARM64 fan-out](mac-fanout-summary.json) · [Linux ARM64 fan-out confirmation](neo-fanout-confirmation.json)

## Evidence

Both hosts retained the primary and repeat focused runs, the fan-out controls, and the strict test XML. Linux ARM64 also retained the independent 64-byte fan-out confirmation. The archive preserves the initial macOS ARM64 socket failure and the Linux ARM64 strict GCC build attempt that identified the aggregate-initialization fix. [Restoration and verification](ARCHIVE.md) · [Build and test provenance](provenance.json)

[Linux ARM64 retry confirmation](neo-retry-confirmation.json) · [macOS ARM64 retry confirmation](mac-retry-confirmation.json)
