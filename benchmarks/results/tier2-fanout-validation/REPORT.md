# Compact validation for small Publishing fan-outs

The two-destination result warrants a focused repeat. Across Linux x86-64 and ARM64, the candidate completed more publications per second in **15 of 16** matched pairs. Median paired throughput rose **2.9% to 5.9%** across the two acknowledgment modes and hosts. The median successful producer send (p50) was **3.8% to 9.0% shorter** in those same cells. The end-to-end delivery tail was mixed.

| Hosted Linux runner | Acknowledgment | Paired throughput change | Successful producer send p50 change | Delivery p99 change |
|---|---|---:|---:|---:|
| x86-64 | None | +5.9% | −9.0% | +16.4% |
| x86-64 | Required | +4.8% | −7.5% | −6.4% |
| ARM64 | None | +2.9% | −3.8% | +11.2% |
| ARM64 | Required | +3.5% | −4.8% | +9.9% |

The ARM64 None p99 increase exceeded the **5.2%** median absolute stock-vs-stock change, while the x86-64 None p99 increase was within its **17.3%** same-binary variability. At four destinations, both successful-send p50s improved on x86-64, with little repeatable completed throughput improvement. The eight-destination fallback had mixed end-to-end readings and similarly small paired Linux changes in the successful send p50.

Hosted macOS showed substantial variability, including with stock against itself. The four-destination Required cell measured **65.9k → 22.1k verified publications/s** and **0.31 → 6.52 ms delivery p99** by absolute medians. The two-destination Required cell moved strongly in the other direction. Keep the candidate on its branch pending a focused two-destination tail check and a repeat of the macOS result.

![Paired throughput, delivery p99 and producer send p50](results.png)

## Change and correctness

For two to four destinations the encoder and decoder check uniqueness using a small array of already seen Queue IDs. The shared loop still validates every destination and checks the acceptance policy. Beyond four destinations, the 65,536-bit ID set keeps duplicate checking linear. The single-destination path still skips uniqueness storage. Avoiding bitset initialization should shorten the validation work on each small record, which is consistent with the Linux two-destination producer measurements.

The new codec test exercises four and five destinations, with distinct high-valued Queue IDs and a duplicate in the final row. It checks both rejection during record planning and detection when decoding a deliberately modified record. The strict Linux x86-64 suite passed all **1,367 tests**.

## Method and evidence

Stock Milestone 10 at `2b9f378` and candidate `1f6da69` use the same Release benchmark worker. Each hosted runner exercises a public Publishing set with 1, 2, 4 or 8 destinations in None and Required modes. Each workload uses eight logical credits per destination, 64-byte payloads, 2,048 preloaded and 2,048 warmup publications, and 16,384 measured publications. Each host runs four measured rounds of stock, candidate and a repeat of the same stock binary as a control. Consumer processes run as scheduled by the guest. The four- and eight-destination cases can oversubscribe the hosted CPUs, which limits interpretation of their end-to-end results.

Verified throughput counts logical publications verified at every destination. The throughput clock ends at last verification. Required acknowledgment completion is checked separately. Delivery p99 measures actual offer to receipt at the last destination. Successful producer send p50 covers only the accepted API call. The graph omits normalized points when a stock baseline round's p50 is zero at the runner's clock resolution.

[All workloads and absolute measurements](TABLES.md) · [Provenance and archive replay](ARCHIVE.md) · [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/48203054622)
