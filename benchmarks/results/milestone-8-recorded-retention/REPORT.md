# Step 8.5 recorded retention qualification

Framework **0.8.5** adds explicit reclamation for a disk-limited producer with one reliable direct Queue and acknowledgment disabled. A caller selects the returned Queue sequence through which history may expire. The producer preserves the payload extent that contains the first ineligible record or the newest record if all are eligible. It removes whole older payload and index extents once all Source and replay readers have closed. Use fresh development Sessions with native format **5.8** and producer format **3.3**. [Retention contract](../../../docs/producer-log.md#recorded-retention-and-reclamation) · [Runnable lesson](../../../docs/primer.md#30-reclaim-consumed-recorded-history)

## Measurement

The focused test uses the public API in a single process to measure a caller's reclamation and restart costs. Both lanes send and receive the same 6,144 frames of 1,024 bytes using a one-slot Queue and 32 KiB extents. They close and reopen the Source after each 512-frame cycle. The baseline retains all history. The reclaim lane explicitly expires the consumed prefix before reopening. The test verifies IDs, payloads, absolute Queue sequence, and expected replay in both lanes, and it reverses lane order in the middle round. Each host runs three matched pairs.

Completed wall throughput includes the Source closes, reclaim calls, opens, and retained replay between cycles. Fresh-transport throughput measures only the batches of new deliveries and includes application validation. Round-trip p99 times publication ID issuance through return from receive. Expected behavior is bounded disk use and shorter reopen and replay work as history accumulates. The reclaim call adds a synchronous maintenance pause. This workload measures the explicit maintenance cycle and short direct round-trip. Earlier studies separately measure concurrent IPC.

macOS ARM64 ran unpinned. The pre-timing samples showed 83.0–84.0% aggregate idle CPU, with Codex helpers active and no thermal warning. Linux ARM64 pinned the single test process to CPU 2 and reported 99.7–100% aggregate idle CPU before timing.

## Results

| Host | Lane | Completed wall throughput (k messages/s) | Fresh-transport throughput (k messages/s) | Send/receive round-trip p99 (µs) |
| --- | --- | ---: | ---: | ---: |
| Linux ARM64 | Keep all history | 32.0 | 132.6 | 96.5 |
| Linux ARM64 | Reclaim consumed history | 120.1 | 143.3 | 86.8 |
| macOS ARM64 | Keep all history | 35.4 | 81.5 | 226.0 |
| macOS ARM64 | Reclaim consumed history | 70.9 | 83.6 | 233.7 |

Each value is the median of three attempts. Linux ARM64's paired round-trip p99 decreased by 10.1–14.1%. macOS ARM64's paired p99 changes ranged from −6.6% to +9.7%. Shorter reopen and catch-up work accounts for much of the wall-throughput gain under this deliberately frequent Source reopen schedule. [Linux ARM64 samples summary](neo-summary.json) · [macOS ARM64 samples summary](mac-summary.json)

Both hosts reached 8.66 MiB of reserved producer files in the keep-all lane. Reclamation capped the measured high-water mark at 0.82 MiB and left 68 KiB at the final checkpoint. The final filesystem block allocation matched those file totals on both hosts. Storage totals cover the producer control, payload and lookup files.

| Host | Lane | Reclaim call (ms) | Source reopen (ms) | Retained replay (ms) |
| --- | --- | ---: | ---: | ---: |
| Linux ARM64 | Keep all history | — | 6.982 | 15.078 |
| Linux ARM64 | Reclaim consumed history | 0.562 | 0.149 | 0.034 |
| macOS ARM64 | Keep all history | — | 6.166 | 8.536 |
| macOS ARM64 | Reclaim consumed history | 1.119 | 0.359 | 0.012 |

The pause table gives the median of each attempt's maximum per-cycle time. A reclaim call is synchronous. The keep-all lane verifies every accepted record after each reopen. The reclaim lane verifies the retained suffix with the original Queue sequences and checks that expired IDs report `HistoryUnavailable`.

[Archived figure · Recorded producer storage and maintenance pauses on macOS ARM64 and Linux ARM64](../HISTORICAL-FIGURES.md#milestone-8-recorded-retention)

## Native validation and evidence

macOS ARM64 passed 1,267 ordinary strict tests and Linux ARM64 passed 1,282. Both passed the separately run isolated-volume disk-full and retry regression. New tests terminate an independent reader while it holds a guard and interrupt reclamation before floor publication, after floor publication, and after unlink before cleanup checkpoint publication. Replacement preserves the committed tail, restores the published retained range, and finishes interrupted cleanup. The primer covers the public Source and archive guards and the new Source replay floor.

Both hosts used source `d28399f572fa1525cbb6d3a2910048ecde65b0a7`. The archive also preserves the first macOS ARM64 launcher error, which stopped before timing because the empty affinity array was incompatible with Bash 3. The launcher was corrected before collecting the six macOS ARM64 attempts. [Build and source provenance](provenance.json) · [Archive and replay](ARCHIVE.md)
