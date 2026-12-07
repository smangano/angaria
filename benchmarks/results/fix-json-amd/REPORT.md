# AMD direct receive profiling

The wide destination cache’s 1,024-byte throughput regression largely disappeared when the cache fit inside the baseline publication view. Compact recovered throughput and consumer CPU time, with mixed delivery p99. Keep both variants on the experiment branch. The small gain in one shallow JSON case merits confirmation before deployment.

All three measured allocations were AMD EPYC 9V74 VMs running GCC 13.3 with `-O3 -DNDEBUG`. An Intel allocation was logged and skipped. Each range below spans the six per-allocation, per-format medians for FIX and JSON. Positive throughput changes and negative latency changes are favorable. [Full tables and per-allocation plots](TABLES.md) · [Qualification run](https://github.com/smangano/angaria/actions/runs/47799171728)

| Payload | Queue credits | Ack mode | Wide completed throughput Δ | Compact completed throughput Δ | Wide delivery p99 Δ | Compact delivery p99 Δ |
| --- | ---: | --- | ---: | ---: | ---: | ---: |
| 1,024 B | 8 | None | −18.4% to −17.0% | −0.5% to +1.8% | +0.1% to +14.8% | −9.3% to +3.1% |
| 1,024 B | 64 | None | −23.0% to −21.6% | −0.4% to +2.4% | +20.2% to +44.3% | −14.2% to +2.7% |
| 1,024 B | 64 | Required | −16.1% to −14.8% | −1.7% to +0.1% | +13.6% to +27.6% | −1.7% to +3.1% |

At 64 credits and 1,024 bytes in None, wide increased consumer CPU time per message by 28.0–30.1% and increased the median Queue-full retry count from 0.05–0.11 to 0.33–0.40 per message. Compact brought consumer CPU time to −2.4% to +0.4% of baseline and retries to 0.04–0.10 per message. The throughput penalty was already present with eight credits. The deeper Queue amplified the p99 penalty under this offered load.

The best repeatable case for compact was 72-byte JSON in None at eight credits. Throughput medians rose 0.4–2.6% and p99 medians fell 1.3–3.7% on all three allocations. Both metrics improved together in 10 of the 18 individual rounds for that case. Required mode showed mixed p99 changes, including a 19.4% increase for 72-byte JSON at eight credits on one allocation.

## GCC code generation

| Variant | Private publication view (B) | Stack reserved by `decode_reference` (B) | Linked `destination_at` text (B) |
| --- | ---: | ---: | ---: |
| Baseline | 304 | 664 | 129 |
| Wide | 328 | 712 | 192 |
| Compact | 304 | 664 | 236 |

The baseline direct path calls `read_destination`. The wide path checks its tag and loads two 16-byte chunks. Compact checks the Queue ID tag, loads two 8-byte fields, and writes the already validated status and reason into the result. Both cached paths skip the second destination decode for direct delivery. Both retain the full byte decoder for the other routes and run the same validation at publication decode. The reported stack sizes are the explicit stack-pointer subtractions in the linked `decode_reference` prologues, excluding saved registers. All three runner binaries showed the same values. [Compact patch](https://github.com/smangano/angaria/commit/4580ea9) · [Linked assembly summaries](summaries)

Recovering the baseline layout also recovered most of the performance. That points to the wide representation and its generated code as the useful optimization target. The compact variant changes both the copied footprint and how the destination result is constructed, so this test cannot assign the penalty specifically to the larger stack reservation or to cache refills.

## Hardware counters

No AMD allocation exposed a usable CPU performance monitoring unit (PMU). On all three measured VMs, `sudo perf` reported `cycles:u`, `instructions:u` and the AMD L1 data-cache refill event `rDF44:u` as unsupported. The kernel event-source inventory had no CPU PMU. The preliminary direct system-call probe also failed to open cycles or instructions as root on the AMD EPYC 7763 and 9V45 VMs. There are no measured cycles, retired instructions, or cache refills per message. The consumer’s process CPU time per message above comes from the worker clock. The counter comparison requires an AMD Linux host with an exposed PMU. [Preliminary PMU probe](https://github.com/smangano/angaria/actions/runs/47798292332) · [AMD core PMU event table](https://docs.amd.com/r/en-US/57368-uProf-user-guide/7.9.1.2.-Predefined-Core-PMC-Events)

## Method

Each AMD allocation ran six rounds. Within each FIX or JSON workload, one round ran all three revisions back to back. The six rounds used all six revision orders. Each run verified 8,192 measured messages after 512 warmup messages. The workload used one producer, one consumer and one recorded Queue. The harness pinned producer and consumer processes to separate runner CPUs. The payload bytes were already encoded. Receipt returns Queue credit in both modes. Required also records an explicit consumer acknowledgment for each delivery.

The producer sent as fast as credit allowed in both cases. Eight credits tested shallow backlog. Sixty-four credits allowed a deeper saturated backlog. The harness also recorded Queue-full retries and the number of later sends that had already returned at delivery. That number is a backlog indicator based on observed call timestamps.

Throughput is verified completed messages per second, with acknowledgment included where Required applies. Delivery p99 is the 99th percentile from the start of the producer's send attempt to receive return, including Queue-full retries and ending before acknowledgment. The tables use medians of matched within-round changes from baseline, and retain each allocation's results separately.

The expected result was lower delivery p99 with throughput at or above baseline. The three lanes used the same worker source, fixture bytes, GCC Release flags and linked dependency pin. Diagnostics and link-time optimization were disabled. Code comparisons use the exact linked ELF files that produced the measurements, and the layout probe uses their GCC compiler and source checkout. A static instruction count describes the compiled symbol. It cannot measure which instructions ran or how many retired.

On all three allocations, the median p99 backlog indicator reached seven later send returns with eight credits and 63 with 64 credits for every cell and variant. Both workloads exercised credit pressure. The eight-credit run answers the shallow-Queue question under continuous load.

## Verification

The Linux workflow verified 864 timing attempts. Mac Studio’s strict run passed 1,337 tests and skipped the opt-in disk-capacity test. The Mac smoke run independently verified 48 attempts. The first Linux attempt built all variants on two AMD allocations and stopped at disassembly because the script passed mangled symbols to GNU objdump in demangling mode. The corrected run uses symbol address ranges and keeps generated probe sources under the ignored build directory. The raw archive preserves both runs and their stderr. [Archive, checksums, and replay](ARCHIVE.md)
