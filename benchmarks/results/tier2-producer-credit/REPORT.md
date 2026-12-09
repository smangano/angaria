# Reuse of validated credit for recorded direct sends

Keep this experiment on its branch. Linux x86-64 None at 64 slots lost **3.7% completed throughput**, with **3.8% more producer CPU per publication**. At the same depth on Linux ARM64, None throughput fell **1.4%** and delivery p99 rose **11.3%**. Across the unpaced Linux workloads, completed throughput changes ranged from **−3.7% to +1.5%**. The 100k/s paced cells kept up with the offered load.

Hosted macOS ARM64 favored the candidate in unpaced Required. The paired throughput changes were **+98.3%** at one slot and **+62.1%** at 64 slots, with lower delivery p99. Hosted Mac None showed no corresponding throughput gain, and its stock-vs-stock throughput variability was high. The observed Mac Required gains did not carry over to Linux.

![Paired throughput, delivery p99 and producer CPU](results.png)

## Change and correctness

A fresh immediate send on a reliable recorded direct Queue uses its last validated returned-credit watermark when that value proves there is room. Credit is monotonic for a valid Queue. The producer refreshes the watermark before reporting QueueFull and still reads live credit when publishing the post-commit descriptor hint. Waiting sends, exact retries and observer-instrumented admission retain their existing paths. The intended effect was a reduction in admission CPU cost at larger Queue depths. The paired Linux workloads did not show one.

An invalid shared watermark can be discovered during post-commit hint publication if the cached value admitted the message. That detection can report OutcomeUnknown for an already accepted message where the original pre-append read could return IoError before acceptance. The experiment assumes valid participants publish only monotonic credit for committed deliveries. That change in fault timing adds cost to promoting the optimization even if a platform-specific gain is confirmed.

The strict Linux x86-64 suite passed all **1,366 tests**, including full credit and same-ID retry, consumer replacement, and committed-before-hint recovery. The three hosted timing jobs and raw replay passed.

## Method and evidence

Release builds use identical 64-byte workloads from stock Milestone 10 at `2b9f378` and candidate `d0ddf25`. Per host, each workload has four measured rounds with stock, candidate and the stock binary repeated as a control. Every attempt has 16,384 measured messages and 2,048 warmups. The one-slot and 64-slot workloads are unpaced. A separate 64-slot workload offers 100,000 messages/s. The Linux producer and consumer use separate guest CPUs. macOS uses the host scheduler.

Completed throughput includes checked delivery and completion of acknowledgments in Required. Delivery p99 begins at the actual offer. The tables also show p99 from the scheduled offer in the paced workload. Negative latency and CPU changes are favorable.

[All workloads and absolute measurements](TABLES.md) · [Provenance and archive replay](ARCHIVE.md) · [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/48203056208)
