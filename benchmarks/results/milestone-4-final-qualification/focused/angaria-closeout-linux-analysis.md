# Independent Linux closeout analysis

Source: `/private/tmp/angaria-closeout-download/milestone-4-closeout-linux-x86_64`. Workflow 46174049530 completed successfully. All three cohorts use the same Linux host/job: AMD EPYC 9V45, Microsoft virtualization, 4 vCPUs, GCC 13.3.0. Candidate is `ba8d97d48af8333139a94b8874efa99447913b6f` / 0.4.42; matched BASE is `ee200f06d2f757bfeb6cd7cddbe1b03eb328714b` / 0.4.39. Values below are independently read from retained manifests, summaries and per-attempt reports; raw reconstruction already passed in the workflow, and was not weakened or replaced here.

## Completeness and scope

- Paired controls: all 108 planned attempts complete, no failures.
- Historical status-lookup matrix: all 207 planned attempts complete, no failures.
- Additional ordinary-send matrix: all 207 planned attempts complete, no failures.
- Every report has accepted = delivered, selected ACK counts match its profile, and pending = 0. Each full matrix's aggregate accepted/delivered count is 5,308,416 across all three adapters and includes warmup; ACK aggregate is 1,769,472. Do not label this aggregate as Angaria-only traffic or use it as a throughput denominator.
- All 138 ordinary Angaria attempts report zero measured publication-status lookups and zero uncertain send outcomes, in producer and consumer counters. The normal path was actually exercised; uncertain resolution was not performance-stressed by these successful runs.
- Paired controls are six same-round BASE/HEAD pairs per payload/profile. Each main full-matrix cell has six attempts, while each long-stream cell has three attempts of 131,072 measured messages. Quantiles are per run, never pooled.

## Matched code comparison: historical status workload

The headline percentage is the median of six HEAD/BASE ratios, **not** a ratio of revision medians. Rates/ranges below are separate revision statistics in thousands of completed messages/s.

| Payload | Mode | Paired throughput change | BASE median [range] | HEAD median [range] | Wins |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B | Unacknowledged | +67.8779% | 709.6 [691.2–715.7] | 1183.2 [857.3–1195.6] | 6/6 |
| 64 B | Acknowledged | +126.7589% | 414.6 [404.6–426.5] | 941.7 [921.1–962.5] | 6/6 |
| 256 B | Unacknowledged | +51.9631% | 587.1 [580.0–595.2] | 890.7 [880.6–907.3] | 6/6 |
| 256 B | Acknowledged | +94.7554% | 371.0 [364.0–378.0] | 732.9 [662.2–735.1] | 6/6 |
| 1,024 B | Unacknowledged | +25.8438% | 353.8 [344.4–365.3] | 437.9 [433.4–453.2] | 6/6 |
| 1,024 B | Acknowledged | +52.9290% | 265.7 [259.3–268.8] | 409.3 [393.0–413.2] | 6/6 |

All six Angaria ranges are disjoint from BASE despite the retained low 64-byte HEAD observation. Nanomsg paired throughput shifts are +2.6185%, −0.6026%, and −1.0251% for 64/256/1,024 bytes. Do not subtract those control shifts from Angaria or treat them as a perfect host correction.

Paired delivery-p99 ratios for U/ACK are 0.8293/0.5151 at 64 B, 0.6754/0.5947 at 256 B and 0.8264/0.7234 at 1 KiB. Paired inclusive-CPU ratios are 0.5960/0.4413, 0.6587/0.5139, and 0.7949/0.6543 respectively. Nanomsg p99 also varies, so its favorable tails remain visible.

These data qualify the already-merged ownership optimization across three payloads on this host. Step 4.40 adds qualification and a new benchmark workload; it does not author another runtime optimization. Old Linux jobs used different processors/VM environments and cannot supply a direct temporal before/after comparison.

## Current ordinary-send workload against nanomsg

These are medians of separate per-run observations. U/ACK retain accepted recording/replay; ACK additionally certifies consumer processing. Nanomsg has neither contract. Delivery and ACK-return latency are separate boundaries.

| Payload | Profile | Completed k/s | Delivery p50, µs | Delivery p99, µs | Consumer-ACK p99, µs |
| --- | --- | ---: | ---: | ---: | ---: |
| 64 B | U | 1463.266 | 4.704 | 8.402 | — |
| 64 B | ACK | 942.657 | 8.197 | 15.744 | 16.165 |
| 64 B | nanomsg | 576.262 | 4.744 | 17.492 | — |
| 256 B | U | 1004.195 | 7.151 | 13.150 | — |
| 256 B | ACK | 728.474 | 10.678 | 20.170 | 21.071 |
| 256 B | nanomsg | 498.496 | 5.569 | 19.109 | — |
| 1,024 B | U | 489.824 | 15.742 | 25.088 | — |
| 1,024 B | ACK | 414.183 | 19.663 | 28.206 | 29.794 |
| 1,024 B | nanomsg | 342.672 | 9.675 | 20.890 | — |

Throughput exceeds nanomsg at every core payload on this host. A universal latency win would be false: both Angaria modes have worse 1-KiB delivery p50 and p99, ACK has worse 256-byte p99, and ACK median delivery is slower at 64 B as well. At 256 B unacknowledged p50 is slower despite its lower p99. Keep these mixed outcomes explicit.

## Ordinary-send versus status-lookup workload

The two full matrices ran sequentially on the same host and built candidate, not as adjacent paired workload trials. Their differences are a workload comparison, not an implementation speedup. Nanomsg's separate core64 medians are 571.651k/s and 576.262k/s, a small control shift retained without adjustment.

For 64-byte unacknowledged delivery, status-workload median throughput is 1174.137k/s versus ordinary-send 1463.266k/s, an observed +24.6%. But delivery p50 rises 1.329→4.704 µs and p99 rises 4.235→8.402 µs. Producer credit waits increase approximately 0.001→0.122 per publication, while consumer receive timeouts fall 0.189→0.062. This is consistent with a faster producer filling its bounded K=8 pipeline; actual occupancy is not measured, so do not present the explanation as proven cache/synchronization attribution.

Acknowledged throughput is essentially unchanged (940.008→942.657k/s), while p99 shifts 14.760→15.744 µs. Less producer work does not establish the same gain when another pipeline stage limits completion. At 256 B the unacknowledged rates are 891.451→1004.195k/s; at 1 KiB, 444.542→489.824k/s, again with higher ordinary-send delivery latency.

## Credit and latency are a tradeoff

| K | Ordinary U k/s | U delivery p99, µs | Ordinary ACK k/s | ACK delivery p99, µs |
| --- | ---: | ---: | ---: | ---: |
| 1 | 681.695 | 3.975 | 609.954 | 4.787 |
| 8 | 1463.266 | 8.402 | 942.657 | 15.744 |
| 64 | 1573.645 | 49.682 | 966.285 | 79.532 |

Increasing K=8→64 buys about 7.5% U throughput or 2.5% ACK throughput while raising delivery p99 around 5.9×/5.1×. It should not be advertised as an unconditional optimization. Nanomsg's socket buffering is not identical to logical credit K; comparing their slow-reader latencies also compares admission/buffering behavior.

## Longer streams, maxima and deliberate pause

For ordinary-send long64, completed medians are U/ACK/nanomsg = 1466.034/945.676/574.687k/s. Median per-run delivery p99.9 values are 27.186/28.109/29.904 µs. U p99.9 range is 27.110–27.307; ACK 27.362–28.187; nanomsg 28.805–202.891 µs. Worst observed delivery maxima across the three attempts are 86.476/170.693/350.283 µs. ACK-return p99.9 median is 28.499 µs, with worst max 171.083 µs.

The separate historical-status long matrix retains a nanomsg outlier: one run has delivery p99.9 2,132.633 µs and max 2,425.244 µs. Its ordinary cohort does not contain that same event; do not discard the first or claim the second disproves it. Historical-status Angaria long maxima reach 105.209 µs U and 312.519 µs ACK. Host causes are not isolated by these reports.

The injected 20-ms consumer pause appears in every profile's worst maximum (~20.10–20.12 ms). Angaria's p99 stays in microseconds in that case while nanomsg p99 is ~19.95 ms, but this reflects different fractions of messages affected by their buffering. A small Angaria p99 does **not** remove the deliberate pause or prove stall-free operation.

Outside deliberately delayed cells, ordinary U paced100k has one 378.989-µs maximum; ACK long reaches 170.693 µs. Finite short runs, even with good p99/p99.9, do not provide hard upper bounds or eliminate preemption/page-fault/writeback exposure.

## Offered load and CPU attribution

Both ordinary Angaria modes track 50k/s and 100k/s offered rates. The few messages/s above nominal follow finite suffix/window accounting, not excess sustained capacity or scheduling failure.

Ordinary scheduled-delivery p99 medians at 50k/s are U/ACK/nanomsg = 3.090/3.998/28.151 µs; at 100k/s, 7.404/6.734/24.441 µs. At100k, U scheduled-p99 ranges 6.697–21.997 µs, with producer-lag-p99 median 3.769 µs and range 0.059–6.018; ACK scheduled-p99 ranges 4.282–8.157, with lag-p99 median 1.500 µs. The results do not show the earlier large catch-up debt, but retain this smaller lateness. Scheduled metrics from unpaced saturation cells are not offered-rate evidence.

Paced CPU is dominated by spinning through idle schedule intervals: totals are about40 µs/publication at50k/s and20 µs/publication at100k/s, near two busy cores. Do not describe those as isolated API costs.

The slow-consumer cell deliberately adds **50 µs of busy application processing per message**. Ordinary U/ACK/nanomsg rates are 19.698/19.550/19.434k/s. Inclusive total CPU is 101.477/102.246/52.957 µs/publication, but that includes the programmed application work. Median producer/consumer CPU is U50.739/50.738 µs, ACK51.124/51.122 µs, nanomsg2.015/50.943 µs. Thus the observed extra CPU is primarily the busy Angaria producer waiting for bounded credit, rather than all100 µs being library overhead. This supports milestone7 waiting/backpressure work; it also compares buffering choices. No major faults occur in these slow cells.

Slow-consumer delivery p99 is 463.425/467.659/18,296.729 µs. ACK-return p99 is 518.256 µs, with the extra ~50 µs matching injected application delay. Lower Angaria latency here is a useful bounded-backlog property, not proof of an intrinsically faster transport at every equal buffering policy.

## Retained history and exit interpretation

Ordinary U H=0/8,192/65,536 rate medians are 1453.546/1463.266/1460.582k/s; ACK923.451/942.657/937.050k/s. Observed ranges overlap. There is no observed history-length-driven hot-path collapse across these bounds. This is warmed steady-state evidence; setup/replacement scans happen outside that window and remain separately qualified.

The Linux data support closing the original performance hold with explicit limits. All matched Angaria controls improve, full current matrices complete, ordinary-send behavior is visible, and slow/credit/tail weaknesses remain explainable constraints/backlog rather than hidden failures. They do not establish indefinite log capacity, multi-input/fan-out scaling, exact execution-order replay, a universal nanomsg latency win, or a hard-real-time guarantee. Final integration still needs its own review/CI and the macOS ARM64 assessment; those are outside this Linux-only analysis.
