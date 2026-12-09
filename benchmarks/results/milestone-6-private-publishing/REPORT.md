# Private Publishing append and routing qualification

Step **6.2**, framework **0.6.2**, adds private prepared all-destination append through one producer-log commit. The measured implementation is `7ae3e91d3c95e918bc44c2259ed2c925f39500b9`. The unchanged direct-path controls use merged staging `c9d607f83db38f29b4808bf1688cfcdd6f869ae1` (**0.6.1**) on each host. Public Publishing endpoints remain outside this step. [Private producer profile](../../../docs/producer-log.md#private-publishing-profile)

## Checks and expected costs

The private capability is opt-in. A producer file with required feature mask `3` opens only with an exact checked private profile and frozen ordered set bindings. The existing public profile continues to expect mask `1`. The record layout and public native Session, connection, progress and portable encoding versions retain their existing contracts.

macOS ARM64 and Linux ARM64 each passed **1,155/1,155** strict Release tests with diagnostics enabled. Independent fixtures cover the producer header and two-row record bytes, mismatched profiles and snapshots, exact duplicate IDs, distinct Queue sequences, byte and record capacity, corrupted committed Queue sequences, process interruption either side of the tail store, and owning replay. Private Source tests verify second-row ring hints, catch-up from the log, independent acknowledgment, replacement and allowed-loss gaps.

The component study uses native strict Release with diagnostics disabled for timing, and diagnostics-enabled repeats for deterministic guards. macOS ARM64 uses ordinary scheduling and Linux ARM64 binds measurements to CPU 2. The matched cohorts alternate baseline/candidate order across six pairs. The separate candidate-only Publishing cohort covers **16** combinations of **1/2/4/8 destinations**, **0/1,024 prior records** and **64/1,024-byte payloads**. Each cell times five 64-operation blocks after a separate warmup. Reopen times rebuilding the selected committed prefix. Lookup resolves already accepted IDs. The statistics keep actor-local operations and writer/reader reopen distinct from delivery latency.

Expected behavior is one payload copy and one release-store regardless of destination count, with more row encoding, validation and sequence work as the set grows. Lookup depends on retained record count. Direct single-destination behavior and deterministic resource guards should stay comparable to staging. The timings cover in-process component operations. Step 6.3 supplies the public multi-process transport comparison against nanomsg.

## Direct-path controls

The macOS ARM64 matched study found three initial increases in direct append or capture. All three observed revision ranges overlap. A dedicated follow-up used 12 alternating pairs on the same executables. The table reports the median within-pair change in cost.

| macOS ARM64 direct case | Initial change | Confirmation change |
| --- | ---: | ---: |
| Prepared append, empty initial log, 256 B | +13.20% (6/6 slower) | −0.93% (6/12 slower) |
| Incremental capture, 128 prior records, 64 B | +5.91% (6/6 slower) | +0.48% (6/12 slower) |
| Prepared append, 1,024 prior records, 256 B | +14.60% (5/6 slower) | −2.28% (6/12 slower) |

The initial increases did not repeat. The confirmation's 128-history, 256-byte append cell moves **+17.80%** with eight of 12 slower pairs and overlapping ranges, following **−2.88%** in the original series. This cell remains variable. For the direct public single-input cycle, None changes **+1.37%** at zero history and **−2.63%** at 128 records. Required changes **−0.07%** and **−5.03%**, respectively.

On Linux ARM64, the median of the paired cell changes is **+0.03%** for the codec, **−1.14%** for producer append and replay costs, **+0.15%** for the public runtime, **−0.06%** for the unacknowledged Queue suite and **−0.44%** for the acknowledged suite. The direct None replacement case labeled H=128 flags two cold-open increases. Consumer open moves from **119.04 to 126.28 µs** (+6.04% median paired), and producer open moves from **94.36 to 98.64 µs** (+5.07%). Both are slower in six of six pairs with separated ranges. The fixture reopens after its initial history and measured cycles.

The Linux ARM64 confirmation retains **192 records** at that reopen cut and reproduces both increases in all 12 pairs. Consumer open is **119.20 to 126.02 µs** (+5.46%), with observed ranges **118.40–120.92** and **124.80–127.92 µs**. Producer open is **94.46 to 99.68 µs** (+5.55%), with ranges **93.80–95.72** and **97.96–103.68 µs**. At H=0 the same confirmation gives **+0.51%** and **+1.56%**. At H=4,096 it gives **−6.17%** and **−4.76%**. The isolated producer-only reopen at H=128 in the first pass also moves lower for all three payload sizes. The reproduced regression is in the existing direct cold replacement configuration. [Linux ARM64 confirmation](neo-queue-confirmation.json)

A three-way counterbalanced diagnostic reproduces the 192-record increase and restores the former direct `index_next` body only for full-prefix rebuilds in a scratch `0.6.2` build. That variant's opens move **−1.55%** for the consumer and **−1.36%** for the producer. A stricter repeat holds 43 other archive members and the benchmark object byte-identical. Consumer and producer changes in that repeat are **−0.19%** and **+0.92%**. A separate return before the empty Publishing binding copy and sort also has little effect. These experiments reproduce version sensitivity while showing that the apparent improvement from restoring the old loop depends on the build.

Coarse phase timestamps in both revision builds reproduce the 192-record change across 12 pairs. The producer-log file and mapping setup segment moves from **9.12 to 11.26 µs** for the consumer and **10.12 to 12.94 µs** for the producer. The consumer's prefix refresh moves from **38.90 to 41.96 µs** and the producer's from **39.92 to 39.84 µs**. The option and Publishing-binding setup segment changes by one **40 ns** clock tick. These are phase medians from instrumented diagnostic builds. The original timing population remains separate.

Finer brackets localize the setup increase to the existing `data._records.reserve(...)` in [open_data](../../../src/producer_log.cpp). Median index reservation moves **0.16 to 2.32 µs** on the reader and **1.12 to 4.12 µs** on the writer. Header pread and decode, file opening, mapping and binding move little. The direct fixture requests room for 4,416 records in both revisions. The consumer's prefix refresh also takes longer in the finer build. Timing the individual phases narrows the cause of the measured setup difference to index allocation, while leaving the reason for the allocation behavior to a separate control.

Two 12-pair controls keep the instrumented executable hashes fixed and set glibc's mmap threshold. At **1 MiB**, the whole-open deltas fall to **+0.34%** for the consumer and **+0.18%** for the producer. At **32 KiB**, they fall to **−0.05%** and **−0.19%**. Reader prefix differences also flatten. Both controls raise the baseline toward the candidate. They establish allocator sensitivity of the 192-record slowdown. The `reserve` statement, requested capacity and `IndexEntry` fields are identical in the two source revisions.

A narrow allocation trace on the original binaries identifies the default path at the **423,936-byte** request. Baseline replacement reuses its heap arena in five of five opens for each role. The candidate grows the arena in **five of five reader opens and four of five writer opens**. The candidate's lone mmap-backed allocation of this size occurs during initial reader setup. The timed replacement uses arena reuse or arena growth. Under a fixed 1 MiB threshold, both revisions grow the arena for these requests. Under 32 KiB, both map the allocation. The controls localize the increase to allocator behavior at the existing reservation call.

The size change that triggers this allocator behavior is the addition of `_publishingSets` to `ProducerLogOptions`. Each `RecordedQueueOptions` embeds it by value. On Linux ARM64, the single-element input arrays allocated during recorded Source creation and attachment request **512 bytes instead of 480**, even in this direct fixture where `_publishingSets` is empty. A caller-specific `malloc` preload changed only those four requests from 480 to 512 in the original baseline executable. That reproduced the candidate's exact sequence of heap reuse, mmap and heap growth across all 25 index allocations at this history in three repeated trials. Padding only reader and writer state left all 25 allocations on reuse in every repeat. The tracers observe allocation routes, and the original paired benchmark above supplies the latency measurements. The allocator settings and padding stayed in the diagnostics. [Allocation-origin evidence](ARCHIVE.md#allocation-origin)

## Private Publishing costs

Prepared append cost for 64-byte payloads and 1,024 prior records uses the median of six per-run block medians. The private fan-out path has its first measured baseline here.

| Host | 1 destination | 2 destinations | 4 destinations | 8 destinations |
| --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | 61 ns | 177 ns | 190 ns | 230 ns |
| Linux ARM64 | 365 ns | 506 ns | 583 ns | 765 ns |

Settled ID lookup stays at **33–35 ns** on macOS ARM64 and **73–84 ns** on Linux ARM64 across these destination counts. The two-destination case takes the codec's existing multi-row validation path, which initializes its uniqueness bitmap. The benchmark also includes constructing and checking each route and writing its encoded bytes. [Archived figure · Warmed and reopen costs](../HISTORICAL-FIGURES.md#milestone-6-private-publishing)

## Evidence

Each host independently reconstructed **77** main executable runs and **24** focused confirmation runs from retained stdout, commands and JUnit XML. Allocation and hot resource-work guards passed. The strict test suites ran separately. The primary archive retains preflights and the macOS ARM64 shell bootstrap failure before timing. A separate archive retains all **168** Linux ARM64 diagnostic attempts, compiler and tracing preflights, and exact source changes used to isolate the allocation behavior. [macOS ARM64 summary](mac-summary.json), [Linux ARM64 summary](neo-summary.json), [Linux ARM64 reopen diagnosis](neo-reopen-diagnosis.json), [build provenance](provenance.json), [archive verification and restoration](ARCHIVE.md)
