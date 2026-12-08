# Reusing the admitted producer-log header for live tail checks

The candidate increased 1,024-byte throughput in **21 of 24 matched pairs on Intel** and **all 24 on AMD**. Consumer CPU per completed message fell in all four 1,024-byte cells on both hosts. Delivery p99 improved in both modes on AMD and in None on Intel. Intel Required p99 was mixed. Keep this candidate for a repeat on an independent AMD allocation and a low-depth latency check.

## 1,024-byte results

| Host | Payload | Ack | Completed throughput | Delivery p99 | Consumer CPU per completion |
|---|---|---|---:|---:|---:|
| Intel Xeon 6975P-C | FIX | None | +6.65% | −7.90% | −6.43% |
| Intel Xeon 6975P-C | JSON | None | +3.08% | −3.24% | −2.81% |
| Intel Xeon 6975P-C | FIX | Required | +1.41% | −3.22% | −1.18% |
| Intel Xeon 6975P-C | JSON | Required | +1.62% | +2.36% | −1.60% |
| AMD EPYC 9V74 | FIX | None | +28.32% | −22.63% | −22.42% |
| AMD EPYC 9V74 | JSON | None | +30.17% | −26.25% | −23.48% |
| AMD EPYC 9V74 | FIX | Required | +21.32% | −14.23% | −17.69% |
| AMD EPYC 9V74 | JSON | Required | +20.84% | −14.05% | −17.32% |

The AMD guest's 1,024-byte FIX None median went from 663.7 to 851.7 thousand completions/s. Both its stock Angaria and its nanomsg reference ran slower than on the EPYC 9V74 guests in the preceding study. The large percentage gain above is the paired result on this guest. At 512 bytes on the same guest, throughput rose 12.92–17.24% across both formats and acknowledgment modes. At 72 bytes, FIX None was flat (−0.13%). Intel's 256-byte FIX Required p99 increased 2.99% in the matched median.

![Paired throughput and delivery p99 on Intel](tail-validation-1.svg)

![Paired throughput and delivery p99 on AMD](tail-validation-2.svg)

## Change

`open_data` validates the producer-log header and compares the on-disk header with the admitted catalog copy before constructing the live state. The baseline repeats the immutable header checks on each acquired tail. The candidate checks the newly acquired tail's range, alignment, and monotonicity on that live path. The full codec validation remains available for standalone use, backed by the same geometry predicate. Atomic acquire behavior and the committed record decoder keep their existing checks. [Candidate commit](https://github.com/smangano/angaria/commit/ee6f286520173cef3f3ceb5d32acfb8bb2616248)

The focused producer-log test exercises the already-open reader with a rolled-back tail, an unaligned tail, and an aligned tail beyond the admitted file range. It restores the valid tail and verifies the remaining indexed record. This is deliberate corruption in the test fixture. All 178 selected diagnostics-enabled format, log, public runtime, and recovery tests passed.

## Method

Each Linux x86-64 runner compared frozen stock and candidate Release builds, with diagnostics disabled for timing. The baseline is Angaria 0.10.10 with the same FIX and JSON worker as the preceding transport comparison. The paired study used 72, 256, 512, and 1,024 bytes, 64 Queue credits, 512 warmups and 8,192 measured messages per attempt. The public path records each message. Required also acknowledges each message. Each runner completed six adjacent stock/candidate pairs per format, size, and mode, alternated which build ran first, and measured nanomsg once per cell and round as a reference. Producer and consumer were pinned to separate guest cores. NAS replay covers 480 trials and 3,932,160 measured messages.

Completed throughput counts verified deliveries and, in Required, processing acknowledgments. Delivery p99 runs from actual offer to consumer delivery and includes saturation queueing. Percentages are medians of within-pair changes. Absolute values in the per-runner tables are medians by build. CPU changes compare each process's time for the same fixed number of completed messages.

[All sizes and graphs](TABLES.md) · [Hosted runs and replay](ARCHIVE.md)
