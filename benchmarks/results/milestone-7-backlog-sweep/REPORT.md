# Queue backlog and delivery p99 on Linux ARM64

Round 1 isolates the tail increase seen in Step 7.6 with continuous 64-byte None Spin traffic. Across four matched pairs at 64 credits, Step 7.6 completed **2.9% more messages/s** than Step 7.5. Delivery p99 rose in every pair. Time before the successful receive rose from **13.20 to 19.44 µs** across run medians, while the interval inside receive moved from **2.52 to 2.40 µs**. The p99 lower bound on messages already accepted ahead of the receive increased from **8.5 to 13.5**. These traces place the increase in time before receive and show a deeper backlog.

Step 7.6 with **8 credits** reduced continuous-offer delivery p99 in all four pairs. Its median was **13.08 µs** versus **21.02 µs** at 64 credits. The paired p99 reduction was **40.1%** (range **20.8% to 48.2%**) with **0.86% lower paired throughput** (range **0.03% to 1.36% lower**).

| Continuous 64-byte lane | Queue credits | Verified throughput (k messages/s) | Delivery p99 (µs) | Before receive p99 (µs) | Inside receive p99 (µs) | Accepted backlog p99 lower bound (messages) |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| Step 7.5 | 64 | 684.76 | 14.52 | 13.20 | 2.52 | 8.5 |
| Step 7.6 | 64 | 704.77 | 21.02 | 19.44 | 2.40 | 13.5 |
| Step 7.6 | 8 | 702.33 | 13.08 | 11.32 | 2.40 | 6.5 |

## Fixed-rate and overload controls

At **625,000 scheduled messages/s** and 64 credits, both builds completed about **624,500 messages/s**. Step 7.6 still had higher actual-offer delivery p99 in all four pairs, with run medians of **13.10 versus 10.18 µs**. The interval inside receive was almost identical (**3.38 versus 3.40 µs**). Matching the average completion rate leaves some difference in how much accepted work is waiting at the receiver.

On Step 7.6 at that rate, moving to 8 credits reduced actual-offer delivery p99 from **13.10 to 10.36 µs**, with essentially unchanged throughput. Scheduled-to-delivery p99 moved from **53.60 to 58.12 µs**, with mixed per-round changes. A smaller Queue limits how much delay accumulates inside the transport. The scheduled clock also includes the time before a delayed producer offer starts.

At 64 credits, increasing the Step 7.6 scheduled rate from **725,000 to 800,000 messages/s** left verified throughput near **680,000 messages/s**. Actual-offer delivery p99 was **13.22 and 11.62 µs**, while scheduled-to-delivery p99 was **2.70 and 7.24 ms**. The scheduled clock exposes the delay when the producer falls behind.

[Archived figure · Offered rate, verified throughput, delivery and receive-component p99, and accepted backlog on Linux ARM64](../HISTORICAL-FIGURES.md#milestone-7-backlog-sweep)

[Archived figure · Verified throughput, delivery p99, and accepted backlog as Queue credit varies on Linux ARM64](../HISTORICAL-FIGURES.md#milestone-7-backlog-sweep)

The plotted points are medians of per-run metrics and whiskers show full run ranges. Both revisions use the Angaria None green, with an open circle for Step 7.5 and a square for Step 7.6. These results cover the measured single-Queue Spin lane.

## Method

Linux ARM64 ran strict, uninstrumented Release builds pinned to CPUs 2 and 3 for the producer and consumer. Both builds used the same comparison adapter. The baseline is merged Step 7.5 (`e62f120`) and the candidate is merged Step 7.6 (`a332519`). Each release used Spin, a single reliable Queue, RoundRobin, None acknowledgment, fixed Binary payloads of 64 bytes, an owning `send_wait` and finite receive slices. The experiment changes the benchmark pacing and leaves the runtime source as it was at each pin.

The rate sweep holds credit at 64 and schedules rates from 200,000 to 800,000 messages/s. The credit sweep varies the limit from 8 to 256, once at 625,000 scheduled messages/s and once with continuous sends. The pilot found similar completion rates near 621,000 messages/s on both builds at the selected fixed scheduled rate. Four rotations reverse and vary the order, pairing each workload across the two revisions. Each main attempt has 4,096 drained warmup messages and 32,768 verified measured messages.

The sender follows an absolute schedule. A late send retains its original due time even if the previous send occupied its thread. Delivery p99 measures from actual offer through successful receive. Scheduled-to-delivery p99 starts at the original due time and includes that lateness. The producer actively spins to pace offers, so paced producer CPU includes the pacing work.

The latency split measures actual-offer time before the successful receive call and the remaining interval inside it. Each component has its own p99. The backlog lower bound counts later publications whose sends had returned by the start of that receive. The upper bound also counts sends already entered at that instant. These are call-timestamp bounds on queued work ahead, with no reads added to the measured path.

The strict verifier reconstructed **144 main attempts** and **4,718,592 deliveries** from the payload and identity samples, actor transcripts and executed commands. The separate pilot reconstructed all **24 attempts**. [Full numerical summary](summary.json) · [Build and source provenance](provenance.json) · [Archive and replay commands](ARCHIVE.md)
