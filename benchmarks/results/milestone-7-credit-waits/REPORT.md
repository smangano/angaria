# Step 7.5 producer credit waits on macOS ARM64 and Linux ARM64

Framework **0.7.5** adds a bounded, cancelable `QueueWriter::send_wait` for reliable direct Queues. It waits for transport credit, the space a receive returns to its Queue. A parked producer leaves the Task available to writers on other Queues. The caller supplies the publication ID so it can resolve acceptance after a timeout, cancellation or producer replacement. [Endpoint wait contract](../../../docs/endpoint-waits.md#direct-writer-credit-wait)

## Linux ARM64

With one credit and a receiver paced at 2 ms, native EventFd waiting reduced producer CPU by about **98 percentage points** in both acknowledgment modes at the same **0.50 k verified messages/s**. The upper bound for credit-to-accept p99 increased by about **268 µs in None mode** and **299 µs in Required mode**. The credit store occurs inside the qualifying receive call. These bounds include receiver and producer call overhead and operating-system scheduling.

| Acknowledgment mode | Retry producer CPU (%) | EventFd wait producer CPU (%) | Retry credit-to-accept upper p99 (µs) | EventFd wait credit-to-accept upper p99 (µs) |
| --- | ---: | ---: | ---: | ---: |
| None | 99.96 | 1.59 | 102.49 | 370.87 |
| Required | 99.97 | 1.48 | 115.01 | 414.48 |

At 64 credits, native wait throughput was lower than buffered retries on the same revision in both None lanes and in Required EventFd. The median number of sends already pending at the qualifying receive was zero in both None native lanes. Their shorter delivery p99 is consistent with a less occupied Queue. The throughput comparison measures the owning wait API with both result allocation and wait admission. The individual costs remain unmeasured.

| Backend | Acknowledgment mode | Retry throughput (k messages/s) | Native throughput (k messages/s) | Paired throughput change | Retry delivery p99 (µs) | Native delivery p99 (µs) | Retry acknowledgment p99 (µs) | Native acknowledgment p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| Spin | None | 807.70 | 693.65 | −14.3% | 81.72 | 8.06 | — | — |
| EventFd | None | 767.70 | 655.43 | −14.4% | 86.82 | 7.84 | — | — |
| Spin | Required | 427.82 | 425.66 | −0.8% | 193.27 | 194.07 | 194.07 | 194.90 |
| EventFd | Required | 395.75 | 345.05 | −13.1% | 205.68 | 231.95 | 206.54 | 232.85 |

## Immediate-send controls

The matched Required direct control lost throughput in all six pairs on both hosts. Linux ARM64's paired change was **−2.5%** (range **−3.0% to −1.9%**). macOS ARM64's was **−2.0%** (range **−3.8% to −1.0%**). None direct changes were **−0.3%** and **+0.5%**, respectively. The timings cover the whole direct path across the two revisions. The cause of the Required regression remains open.

Linux ARM64's ordinary two-route Publishing paired throughput rose **3.8% in None** and **2.7% in Required**. macOS ARM64's Required Publishing throughput was flat in the main rounds. Its paired delivery p99 rose **26.9%** and acknowledgment p99 rose **26.7%**. In six fresh matched pairs with the same executables, delivery p99 moved from **217.5 to 169.0 µs** and its paired median changed **−26.3%** (range **−48.5% to +97.5%**). Acknowledgment p99 moved from **217.5 to 169.5 µs**. Both cohorts are retained. [macOS ARM64 Publishing confirmation](mac-publishing-confirmation.json)

## macOS ARM64 credit waits

The one-credit Spin workload consumed about **99% producer CPU** with either send method at **0.50 k verified messages/s**. Native waiting eliminated about **5.9 million application-level `QueueFull` retries per round**. At 64 credits, native Spin versus candidate buffered retries changed paired throughput by **−2.7% in None** and **+6.1% in Required**. Use the paced one-credit case to compare wake behavior because the fraction of calls pending before the qualifying receive differs across the sustained lanes.

[Archived figure · Blocked producer CPU, credit-to-accept upper p99, and sustained throughput on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-7-credit-waits)

Blue denotes Angaria Required and green denotes Angaria None. The figure compares the credit wait lanes. The immediate-send table includes classic nanomsg.

## What was measured

The matched Release builds compare the **0.7.4** staging baseline (`139d5d1`) with the **0.7.5** runtime under test (`bcbd531`). Both use the same comparison adapter and fixed 64-byte Binary payloads. macOS ARM64 runs Spin. Linux ARM64 runs Spin and EventFd with the producer on CPU 2 and the receiver on CPU 3. The two-route Publishing control also uses CPU 4 for its second receiver.

The one-credit case holds the consumer to a receive every 2 ms for 512 messages. The 64-credit case offers 16,384 messages without receive pacing. The retry lane repeats buffered `send` on `QueueFull` with the original publication ID. The native lane calls `send_wait` with the same ID and a finite deadline, and includes its owning result allocation. Both lanes use zero-time receive probes, so the EventFd comparison isolates producer-side parking. None verifies delivery. Required also verifies the processing acknowledgment. The ordinary direct and two-route Publishing controls use immediate sends with matched classic nanomsg 1.3.0 IPC lanes. Angaria retains accepted publications. The nanomsg lanes verify IPC delivery.

The six rotations vary case and lane order. Throughput counts verified completed messages per second. The two-route case counts logical publications completed at the last receiver, including the last acknowledgment in Required mode. Delivery p99 and acknowledgment p99 use separate columns. Producer CPU is process CPU time divided by phase wall time, including the notification worker.

The credit store falls between the qualifying receiver's call start and return. The runner uses the message one Queue capacity earlier to identify the receive that could free a slot. It reports lower and upper bounds from that receive to the successful producer call's return, using only sends whose call started before the qualifying receive began. The credit-to-accept figures are upper bounds that include return overhead. The report uses medians of per-run metrics, and paired percentages use the median of the per-round changes.

The expected result was lower CPU while blocked under EventFd, a modest wakeup cost, and stable immediate-path controls.

## Correctness and raw evidence

macOS ARM64 passed **1,235/1,235** strict Release tests. Linux ARM64 passed **1,250/1,250**. Both used diagnostics and `-Wall -Wextra -Werror`. On Linux ARM64, four Linux credit-wake tests also passed eight repetitions each. The tests exercise duplicate-writer contention, another Queue sending while the first Queue is full, credit return, cancellation around commit, same-ID acceptance through a competing sender, supersession by a later original, and independently launched producer and consumer replacement. Lesson 25 runs a full one-credit Queue through expiration, delayed credit return and a stop request. [Runnable primer](../../../docs/primer.md#25-wait-for-room-in-a-full-queue)

The runner verified **132 macOS ARM64** and **204 Linux ARM64** qualification attempts against the original per-message rows. Those runs account for **3,790,848** completed logical publications and **4,773,888** verified deliveries. It also verified **22 macOS ARM64** and **34 Linux ARM64** smoke attempts and all **12** separate macOS ARM64 Publishing confirmation attempts. The archive retains the initial test fixture and benchmark preflight failures alongside successful runs. [Archive and reproduction](ARCHIVE.md) · [Source and measurement provenance](provenance.json) · [macOS ARM64 summary](mac-summary.json) · [Linux ARM64 summary](neo-summary.json)

<details>
<summary>Complete matched measurements and paired ranges</summary>

### Per-lane medians

| Host | Workload | Revision | Backend | Sender | Mode | Verified throughput (k messages/s) | Producer CPU (%) | Credit-to-accept p99 bounds (µs) | Delivery p99 (µs) | Acknowledgment p99 (µs) |
| --- | --- | --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | One credit, 2 ms receiver pace | baseline | spin | retry | None | 0.50 | 99.36 | 17.50–18.50 | 4,380.00 | — |
| macOS ARM64 | One credit, 2 ms receiver pace | baseline | spin | retry | Required | 0.50 | 99.46 | 10.50–13.50 | 4,421.50 | 4,422.00 |
| macOS ARM64 | One credit, 2 ms receiver pace | candidate | spin | native | None | 0.50 | 99.34 | 26.50–27.00 | 4,409.00 | — |
| macOS ARM64 | One credit, 2 ms receiver pace | candidate | spin | native | Required | 0.50 | 99.44 | 8.50–11.00 | 4,400.50 | 4,401.50 |
| macOS ARM64 | One credit, 2 ms receiver pace | candidate | spin | retry | None | 0.50 | 99.46 | 8.50–10.00 | 4,365.50 | — |
| macOS ARM64 | One credit, 2 ms receiver pace | candidate | spin | retry | Required | 0.50 | 99.31 | 14.00–15.00 | 4,397.00 | 4,397.00 |
| macOS ARM64 | Sustained, 64 credits | baseline | spin | retry | None | 1,610.22 | 65.57 | 1.00–2.00 | 30.00 | — |
| macOS ARM64 | Sustained, 64 credits | baseline | spin | retry | Required | 1,132.67 | 73.10 | 1.00–3.00 | 123.50 | 123.50 |
| macOS ARM64 | Sustained, 64 credits | candidate | spin | native | None | 1,535.12 | 69.39 | 19.00–22.00 | 25.00 | — |
| macOS ARM64 | Sustained, 64 credits | candidate | spin | native | Required | 1,172.44 | 74.48 | 1.00–3.00 | 80.50 | 81.00 |
| macOS ARM64 | Sustained, 64 credits | candidate | spin | retry | None | 1,588.60 | 65.60 | 1.00–2.00 | 30.50 | — |
| macOS ARM64 | Sustained, 64 credits | candidate | spin | retry | Required | 1,095.87 | 72.93 | 1.00–3.00 | 165.00 | 165.00 |
| macOS ARM64 | Ordinary direct | baseline | spin | immediate | None | 1,656.67 | 64.01 | — | 29.00 | — |
| macOS ARM64 | Ordinary direct | baseline | spin | immediate | Required | 1,193.67 | 72.21 | — | 85.00 | 85.50 |
| macOS ARM64 | Ordinary direct | candidate | socket | immediate | nanomsg | 1,345.05 | 100.02 | — | 11.50 | — |
| macOS ARM64 | Ordinary direct | candidate | spin | immediate | None | 1,644.41 | 63.64 | — | 28.50 | — |
| macOS ARM64 | Ordinary direct | candidate | spin | immediate | Required | 1,161.38 | 71.42 | — | 144.50 | 144.50 |
| macOS ARM64 | Ordinary Publishing, two routes | baseline | spin | immediate | None | 704.33 | — | — | 25.50 | — |
| macOS ARM64 | Ordinary Publishing, two routes | baseline | spin | immediate | Required | 593.20 | — | — | 156.50 | 157.00 |
| macOS ARM64 | Ordinary Publishing, two routes | candidate | socket | immediate | nanomsg | 437.35 | — | — | 31.00 | — |
| macOS ARM64 | Ordinary Publishing, two routes | candidate | spin | immediate | None | 746.59 | — | — | 14.00 | — |
| macOS ARM64 | Ordinary Publishing, two routes | candidate | spin | immediate | Required | 592.41 | — | — | 203.00 | 203.50 |
| Linux ARM64 | One credit, 2 ms receiver pace | baseline | eventfd | retry | None | 0.50 | 99.96 | 7.00–116.47 | 4,161.73 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | baseline | eventfd | retry | Required | 0.50 | 99.96 | 5.76–145.34 | 4,188.31 | 4,204.90 |
| Linux ARM64 | One credit, 2 ms receiver pace | baseline | spin | retry | None | 0.50 | 99.96 | 5.24–108.77 | 4,140.28 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | baseline | spin | retry | Required | 0.50 | 99.96 | 6.80–144.91 | 4,182.51 | 4,199.06 |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | eventfd | native | None | 0.50 | 1.59 | 360.93–370.87 | 4,231.55 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | eventfd | native | Required | 0.50 | 1.48 | 369.79–414.48 | 4,256.92 | 4,276.50 |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | eventfd | retry | None | 0.50 | 99.96 | 7.42–102.49 | 4,146.81 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | eventfd | retry | Required | 0.50 | 99.97 | 7.14–115.01 | 4,133.15 | 4,162.66 |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | spin | native | None | 0.50 | 99.96 | 7.36–102.16 | 4,150.75 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | spin | native | Required | 0.50 | 99.96 | 7.40–131.02 | 4,166.60 | 4,183.73 |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | spin | retry | None | 0.50 | 99.96 | 7.44–102.03 | 4,143.31 | — |
| Linux ARM64 | One credit, 2 ms receiver pace | candidate | spin | retry | Required | 0.50 | 99.96 | 7.52–135.29 | 4,172.26 | 4,192.07 |
| Linux ARM64 | Sustained, 64 credits | baseline | eventfd | retry | None | 786.19 | 99.91 | 2.00–2.92 | 54.48 | — |
| Linux ARM64 | Sustained, 64 credits | baseline | eventfd | retry | Required | 408.10 | 99.92 | 2.50–8.80 | 201.64 | 202.48 |
| Linux ARM64 | Sustained, 64 credits | baseline | spin | retry | None | 818.50 | 99.92 | 2.64–7.42 | 81.44 | — |
| Linux ARM64 | Sustained, 64 credits | baseline | spin | retry | Required | 438.89 | 99.92 | 2.52–9.02 | 192.69 | 193.51 |
| Linux ARM64 | Sustained, 64 credits | candidate | eventfd | native | None | 655.43 | 99.92 | — | 7.84 | — |
| Linux ARM64 | Sustained, 64 credits | candidate | eventfd | native | Required | 345.05 | 89.97 | 6.14–13.04 | 231.95 | 232.85 |
| Linux ARM64 | Sustained, 64 credits | candidate | eventfd | retry | None | 767.70 | 99.91 | 4.54–9.09 | 86.82 | — |
| Linux ARM64 | Sustained, 64 credits | candidate | eventfd | retry | Required | 395.75 | 99.93 | 2.50–8.82 | 205.68 | 206.54 |
| Linux ARM64 | Sustained, 64 credits | candidate | spin | native | None | 693.65 | 99.93 | — | 8.06 | — |
| Linux ARM64 | Sustained, 64 credits | candidate | spin | native | Required | 425.66 | 99.91 | 2.88–17.77 | 194.07 | 194.90 |
| Linux ARM64 | Sustained, 64 credits | candidate | spin | retry | None | 807.70 | 99.91 | 2.70–7.78 | 81.72 | — |
| Linux ARM64 | Sustained, 64 credits | candidate | spin | retry | Required | 427.82 | 99.93 | 2.36–8.75 | 193.27 | 194.07 |
| Linux ARM64 | Ordinary direct | baseline | spin | immediate | None | 840.67 | 99.90 | — | 81.55 | — |
| Linux ARM64 | Ordinary direct | baseline | spin | immediate | Required | 448.02 | 99.92 | — | 188.38 | 189.18 |
| Linux ARM64 | Ordinary direct | candidate | socket | immediate | nanomsg | 621.56 | 99.95 | — | 23.33 | — |
| Linux ARM64 | Ordinary direct | candidate | spin | immediate | None | 836.36 | 99.90 | — | 80.27 | — |
| Linux ARM64 | Ordinary direct | candidate | spin | immediate | Required | 437.80 | 99.93 | — | 190.53 | 191.31 |
| Linux ARM64 | Ordinary Publishing, two routes | baseline | spin | immediate | None | 481.81 | — | — | 234.43 | — |
| Linux ARM64 | Ordinary Publishing, two routes | baseline | spin | immediate | Required | 334.03 | — | — | 358.06 | 359.64 |
| Linux ARM64 | Ordinary Publishing, two routes | candidate | socket | immediate | nanomsg | 272.19 | — | — | 31.72 | — |
| Linux ARM64 | Ordinary Publishing, two routes | candidate | spin | immediate | None | 504.67 | — | — | 169.71 | — |
| Linux ARM64 | Ordinary Publishing, two routes | candidate | spin | immediate | Required | 341.00 | — | — | 333.53 | 334.89 |

### Paired comparisons

| Host | Workload | Candidate lane | Control | Paired throughput change | Paired delivery p99 change | Paired acknowledgment p99 change |
| --- | --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | One credit, 2 ms receiver pace | spin native None | candidate spin retry rr-none | 0.0% (0.0% to 0.0%) | +1.2% (-0.2% to +2.7%) | — |
| macOS ARM64 | One credit, 2 ms receiver pace | spin native Required | candidate spin retry rr-required | 0.0% (0.0% to 0.0%) | +0.2% (-1.6% to +1.3%) | +0.3% (-1.6% to +1.3%) |
| macOS ARM64 | One credit, 2 ms receiver pace | spin retry None | baseline spin retry rr-none | 0.0% (0.0% to 0.0%) | -0.2% (-2.3% to +0.9%) | — |
| macOS ARM64 | One credit, 2 ms receiver pace | spin retry Required | baseline spin retry rr-required | 0.0% (0.0% to 0.0%) | -0.5% (-1.2% to +0.4%) | -0.5% (-1.2% to +0.5%) |
| macOS ARM64 | Sustained, 64 credits | spin native None | candidate spin retry rr-none | -2.7% (-8.8% to +47.4%) | -18.0% (-40.0% to +8.3%) | — |
| macOS ARM64 | Sustained, 64 credits | spin native Required | candidate spin retry rr-required | +6.1% (+4.4% to +20.9%) | -31.6% (-60.4% to -12.6%) | -31.3% (-60.4% to -12.0%) |
| macOS ARM64 | Sustained, 64 credits | spin retry None | baseline spin retry rr-none | -1.8% (-28.4% to +1.2%) | +1.7% (-6.2% to +20.0%) | — |
| macOS ARM64 | Sustained, 64 credits | spin retry Required | baseline spin retry rr-required | -2.0% (-14.0% to -0.3%) | +5.5% (-25.8% to +136.7%) | +5.5% (-25.8% to +136.7%) |
| macOS ARM64 | Ordinary direct | spin immediate None | baseline spin immediate rr-none | +0.5% (-8.8% to +10.8%) | -3.4% (-3.4% to +6.9%) | — |
| macOS ARM64 | Ordinary direct | spin immediate Required | baseline spin immediate rr-required | -2.0% (-3.8% to -1.0%) | -9.4% (-27.6% to +142.7%) | -9.1% (-27.9% to +144.0%) |
| macOS ARM64 | Ordinary Publishing, two routes | spin immediate None | baseline spin immediate native-none | +10.6% (-28.1% to +25.2%) | -24.7% (-63.2% to +270.0%) | — |
| macOS ARM64 | Ordinary Publishing, two routes | spin immediate Required | baseline spin immediate native-required | 0.0% (-30.2% to +5.1%) | +26.9% (-43.1% to +120.6%) | +26.7% (-43.3% to +120.6%) |
| Linux ARM64 | One credit, 2 ms receiver pace | eventfd native None | candidate eventfd retry rr-none | 0.0% (0.0% to 0.0%) | +2.4% (-1.8% to +3.1%) | — |
| Linux ARM64 | One credit, 2 ms receiver pace | eventfd native Required | candidate eventfd retry rr-required | 0.0% (0.0% to 0.0%) | +2.9% (+1.1% to +4.3%) | +2.4% (+1.7% to +3.9%) |
| Linux ARM64 | One credit, 2 ms receiver pace | eventfd retry None | baseline eventfd retry rr-none | 0.0% (0.0% to 0.0%) | -0.5% (-1.9% to +0.3%) | — |
| Linux ARM64 | One credit, 2 ms receiver pace | eventfd retry Required | baseline eventfd retry rr-required | 0.0% (0.0% to 0.0%) | -0.9% (-1.6% to -0.1%) | -0.8% (-1.9% to +0.1%) |
| Linux ARM64 | One credit, 2 ms receiver pace | spin native None | candidate spin retry rr-none | 0.0% (0.0% to 0.0%) | -0.1% (-1.2% to +2.8%) | — |
| Linux ARM64 | One credit, 2 ms receiver pace | spin native Required | candidate spin retry rr-required | 0.0% (0.0% to 0.0%) | +0.1% (-1.7% to +1.5%) | 0.0% (-1.5% to +1.7%) |
| Linux ARM64 | One credit, 2 ms receiver pace | spin retry None | baseline spin retry rr-none | 0.0% (0.0% to 0.0%) | 0.0% (-2.2% to +0.7%) | — |
| Linux ARM64 | One credit, 2 ms receiver pace | spin retry Required | baseline spin retry rr-required | 0.0% (0.0% to 0.0%) | -0.4% (-1.2% to +0.9%) | -0.3% (-0.9% to +0.9%) |
| Linux ARM64 | Sustained, 64 credits | eventfd native None | candidate eventfd retry rr-none | -14.4% (-16.5% to -12.5%) | -90.6% (-91.1% to -79.0%) | — |
| Linux ARM64 | Sustained, 64 credits | eventfd native Required | candidate eventfd retry rr-required | -13.1% (-13.7% to -12.1%) | +12.7% (+10.7% to +17.9%) | +12.7% (+10.7% to +17.9%) |
| Linux ARM64 | Sustained, 64 credits | eventfd retry None | baseline eventfd retry rr-none | -3.1% (-3.7% to -0.3%) | +11.8% (+2.0% to +164.6%) | — |
| Linux ARM64 | Sustained, 64 credits | eventfd retry Required | baseline eventfd retry rr-required | -2.8% (-3.6% to -2.1%) | +1.5% (-1.2% to +4.6%) | +1.5% (-1.2% to +4.6%) |
| Linux ARM64 | Sustained, 64 credits | spin native None | candidate spin retry rr-none | -14.3% (-15.5% to -13.0%) | -90.3% (-91.0% to -88.9%) | — |
| Linux ARM64 | Sustained, 64 credits | spin native Required | candidate spin retry rr-required | -0.8% (-1.4% to +0.1%) | 0.0% (-2.0% to +1.6%) | 0.0% (-2.0% to +1.6%) |
| Linux ARM64 | Sustained, 64 credits | spin retry None | baseline spin retry rr-none | -1.5% (-2.2% to -0.4%) | -0.7% (-6.0% to +5.0%) | — |
| Linux ARM64 | Sustained, 64 credits | spin retry Required | baseline spin retry rr-required | -2.5% (-3.0% to -1.1%) | +0.3% (-2.2% to +2.3%) | +0.3% (-2.2% to +2.3%) |
| Linux ARM64 | Ordinary direct | spin immediate None | baseline spin immediate rr-none | -0.3% (-2.7% to +0.9%) | -2.8% (-46.0% to +5.7%) | — |
| Linux ARM64 | Ordinary direct | spin immediate Required | baseline spin immediate rr-required | -2.5% (-3.0% to -1.9%) | +1.6% (-1.0% to +4.4%) | +1.6% (-1.0% to +4.4%) |
| Linux ARM64 | Ordinary Publishing, two routes | spin immediate None | baseline spin immediate native-none | +3.8% (-7.1% to +14.4%) | -31.8% (-81.8% to +43.1%) | — |
| Linux ARM64 | Ordinary Publishing, two routes | spin immediate Required | baseline spin immediate native-required | +2.7% (+0.2% to +7.3%) | -3.0% (-23.3% to +5.6%) | -3.1% (-23.3% to +5.6%) |

</details>
