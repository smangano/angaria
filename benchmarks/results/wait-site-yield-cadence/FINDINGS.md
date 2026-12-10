# Yield cadence findings

**The largest repeatable gains came from one-credit application retries in recorded None.** N = 4 improved Linux ARM64 throughput by 12.2% for buffered retries and 20.0% for owning retries. The macOS owning-send result repeated at +11.1%. The tested timed runtime receive and native Spin credit-wait loops showed little repeatable benefit.

| Wait site | macOS ARM64 | Linux ARM64 |
| --- | --- | --- |
| Ephemeral consumer polling, one credit | With producer N = 1, consumer N = 2 gained 13.1% throughput and used 11.6% less consumer CPU per delivery. With producer N = 4, consumer N = 2 through 4 lost 2.4–3.5% by paired medians. | With producer N = 1, throughput fell 1.3–3.1%, with every N = 2–4 pair below N = 1. With producer N = 4, consumer N = 3 gained 7.2% and used 6.7% less consumer CPU per delivery. Delivery p99 changed by 0.00 µs at the paired median. |
| Recorded application retry, one credit | Owning None at N = 4 gained 11.1% in the confirmation. Buffered None and the Required cases showed smaller, variable changes. | Buffered None at N = 4 gained 12.2% throughput and used 10.9% less producer CPU per delivery. Owning None gained 20.0% and used 16.7% less CPU. Both throughput gains held in all ten pairs. Required improved at most 1.2%. |
| Timed receive, sparse bursts | First-message p99 moved by up to −9.5 µs in the recorded None probe. The same-binary median absolute variation was 9.0 µs and consumer CPU moved by less than 0.2%. | Sparse first-message p99 and receiver CPU gave no repeatable improvement across profiles. Recorded None at N = 4 showed a +6.62 µs paired first-message p99 change, with p99 higher in nine of ten pairs. |
| Native Spin `send_wait` | With one credit paced at 50,000 deliveries/s, credit-return-to-accept p99 stayed at a 5 µs upper bound across settings. In saturated Required at 64 credits, N = 4 lost 6.4% throughput and the same-binary repeat lost 3.0%. | Paired changes in the one-credit credit-return-to-accept p99 upper bound were at most 0.54 µs and overlapped same-binary variation. Throughput and producer CPU were essentially flat. |

The Linux recorded None p99 medians at N = 1 and N = 4 were 6.52 and 6.20 µs for buffered retries, and 6.60 and 6.18 µs for owning retries. The paired changes were −0.28 and −0.44 µs, respectively. Linux buffered Required at 64 credits gained no throughput from N = 4 and had a +2.36 µs paired p99 change. The tested gains concentrate where a producer repeatedly encounters a full one-credit Queue.

## macOS owning-send confirmation

The initial recorded None cohort produced a +16.7% paired throughput change at N = 4, with +6.9% in the same-binary repeat against the same reference. In the new 15-round cohort, N = 4 beat both N = 1 runs in 14 of 15 pairs. Delivery p99 was 3 µs. [Confirmation pairs](owning-confirmation.csv)

![macOS owning-send confirmation](owning-confirmation.svg)

| Comparison | Paired throughput change | Producer CPU per delivery change |
| --- | ---: | ---: |
| N = 1 → N = 4 | +11.14% | −10.22% |
| N = 1 repeat → N = 4 | +11.15% | −11.16% |
| N = 1 → N = 1 repeat | −0.97% | +0.17% |

These comparisons support N = 4 as a candidate for the tested one-credit recorded None retry loop. For ephemeral one-credit delivery, the winning producer and consumer settings depend on the host and on each other. The timed runtime results provide no basis for a general yield-cadence change.

[Four graphs and full paired tables](REPORT.md) · [Raw evidence and replay](ARCHIVE.md) · [Comparison worker qualification](WORKER-VALIDATION.md)
