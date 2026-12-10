# Step 10.2 targeted replay and resource query costs

For a late 16-message replay, targeted capture and range selection reduced median paired wall time by **81.47% on macOS ARM64** and **80.14% on Linux ARM64**. The expected improvement comes from capturing only the selected Queue’s producer and seeking to the requested range for a direct single-Queue stream. Both paths return the same publication identities, Queue sequences, and payload bytes.

## Timed operations

| Host | Operation | p50 (ms) | p95 (ms) |
| --- | --- | ---: | ---: |
| macOS ARM64 | Full archive and filtered replay | 1.735 | 1.772 |
| macOS ARM64 | Targeted capture and bounded replay | 0.321 | 0.356 |
| macOS ARM64 | Recorded producer status | 0.320 | 0.336 |
| macOS ARM64 | Recorded Queue pressure | 0.348 | 0.375 |
| Linux ARM64 | Full archive and filtered replay | 5.546 | 5.569 |
| Linux ARM64 | Targeted capture and bounded replay | 1.102 | 1.149 |
| Linux ARM64 | Recorded producer status | 1.100 | 1.149 |
| Linux ARM64 | Recorded Queue pressure | 1.144 | 1.170 |

The fixture has two live producer owners and 4,096 fixed-width recorded messages in each producer log. Both Queues are full. The control captures both producers and walks the selected Queue's history to obtain sequences 4,081 through 4,096. The targeted path captures the selected producer and requests those sequences directly. Timing includes native capture, cursor setup, reads, and checks of the returned identities and bytes. Fixture creation and CSV output are outside the timed operations. Both resource queries read the selected producer and verify its full occupancy or pressure. Recorded resource sample times include prefix validation and can grow with retained history.

Each build captured 60 groups after one warmup group. Replay order alternates within each group. macOS ARM64 used an Apple M3 Ultra and Apple Clang 21.0.0. Linux ARM64 used Linux ARM64 Neoverse-N1 and GCC 11.4. Both builds used strict Release with `-O3 -DNDEBUG`, warnings as errors, and diagnostics disabled. The macOS ARM64 CPU snapshot before timing was about 83–86% idle. The retained surrounding snapshots include a brief busier sample. Compare the paired costs within each host. [Measured source](https://github.com/smangano/angaria/commit/2cc7ce8e9190002ab8b9ef268373accfce4cfe3a)

## Correctness

macOS ARM64’s strict suite passed 1,345 tests with one opt-in disk-capacity test skipped. macOS ARM64 and Linux ARM64 each passed all 33 focused tests. Coverage includes exact ranges and source publication identities, a retry accepted after producer replacement, direct replay after reclamation, exclusion of unrelated producer reservations, and preservation of native producer and consumer state during observations. The ephemeral test follows the available credits across a held slot, slot release and generation retirement. [Operator contract](../../../docs/operator-inspection.md) · [Archive and replay](ARCHIVE.md)
