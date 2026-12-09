# Local Apple M4 closeout analysis

Candidate `ba8d97d` (0.4.42) vs BASE `ee200f0` (0.4.39), native ARM64 binaries. All 108 paired attempts and both 207-attempt current full matrices complete; no failures, discards or pending messages. Each full matrix accepted and delivered 5,308,416 messages including warmup across all profiles. These are finite streams, not unlimited-capacity qualification.

## Paired historical status-lookup workload

Headline change below is median of six same-round HEAD/BASE throughput ratios. Rates and p99 are separate revision medians; those are different statistics. Ranges show all six attempts.

| Bytes | Profile | Paired throughput change | BASE→HEAD k/s | BASE range; HEAD range k/s | HEAD wins | BASE→HEAD p99 µs |
|---|---|---:|---:|---|---:|---:|
| 64 | U | -1.85% | 958.1→1009.5 | 185.7–1181.3; 658.9–1175.1 | 2/6 | 6.0→5.5 |
| 64 | ACK | -3.03% | 905.1→883.5 | 847.6–992.1; 841.9–1088.8 | 2/6 | 9.0→10.0 |
| 64 | NN | +7.35% | 846.8→1025.1 | 726.1–1181.0; 703.7–1360.7 | 4/6 | 14.5→16.5 |
| 256 | U | -2.68% | 629.5→619.7 | 606.7–751.8; 515.7–699.0 | 2/6 | 6.0→13.5 |
| 256 | ACK | +4.56% | 587.0→610.1 | 374.6–613.0; 595.3–630.8 | 5/6 | 14.0→13.5 |
| 256 | NN | -1.81% | 626.7→623.2 | 574.6–657.6; 567.4–669.4 | 3/6 | 22.5→24.5 |
| 1024 | U | -0.42% | 308.9→305.2 | 289.9–322.3; 290.8–325.3 | 3/6 | 31.5→32.5 |
| 1024 | ACK | -3.74% | 299.5→296.1 | 291.0–311.1; 272.9–308.5 | 2/6 | 33.5→33.5 |
| 1024 | NN | +1.77% | 379.2→388.2 | 365.4–428.7; 370.9–439.1 | 4/6 | 497.0→470.0 |

- Throughput is mixed, roughly −4% to +5% for Angaria with overlapping ranges; it supports reasonable macOS ARM64 throughput rather than a macOS ARM64 improvement claim. NN64 control moves +7.35% paired, so host/workload variation is material.
- U64 BASE has a retained 185.7k/s run. Its paired throughput median is **−1.85%**, while ratio of revision medians is **+5.36%**; do not replace the paired result with the more favorable statistic. NN64 likewise has +7.35% paired versus +21.06% ratio-of-medians.
- **Material tail caveat:** U256 delivery p99 rises in five of six pairs: BASE `[6,15,6,5,6,4]` µs versus HEAD `[7,7,20,6,73,26]` µs. Median paired p99 ratio is 2.267 (+126.7%), with separate revision medians 6→13.5 µs. p50 stays 1 µs in all pairs; paired CPU ratio is +0.86%. Retain this unfavorable result.
- The separate current full status matrix has U256 p99 6 µs (5–6), so the paired tail increase does not recur uniformly across the current populations. This is evidence of variability, not a controlled proof that code could not regress. Describe this as a macOS ARM64 tail tradeoff/uncertainty requiring review; do not claim every macOS ARM64 latency case is unchanged.

## Current candidate full matrices

Historical status lookup and ordinary send are separate workload populations, collected sequentially, not paired A/B code changes. The ordinary path removes unconditional status work; differences cannot be relabeled a runtime optimization. Both modes still record accepted messages, while NN has neither replay recording nor application ACK.

| Workload | Bytes | U / ACK / NN median k/s | U / ACK / NN p99 µs |
|---|---:|---:|---:|
| status | 64 | 928.9 / 863.7 / 741.5 | 5.0 / 10.0 / 13.0 |
| status | 256 | 651.7 / 604.5 / 599.0 | 6.0 / 15.0 / 13.0 |
| status | 1024 | 302.8 / 307.6 / 378.4 | 31.0 / 33.0 / 494.0 |
| ordinary | 64 | 1197.4 / 824.4 / 724.9 | 5.0 / 10.0 / 16.0 |
| ordinary | 256 | 735.5 / 603.0 / 610.6 | 24.5 / 17.5 / 16.0 |
| ordinary | 1024 | 320.8 / 294.1 / 382.2 | 32.0 / 38.0 / 496.5 |

- Ordinary U64: 1.197M/s, p99 5 µs, inclusive producer+consumer CPU 1.363 µs/publication; ordinary ACK64: 824k/s, p99 10 µs, CPU 2.108 µs/publication. Corresponding NN 725k/s, p99 16 µs, CPU 2.759 µs/publication. These are revision medians on this M4, not universal capacity numbers.
- At 1 KiB ordinary NN throughput remains higher (382k/s vs U321k/s and ACK294k/s), while its p99 is much higher (496.5 µs vs32/38 µs). Buffering/credit policies differ; neither the latency nor throughput advantage applies uniformly.
- Raising ordinary ACK credit K1→64 increases median rate 882→1,012k/s but delivery p99 4→57.5 µs. This is a throughput/queueing tradeoff.

## Long streams, pauses, scheduled latency and CPU

- Longer ordinary 64B: median U/ACK/NN rates **1,376/1,003/1,340k/s**; p99 **7/12/43 µs**, but p99.9 **116/139/79 µs**. Therefore good Angaria p99 does not imply better far tails. Ordinary ACK one run delivers only686k/s with p99.9 388 µs and max5.578 ms, versus its other rates1,003–1,026k/s and p99.9 129–139 µs. All retained.
- Longer historical status matrix gives1,048/991/1,235k/s and p99.9 115/136/24 µs. The shift in NN tails between matrices also illustrates why ordinary-vs-status timing is not a controlled isolated code effect.
- Planned20 ms consumer pauses remain visible in maxima even when Angaria p99 is low. Ordinary U maxima21.5–25.0 ms and ACK20.0–25.0 ms coexist with median p99 5.5/9 µs; NN median p99 is25.117 ms. The metrics show different buffering pressure, not elimination of a pause.
- With50 µs simulated consumer work, ordinary U/ACK median throughput isabout19.96/19.95k/s, inclusive CPU99.27/99.36 µs/publication; NN17.945k/s and51.23 µs/publication. Angaria uses nearly two CPU cores while NN uses about one; spin/credit bounds trade CPU against much smaller delivery queueing (p99~459/458 µs vsNN91.574 ms).
- Ordinary U slow-consumer attempt170 is unfavorable:14.726k/s, p99 2.982 ms, max33.087 ms, effective CPU1.178 cores vs~1.98 others. It has864 minor faults vs448 in other runs, but same256 major faults. This suggests interruption/resource variation as a hypothesis, not a proven root cause.
- Ordinary paced50k ACK attempt64 has delivery p99 169 µs/max10.225 ms and scheduled p99 9.043 ms; ordinary paced100k U attempt76 has max10.003 ms and scheduled p99 9.228 ms. Their final rates stillmatchtheoffered50k/100k, so rate alone hides temporary scheduling debt and catch-up. Keep these outliers explicit.
- Paced case revision medians: ordinary U/ACK scheduled p99 at50k33/28 µs and at100k70.5/74.5 µs; NN14/12 µs. Angaria delivery p99 medians4–5 µs can look better than NN12–14 µs while schedule-relative latency is worse.
- Zero measured paced p50 values are clock-granularity results; they do not establish zero physical latency.

## Ordinary status-counter conservation

- `public-send-recorded`: 69 attempts, all eight producer/consumer total/measured lookup/uncertainty sums equal0. The strict validator already cross-checks these counters against per-row raw resolution timestamps; no unrecorded lookup cost is assumed.
- `public-send-acknowledged`: 69 attempts, all eight producer/consumer total/measured lookup/uncertainty sums equal0. The strict validator already cross-checks these counters against per-row raw resolution timestamps; no unrecorded lookup cost is assumed.

## Assessment

For the agreed Linux-dominant policy, this M4 evidence shows maintained useful throughput and correct completion, with modest mixed paired throughput changes rather than a broad macOS ARM64 collapse. It also retains a specific U256 paired tail regression and several millisecond/far-tail outliers, so acceptable macOS ARM64 performance is an explicit qualified tradeoff, not an assertion of no regressions. Nothing here justifies claiming the harness workload change sped up the underlying transport. Linux evidence must decide the primary performance conclusion separately.

## U256 tail co-variation investigation

Full18-row table: `/private/tmp/angaria-mac-256-tail-facts.md`. Comparing all12 pairedU256 rows and6 laterfullHEADstatus rows:

- Every row has producer96minor/448major faults and consumer544minor/0major faults. Differing fault **counts** cannot explain the paired tail differences; differing fault duration or VM/kernel effects remain possible.
- Deliveryp50 and producerpathp50 are1µs throughout. The paired tail increase isnotanordinarymedian shift.
- R5HEAD deliveryp99=73µs and producerpathp99=70µs, vsR5BASE6µs/3µs. HEAD completedrate516k/s vs667k/s, inclusiveCPU2.800 vs2.621µs/msg, CPU/coreequivalents1.444 vs1.747, consumerempty polls5.293 vs2.214/message andproducerbackpressure0.018 vs0.004/message. This isco-variation consistentwithproducer-side delay, notproofofitscause.
- R6HEADdeliveryp99=26µs andproducerpathp99=24µs, vsR6BASE4µs/2µs. ButHEADbackpressureisonly0.001/msg vsBASE0.000 andconsumerempty polls2.548 vs2.723; so morebackpressure/empty polling doesnotuniformlyexplain all5losingtailpairs.
- R3HEADdeliveryp99=20µs vsBASE6µs; producerpathp99only5µs vs3µs, so queued delivery/interleaving cancontributeindependentlyoftheproducerpathquantile. Per-run quantiles do not identify the same individualmessage.
- Later fullHEADsamecase runs start~250–300seconds afterthepaired256block. Theyhave deliveryp995–6µs,producerp992–3µs,CPU2.594–2.716µs/msg andempty polls2.239–2.607/msg. Samecandidate,workloaddimensionsandfaultcounts; differenttemporalpopulation. This limitsanyclaimofapersistentcodeeffectwithoutdiscardingtheinitialregression.
- A freshfrozenpairedconfirmationwouldtestrepeatability. Preservebothcohortsanddonotpoolorselectthefavorableone.

## Supplemental unchanged-source macOS ARM64 confirmation

A further108 paired attempts completed, independently reconstructed and rendered under the same frozen candidate `ba8d97d` and BASE `ee200f0`. No implementation/harness rebuild or source change occurred. This confirmation is separate evidence: original522 local attempts remain retained, and neither population is pooled or substituted.

| Bytes | Profile | Paired throughput change | BASE→HEAD k/s medians | BASE range; HEAD range k/s | HEAD throughput wins | BASE→HEAD p99 µs medians | p99 BASE range; HEAD range µs |
|---|---|---:|---:|---|---:|---:|---|
| 64 | U | +2.39% | 903.4→903.1 | 867.0–927.2; 627.1–1019.8 | 3/6 | 4.5→5.0 | 3.0–6.0; 3.0–6.0 |
| 64 | ACK | +1.32% | 815.8→797.8 | 656.1–831.3; 688.9–862.0 | 3/6 | 10.0→10.0 | 10.0–12.0; 9.0–14.0 |
| 64 | NN | +1.34% | 753.6→721.7 | 693.3–867.4; 699.5–953.8 | 4/6 | 12.0→11.0 | 5.0–15.0; 4.0–18.0 |
| 256 | U | -1.97% | 614.8→614.1 | 578.3–637.9; 598.1–622.2 | 2/6 | 5.5→5.0 | 4.0–25.0; 4.0–20.0 |
| 256 | ACK | -2.33% | 574.8→563.1 | 548.6–593.8; 549.1–579.5 | 2/6 | 14.0→18.5 | 14.0–26.0; 13.0–25.0 |
| 256 | NN | +10.24% | 574.6→629.2 | 548.9–591.7; 544.9–735.7 | 3/6 | 18.5→16.5 | 11.0–22.0; 11.0–21.0 |
| 1024 | U | +0.81% | 294.0→307.2 | 280.1–313.3; 272.3–316.9 | 4/6 | 30.0→32.0 | 29.0–32.0; 29.0–45.0 |
| 1024 | ACK | +1.45% | 291.1→294.3 | 255.5–304.0; 287.8–296.9 | 3/6 | 33.0→29.5 | 30.0–73.0; 29.0–38.0 |
| 1024 | NN | +0.65% | 370.1→361.8 | 352.5–489.9; 355.0–456.7 | 4/6 | 540.5→542.0 | 310.0–592.0; 444.0–594.0 |

- **The initial U256 p99 increase does not repeat:** originalBASE`[6,15,6,5,6,4]`→HEAD`[7,7,20,6,73,26]`µs gave+126.7% median pairedp99ratio and5/6HEADhigher. ConfirmationBASE`[25,4,6,24,5,5]`→HEAD`[4,4,5,20,7,5]`µs gives**−8.33% median pairedp99ratio**, separate revisionmedians**5.5→5µs**, and3HEADlower/1higher/2equal. BASErange4–25µs;HEAD4–20µs. This isnot a code fix; source isunchanged.
- ConfirmationU256 throughputpairedchangeis−1.97% with2/6HEADwins, butrevisionmedians614.8→614.1k/s giveonly−0.12%. Keep the paired statistic primary.
- U256 paired inclusiveCPU changeis+1.08% (original+0.86%); confirmationrevisionCPUmediansBASE2.774→HEAD2.783µs/publication. OriginalCPUmedians2.688→2.751µs/publication are a different cohort. All18 original andall12 confirmationU256rows retain producer96minor/448major andconsumer544minor/0major faults.
- Initial pairedHEADR5 hadproducerp9970µs alongside deliveryp9973µs; confirmationproducerp99 is2–3µs inall6HEADruns. Inconfirmation theBASE tails25/24µs accompanyproducerp9924/23µs, showing thatlargerproducer tails alsooccurinBASE. These facts support a temporal-variation hypothesis without proving itscause.
- Confirmation consumeremptypolls permessageBASE2.219–2.687(median2.504) andHEAD2.140–2.671(median2.416); producerbackpressureBASE0–0.00061 andHEAD0–0.02191. TheHEADR4 20µs deliveryp99 hasproducerp993µs andhigherbackpressure0.02191/msg, so deliveryqueueing and producerpath tails aredistinct. Do not assign onecause from quantiles.
- Other confirmationpairedthroughput changesremainmodest: U/ACK64B+2.39/+1.32%,256B−1.97/−2.33%,1KiB+0.81/+1.45%. NN256 shifts+10.24%, again demonstrating controls needretention ratherthan assumedstationarity.
- Somepairedpercentiles differfromratiosofrevisionmedians: ACK256confirmationp99revisionmedians14→18.5µs whilemedianpairedp99ratiois−3.57%. Do not inferanisolatedcodeeffectfrom either summary withouttherunpairs.

**Qualified conclusion:** the flagged initialU256tailregression was not reproduced underunchangedcode, and the overallMacpairedthroughput changesremainwithinmodestmixedranges. That supports keepingMac under theLinux-primaryacceptancepolicy, with alloriginal/repeatcohorts and knownlong-stream/slow/paused/pacedfar-tailoutliers documented. ItdoesnotproveeveryMaclatencydistributionunchanged,noridentifyarootcause,norjustifydiscardingtheunfavorableinitialmeasurement.
