# Return QueueFull directly on ephemeral queues

Returning QueueFull directly reduces the cost of a full ephemeral Queue. Under sustained one-slot pressure, verified throughput more than quadrupled on Linux x86-64 and nearly sextupled on Linux ARM64. On both Linux hosts, the one-slot delivery p99 fell by more than 70%. The one-slot result improved on all three hosted platforms.

| Hosted runner | Baseline throughput (messages/s) | Candidate throughput (messages/s) | Baseline delivery p99 (µs) | Candidate delivery p99 (µs) | Paired producer CPU change |
|---|---:|---:|---:|---:|---:|
| Linux x86-64 | 180,847 | 789,050 | 8.34 | 2.05 | −77.1% |
| Linux ARM64 | 150,876 | 881,948 | 7.51 | 2.09 | −82.9% |
| macOS ARM64 | 35,529 | 131,348 | 108.00 | 20.00 | −84.7% |

The 64-slot Linux cells had median zero QueueFull retries, and their throughput changes were +0.3% on x86-64 and +1.2% on ARM64 when unpaced. At a fixed offer rate of 100k/s, both Linux builds kept up. Hosted macOS had variable 64-slot results. At the same fixed offer rate the median paired throughput loss was **6.1%**, with two slower pairs and two ties. The same-binary control varied by 3.8% in absolute paired median, and scheduled delivery tails were tens of milliseconds, so treat that cell as unresolved.

[macOS ARM64 follow-up](local-followup/REPORT.md) repeated the paced and unpaced cases. The hosted paced throughput loss did not reproduce.

[Linux ARM64 follow-up](local-followup/LINUX-ARM64.md) confirmed the one-slot gain on the dedicated Linux ARM64 server.

![Paired throughput, delivery p99 and producer CPU](results.png)

## Change and correctness

An ephemeral writer returns the existing QueueFull error directly when every slot is occupied. The error code, text and path are identical. Avoiding an exception on expected backpressure should reduce failed-attempt CPU cost. The one-slot producer used less CPU per completed message even with more rejected attempts. This workload measures the whole retry-and-delivery loop, including producer yields, and the report does not estimate the cost of one isolated call.

The strict Linux x86-64 suite covers full-slot rejection, unchanged live borrowed bytes, retry of the same ID when a slot is released, FIFO, and replacement. Every successful timing attempt checked publication and payload identity from the producer through the consumer.

## Method and evidence

Release builds use identical 64-byte workloads from stock Milestone 10 at `2b9f378` and candidate `bd86735`. Per host, each workload has four measured rounds with stock, candidate and the stock binary repeated as a control. Each attempt has 16,384 measured messages and 2,048 warmups. The one-slot and 64-slot workloads are unpaced. A separate 64-slot workload offers 100,000 messages/s. The Linux producer and consumer use separate guest CPUs. macOS uses the host scheduler.

Completed throughput counts checked deliveries. Delivery p99 begins at the actual offer and includes retries. The tables also show p99 from the scheduled offer in the paced workload. The table above uses absolute medians for throughput and p99 and the median paired difference for CPU.

[All workloads and absolute measurements](TABLES.md) · [Provenance and archive replay](ARCHIVE.md) · [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/48203054685)
