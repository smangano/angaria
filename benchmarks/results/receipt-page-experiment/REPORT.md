# Does preparing the first MiB of a receipt ledger improve delivery latency?

**Keep this patch as an experiment. Retain lazy receipt initialization as the runtime default.** On Neo, the improvement in mixed-message delivery p99 shrank from **5.3% to 0.7%** when the stream grew from 32,768 to 131,072 messages. On Mac Studio, the short-stream improvement was **41.6%**. The long-stream median paired change was a **3.2% increase**, with two pairs favoring each build. Long-stream completed throughput was essentially flat on both hosts.

![Paired mixed Required delivery p99 at two stream lengths on Mac Studio and Neo](length-effect.png)

## What changes in the candidate

Angaria Required records each delivery in a receipt ledger. A receipt is a 64-byte slot that tracks processing progress. The stock runtime initializes the ledger metadata and lets the operating system supply the zeroed receipt slots on demand. The candidate also writes zeros to the first **1 MiB of receipt slots** when creating a new progress file. This covers at most 16,384 slots in binding order across the entire Source. A Source with several inputs can spend the entire prefix on its first input. The None control has zero receipt bytes to prepare. Both builds use the same format, runtime checks and reopen path. [Candidate patch](bounded-prefix.patch) · [Measured baseline](https://github.com/smangano/angaria/commit/19c627761af98218015f7a962025daf668f3302d)

## What causes the boundary delay on Neo

Linux recorded **1,024 consumer major faults per 65,536 Required deliveries** in each fixed and mixed trace. Fault addresses, the mapped inode and offsets identified the first 64-byte receipt on every successive 4 KiB page. The first measured event was sequence 513 after 512 warmups. The sampled instruction was in progress installation and the event preceded receipt return. None had zero consumer major faults. Separately, the producer faults mapped to its message log. Event counts matched independent process counters. [Reconstructed address and timestamp evidence](attribution.json)

Preparation changed the service time at these boundaries while the major-fault count stayed at **1,024 in both optimized builds**. Both had 248 events inside the prepared prefix and 776 beyond it. In an independent first-open probe, all 256 full pages in the candidate prefix were resident at READY on Neo, versus 30 in stock. File-cache residency, fault count and time spent servicing a delivery are distinct measurements. The data do not establish a physical disk-I/O count or kernel fault-handler duration.

| Neo payload | Receipt region | Stock boundary p99, preceding ACK to receive (µs) | Candidate boundary p99, preceding ACK to receive (µs) |
|---|---|---:|---:|
| Fixed 64 B | Prepared prefix | 56.68 | 11.92 |
| Mixed 64–1,024 B | Prepared prefix | 49.52 | 9.64 |
| Fixed 64 B | Beyond prefix | 48.32 | 46.40 |
| Mixed 64–1,024 B | Beyond prefix | 44.24 | 43.64 |

These are uninstrumented control trials, one per build and workload. The interval includes work and scheduling between consecutive calls. Boundary events explain a repeatable local delay, while queuing also shapes end-to-end p99. In the original debug-symbol baseline controls, only 22 of the top 656 fixed-message delivery latencies and 20 of the top 656 mixed deliveries were themselves page-first messages.

## End-to-end results

The headline worker measured 32,768 messages after 512 warmups with 64 Queue credits. Each host ran four alternating stock/candidate pairs per cell. Both arms used the precomputed benchmark worker, checked every payload and identity, and performed every Required acknowledgment. Fixed payloads were 64 B. Mixed payloads cycled through 64, 129, 511 and 1,024 B. Latency below runs from the actual offer to receipt. Throughput counts verified messages over the interval until both workers finish. Values are medians of attempts. Paired percentage changes are computed within each round.

| Host | Required saturated workload | Stock throughput (kmsg/s) | Candidate throughput (kmsg/s) | Stock delivery p99 (µs) | Candidate delivery p99 (µs) |
|---|---|---:|---:|---:|---:|
| Neo Linux ARM64 | Fixed 64 B | 493.9 | 499.0 | 173.0 | 165.3 |
| Neo Linux ARM64 | Mixed | 485.6 | 491.8 | 170.9 | 161.7 |
| Mac Studio | Fixed 64 B | 1,160.7 | 1,252.6 | 184.0 | 78.5 |
| Mac Studio | Mixed | 1,015.3 | 1,009.6 | 132.5 | 74.0 |

Across the short Required cells, actual delivery p99 fell in all 16 pairs on each host. At **191.5k scheduled mixed offers/s** on Neo, actual delivery p99 fell from **16.36 to 14.22 µs**. Scheduling from the intended offer time gave a much smaller change, **37.87 to 37.68 µs**. Mac mixed saturation completed throughput fell 0.7% at the paired median, and consumer CPU per message rose 3.2% in four of four pairs. In the measured portion beyond the prefix, Mac actual delivery p99 increased in 13 of 16 short-stream Required pairs. The fixed None saturation control had a paired throughput change of +0.2% on Neo and +3.0% on Mac. [Neo timing](timing-neo.png) · [Mac timing](timing-mac.png) · [Neo receipt windows](windows-neo.png) · [Mac receipt windows](windows-mac.png) · [All per-round metrics](aggregate.json)

The longer test changed the measured length to **131,072 mixed messages** and repeated four saturated Required pairs on each host. It put about 88% of measured traffic beyond the prefix. Neo stock and candidate completed **486.3k and 484.9k messages/s**, with delivery p99 of **178.3 and 177.2 µs**. Mac completed **1,026.9k and 1,026.8k messages/s**, with p99 of **162 and 163 µs**. After the prefix, the median paired p99 changes were **+0.7% on Neo and +8.9% on Mac**. With four pairs, small differences are descriptive. [Long-run results](long-summary.json)

## First-open cost and decision

The standalone loss worker's registry setup left the progress file absent. The first consumer created it while opening the Source. A second consumer reopened the same inode. On Neo, first launch through READY took **5.15 ms stock versus 6.41 ms candidate** across six pairs, with a median within-pair increase of **1.34 ms**. Whole-process major faults increased from 19 to 275. At READY, the candidate also had 62 of 259 fully covered tail pages resident, versus zero in stock. The explicit write cap limits the bytes Angaria touches. The OS can make additional pages resident.

On Mac, first launch through READY was **7.76 versus 7.72 ms**. Candidate peak RSS increased by **720 KiB** at the paired median and whole-process major faults rose from 10 to 74. All 63 full interior prefix pages were resident and all 64 full tail pages stayed cold on the candidate. The Mac VM page size was 16 KiB. On both hosts the probe includes process launch and endpoint admission. Linux lifetime peak RSS can include the inherited pre-exec footprint. [Startup, memory and residency observations](startup-summary.json)

The bounded prefix can benefit latency-sensitive startup traffic. A long-lived Source consumes that prefix once, with little sustained benefit in this study. A further receipt experiment should first demonstrate an improvement **after** sequence 16,384 at a fixed offered rate, with first-open cost and total CPU reported. The experimental branch retains the patch and its reproducer.

## Validation

Neo used pinned Neoverse N1 cores 2 and 3 on ext4. Mac Studio used an unpinned M3 Ultra. Background snapshots showed about 79% aggregate idle before Mac headline timing and 80% before the long control. The headline, extended, and fault-attribution cohorts used independent runs. The archive includes both candidate binaries, worker transcripts and failed probe attempts. The candidate passed 61 progress and acknowledgment tests, five bootstrap/storage tests and two reopen/replacement tests on **each host**. [Original evidence, archive and replay](ARCHIVE.md)
