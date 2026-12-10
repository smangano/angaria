# Milestone 7 integration qualification

Framework **0.7.8** integrates the [Milestone 7 recorded profile](../../../docs/milestones/milestone-7-completion.md). The fresh integration candidate is `7cf81445b69ae41762f808bba37e72c200917275`. Its matched control is the **0.7.7** staging merge of Step 7.7 at `213eb11eef3c0082691ea76ffa428327ce0c7f6b`. The only source input difference between these builds is `VERSION`, which supplies the creator version for new Sessions. The expected result is equivalent performance within each workload's run-to-run variation.

## Fresh macOS ARM64 checks

Strict Release with diagnostics and `-Wall -Wextra -Werror` passed **1,236 of 1,236** tests. The composed bounded-frame and consumer replacement test passed eight repeats. The Session metadata test confirmed that creation records the new framework version. The primer walkthrough test passed for all runnable lessons, including bounded bytes, cancelable receive and waiting for Queue credit.

The timing comparison uses separate uninstrumented Release builds of both versions in six mirrored rounds on macOS ARM64 and an independent eight-round repeat. Spin runs the native waits. The cases cover a paced peer releasing one credit every 2 ms, 256-byte bursts, a continuous 64-byte stream, a 1,024-byte high-credit stream, ordinary direct send and two-route Publishing, and the empty-Source and full-Queue wait probes. Classic nanomsg is a same-host delivery reference for the ordinary controls. [Workload definitions](../milestone-7-native-qualification/REPORT.md#method)

### Timing results and host load

The table gives run medians from the eight-round repeat. The last column is the median change calculated within each matched pair.

| Workload | Measurement | 0.7.7 | 0.7.8 | Paired change |
| --- | --- | ---: | ---: | ---: |
| Sustained, None | Completed throughput (k messages/s) | 1,430.6 | 1,411.1 | −0.5% |
| Sustained, Required | Completed throughput (k messages/s) | 1,025.8 | 1,012.5 | −1.0% |
| Sustained, Required | Acknowledgment p99 (µs) | 199.0 | 193.5 | −2.8% |
| High credit, Required | Completed throughput (k messages/s) | 367.9 | 371.0 | +0.5% |
| High credit, Required | Acknowledgment p99 (µs) | 116.5 | 185.0 | +56.2% |
| Bursts, Required | First-of-burst delivery p99 (µs) | 73.5 | 157.5 | +80.7% |
| Immediate Publishing, None | Completed throughput (k logical publications/s) | 647.6 | 632.3 | −4.3% |

The initial Publishing None slowdown changed from **−17.6%** in the six-round cohort to **−4.3%** in the repeat, with a repeat pair range of **−16.5% to +30.9%**. The first-of-burst Required result rose in all six initial pairs and four of eight repeat pairs. Each attempt has 64 first-of-burst samples and this p99 selects its largest observation. Required high-credit acknowledgment p99 rose in four of six initial pairs and seven of eight repeat pairs, with a repeat range of **−4.7% to +113.3%**. Required high-credit throughput changed **+0.5%** in the repeat. The full-Queue and empty-Source Spin probes both used about 100% of a core, with stop-to-return p99 medians of about 98 and 114 µs in both versions in the repeat.

Host process sampling near the end of the repeat and immediately afterward found four competing background processes each using about one core. Neither cohort had a load snapshot before its start, and the four processes remained active after collection. The sample establishes competing work during part of the repeat. The amount of its effect on the observed tails is unknown. The measured endpoint, recorded Queue, receive, notification and producer-log objects were byte-identical across builds. The publishing entry points had the same addresses. The Session and benchmark objects record or print the new version. A quiet-host comparison remains open for the high-credit Required tail. Both timing cohorts are retained.

[Archived figure · macOS ARM64 integration throughput, delivery p99 and acknowledgment p99 by matched round](../HISTORICAL-FIGURES.md#milestone-7-integration)

Raw replay verified **30 smoke**, **180 initial** and **240 confirmation** attempts. The two formal cohorts contain **6,967,296 verified logical completions**. [Archived figure · Six-round chart](../HISTORICAL-FIGURES.md#milestone-7-integration) · [Six-round summary](mac-summary.json) · [Eight-round summary](mac-confirmation-summary.json) · [Build and run provenance](provenance.json)

## Linux ARM64 evidence carried forward

The production runtime, public headers, tests and examples match the Step 7.6 measured source `2290a413` apart from the framework version used at build time. The fresh timing lane in this report is macOS ARM64. The Linux ARM64 timing evidence comes from the existing Linux ARM64 Step 7.6 qualification, with Spin, EventFd, sparse and sustained traffic, and immediate nanomsg controls. That strict Linux ARM64 build passed **1,251 of 1,251** tests.

Integration revalidation restored and SHA-256 verified **533 selected payloads** from the Step 7.6 archive and checked both archive metadata digests. The archived verifier reconstructed the **180 macOS ARM64** and **300 Linux ARM64** formal attempts, plus **30 macOS ARM64** confirmation attempts. The retained results cover verified throughput, delivery and acknowledgment p99, idle CPU, stop latency and deadline overshoot. The Step 7.7 fixed-rate backlog sweep adds a separate Linux ARM64 view of latency before and inside receive. [Step 7.6 native qualification](../milestone-7-native-qualification/REPORT.md) · [Step 7.7 backlog report](../milestone-7-backlog-sweep/REPORT.md) · [Integration archive](ARCHIVE.md)
