# FIX and JSON IPC by payload size

**Intel Xeon 6975P-C.** Angaria None completed 1.34–1.67× nanomsg throughput across FIX and JSON. Required completed 0.90–0.99× and also acknowledged processing. nanomsg had lower delivery p99 at 72 bytes. Angaria None had lower delivery p99 from 256 bytes up, and Angaria Required had lower delivery p99 at 512 and 1,024 bytes.

**AMD EPYC.** Angaria led on throughput at every size in both modes. nanomsg had lower delivery p99 at every size on the two EPYC 9V74 guests. On the EPYC 7763, Angaria None also had lower delivery p99 at 1,024 bytes, while Required was higher for FIX and nearly even for JSON. FIX and JSON throughput medians were within 4.1% of each other for every tested runner, size, and mode.

Each trial sends pre-encoded payloads from one process to another and verifies delivery. Angaria uses FIX TagValue for FIX and bounded `OpaqueBytes` for JSON. Both transports carry identical bytes for each format and size. The 72-byte small message accommodates the complete FIX envelope. The workers prepare application bytes before timing and compare the original bytes on receive.

Angaria None records messages with processing acknowledgment disabled. Angaria Required records messages and confirms processing before the receive loop advances. nanomsg uses IPC without recording or processing acknowledgment. The unpaced producer drives each transport to saturation. Tail latency includes queueing at saturation. Angaria uses 64 Queue credits. The nanomsg PUSH/PULL sockets use 128 KiB send and receive buffers, so the amount queued varies with the transport and payload size.

Completed throughput counts verified deliveries. Delivery p99 starts with the logical send and ends at the successful receive return. Ack p99 extends to processing acknowledgment in the Required mode. Each absolute value is a median across attempts. Each × nanomsg column is a median of the corresponding within-round ratios. A throughput ratio above 1 favors Angaria. A delivery p99 ratio below 1 favors Angaria.

The four Linux x86-64 runners completed 576 verified attempts with 512 warm-up and 8,192 measured messages per attempt. The two processes used pinned logical CPUs and each runner executed the three transports in all six orders. The runtime is Angaria 0.10.10 from merged Milestone 10 revision `2b9f378`. The nanomsg dependency is 1.3.0. [Archive and hosted runs](ARCHIVE.md)

## Ratios by payload size

Each cell spans the paired medians for FIX and JSON on the runners of that CPU vendor. A higher throughput ratio and a lower delivery p99 ratio favor Angaria. The per-runner tables give absolute units and Required acknowledgment p99.

| CPU | Payload (bytes) | None throughput | Required throughput | None delivery p99 | Required delivery p99 |
|---|---:|---:|---:|---:|---:|
| Intel | 72 | 1.67× | 0.97–0.99× | 1.11–1.40× | 1.95–2.84× |
| Intel | 256 | 1.45–1.47× | 0.90× | 0.80–0.81× | 1.34–1.35× |
| Intel | 512 | 1.34–1.35× | 0.91–0.92× | 0.31–0.33× | 0.49–0.50× |
| Intel | 1,024 | 1.34× | 0.99× | 0.52–0.53× | 0.73–0.74× |
| AMD | 72 | 2.57–3.01× | 1.48–1.73× | 1.35–1.57× | 2.71–2.93× |
| AMD | 256 | 2.32–2.66× | 1.44–1.62× | 1.72–2.10× | 3.14–3.66× |
| AMD | 512 | 1.98–2.19× | 1.29–1.43× | 2.16–2.39× | 3.56–3.93× |
| AMD | 1,024 | 1.66–1.87× | 1.17–1.36× | 0.65–2.54× | 0.98–3.76× |

At 1,024 bytes, Angaria None completed 1.85–1.87× nanomsg throughput on the two EPYC 9V74 guests in this rerun. The earlier 0.9.9 benchmark reported 2.35–2.39× on a separate guest of the same CPU model. [Earlier FIX and JSON comparison](https://github.com/smangano/angaria/blob/2afd9c784a1fe46e47d54003b70748f6cb61d057/benchmarks/results/fix-json-linux-ipc/REPORT.md)

## Direction across independent runs

Each count covers the eight format and size combinations. A direction counts only when each runner’s within-round median ratio is on the same side of 1. Runs remain independent.

| Transport | Higher throughput on every runner | Lower throughput on every runner | Lower delivery p99 on every runner | Higher delivery p99 on every runner |
| --- | ---: | ---: | ---: | ---: |
| Angaria None | 8/8 | 0/8 | 0/8 | 2/8 |
| Angaria Required | 0/8 | 0/8 | 0/8 | 4/8 |

## linux-x86-64-3

Intel(R) Xeon(R) 6975P-C (GenuineIntel, x86_64). Linux-7.0.0-1018-aws-x86_64-with-glibc2.39. Producer CPU 2 and consumer CPU 3.

Angaria `0.10.10` at `60f58e839715a7bbbae3281494c2776b065c5079`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-1.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 998.16 | — | 33.92 | — | — |
| 72 | Angaria None | 1,682.22 | 1.67× | 47.41 | 1.40× | — |
| 72 | Angaria Required | 983.77 | 0.97× | 90.56 | 2.84× | 90.86 |
| 256 | nanomsg | 979.55 | — | 71.82 | — | — |
| 256 | Angaria None | 1,418.69 | 1.45× | 57.98 | 0.80× | — |
| 256 | Angaria Required | 891.58 | 0.90× | 96.53 | 1.34× | 96.95 |
| 512 | nanomsg | 867.77 | — | 219.05 | — | — |
| 512 | Angaria None | 1,169.24 | 1.34× | 70.79 | 0.33× | — |
| 512 | Angaria Required | 784.55 | 0.91× | 109.38 | 0.50× | 109.89 |
| 1,024 | nanomsg | 618.73 | — | 177.99 | — | — |
| 1,024 | Angaria None | 832.02 | 1.34× | 93.66 | 0.53× | — |
| 1,024 | Angaria Required | 619.38 | 0.99× | 131.08 | 0.73× | 131.78 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 1,002.15 | — | 46.92 | — | — |
| 72 | Angaria None | 1,670.74 | 1.67× | 49.26 | 1.11× | — |
| 72 | Angaria Required | 989.88 | 0.99× | 92.07 | 1.95× | 92.35 |
| 256 | nanomsg | 978.11 | — | 71.87 | — | — |
| 256 | Angaria None | 1,434.43 | 1.47× | 57.96 | 0.81× | — |
| 256 | Angaria Required | 881.19 | 0.90× | 97.60 | 1.35× | 97.95 |
| 512 | nanomsg | 853.90 | — | 225.56 | — | — |
| 512 | Angaria None | 1,152.85 | 1.35× | 71.45 | 0.31× | — |
| 512 | Angaria Required | 787.16 | 0.92× | 109.47 | 0.49× | 109.93 |
| 1,024 | nanomsg | 622.61 | — | 176.67 | — | — |
| 1,024 | Angaria None | 832.25 | 1.34× | 92.26 | 0.52× | — |
| 1,024 | Angaria Required | 611.49 | 0.99× | 130.78 | 0.74× | 131.59 |

## linux-x86-64-1

AMD EPYC 9V74 80-Core Processor (AuthenticAMD, x86_64). Linux-7.0.0-1020-azure-x86_64-with-glibc2.39. Producer CPU 1 and consumer CPU 3.

Angaria `0.10.10` at `d5c13c73c30f2dd50a8dfff7207370d665565444`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-2.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 543.01 | — | 34.51 | — | — |
| 72 | Angaria None | 1,603.04 | 2.95× | 48.12 | 1.39× | — |
| 72 | Angaria Required | 929.23 | 1.71× | 100.47 | 2.93× | 100.80 |
| 256 | nanomsg | 523.26 | — | 31.54 | — | — |
| 256 | Angaria None | 1,388.02 | 2.65× | 54.36 | 1.72× | — |
| 256 | Angaria Required | 847.23 | 1.62× | 99.20 | 3.14× | 99.57 |
| 512 | nanomsg | 520.99 | — | 29.87 | — | — |
| 512 | Angaria None | 1,139.25 | 2.18× | 69.09 | 2.29× | — |
| 512 | Angaria Required | 746.95 | 1.43× | 110.00 | 3.68× | 110.52 |
| 1,024 | nanomsg | 458.91 | — | 35.26 | — | — |
| 1,024 | Angaria None | 849.16 | 1.85× | 92.93 | 2.54× | — |
| 1,024 | Angaria Required | 615.90 | 1.34× | 127.02 | 3.61× | 127.83 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 544.83 | — | 34.41 | — | — |
| 72 | Angaria None | 1,615.03 | 2.97× | 47.12 | 1.35× | — |
| 72 | Angaria Required | 903.54 | 1.66× | 94.25 | 2.73× | 94.56 |
| 256 | nanomsg | 525.18 | — | 31.46 | — | — |
| 256 | Angaria None | 1,380.92 | 2.63× | 55.15 | 1.73× | — |
| 256 | Angaria Required | 842.86 | 1.60× | 102.28 | 3.26× | 102.71 |
| 512 | nanomsg | 522.69 | — | 29.84 | — | — |
| 512 | Angaria None | 1,144.86 | 2.19× | 65.39 | 2.16× | — |
| 512 | Angaria Required | 746.32 | 1.43× | 110.13 | 3.66× | 110.65 |
| 1,024 | nanomsg | 458.83 | — | 41.78 | — | — |
| 1,024 | Angaria None | 852.58 | 1.86× | 88.68 | 2.13× | — |
| 1,024 | Angaria Required | 615.66 | 1.34× | 132.06 | 3.63× | 132.86 |

## linux-x86-64-2

AMD EPYC 9V74 80-Core Processor (AuthenticAMD, x86_64). Linux-7.0.0-1020-azure-x86_64-with-glibc2.39. Producer CPU 1 and consumer CPU 3.

Angaria `0.10.10` at `d5c13c73c30f2dd50a8dfff7207370d665565444`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-3.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 514.16 | — | 37.11 | — | — |
| 72 | Angaria None | 1,523.39 | 2.95× | 50.62 | 1.41× | — |
| 72 | Angaria Required | 864.41 | 1.68× | 99.70 | 2.74× | 100.00 |
| 256 | nanomsg | 505.11 | — | 32.79 | — | — |
| 256 | Angaria None | 1,291.92 | 2.56× | 58.09 | 1.75× | — |
| 256 | Angaria Required | 781.59 | 1.56× | 107.93 | 3.24× | 108.31 |
| 512 | nanomsg | 487.83 | — | 33.45 | — | — |
| 512 | Angaria None | 1,070.73 | 2.19× | 71.86 | 2.17× | — |
| 512 | Angaria Required | 692.94 | 1.42× | 122.35 | 3.66× | 122.90 |
| 1,024 | nanomsg | 422.00 | — | 50.65 | — | — |
| 1,024 | Angaria None | 785.40 | 1.86× | 100.81 | 2.02× | — |
| 1,024 | Angaria Required | 569.81 | 1.36× | 140.96 | 2.82× | 142.00 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 505.51 | — | 37.08 | — | — |
| 72 | Angaria None | 1,520.94 | 3.01× | 51.79 | 1.42× | — |
| 72 | Angaria Required | 876.48 | 1.73× | 101.88 | 2.71× | 102.17 |
| 256 | nanomsg | 485.32 | — | 33.96 | — | — |
| 256 | Angaria None | 1,290.11 | 2.66× | 66.02 | 1.95× | — |
| 256 | Angaria Required | 778.48 | 1.62× | 106.55 | 3.19× | 106.95 |
| 512 | nanomsg | 491.43 | — | 32.47 | — | — |
| 512 | Angaria None | 1,056.51 | 2.16× | 76.53 | 2.37× | — |
| 512 | Angaria Required | 690.19 | 1.42× | 125.14 | 3.93× | 125.75 |
| 1,024 | nanomsg | 432.84 | — | 37.91 | — | — |
| 1,024 | Angaria None | 793.06 | 1.87× | 97.59 | 2.53× | — |
| 1,024 | Angaria Required | 571.06 | 1.35× | 147.25 | 3.76× | 148.15 |

## linux-x86-64-4

AMD EPYC 7763 64-Core Processor (AuthenticAMD, x86_64). Linux-7.0.0-1020-azure-x86_64-with-glibc2.39. Producer CPU 1 and consumer CPU 3.

Angaria `0.10.10` at `60f58e839715a7bbbae3281494c2776b065c5079`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-4.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 466.31 | — | 41.93 | — | — |
| 72 | Angaria None | 1,233.10 | 2.65× | 65.65 | 1.57× | — |
| 72 | Angaria Required | 707.26 | 1.51× | 122.60 | 2.91× | 123.05 |
| 256 | nanomsg | 449.17 | — | 38.71 | — | — |
| 256 | Angaria None | 1,063.76 | 2.36× | 76.37 | 2.03× | — |
| 256 | Angaria Required | 641.60 | 1.44× | 142.64 | 3.66× | 143.33 |
| 512 | nanomsg | 450.81 | — | 41.07 | — | — |
| 512 | Angaria None | 893.32 | 1.98× | 94.75 | 2.30× | — |
| 512 | Angaria Required | 586.14 | 1.30× | 142.06 | 3.56× | 142.92 |
| 1,024 | nanomsg | 412.23 | — | 167.83 | — | — |
| 1,024 | Angaria None | 684.43 | 1.66× | 119.51 | 0.74× | — |
| 1,024 | Angaria Required | 484.83 | 1.17× | 175.86 | 1.16× | 177.03 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 470.67 | — | 42.92 | — | — |
| 72 | Angaria None | 1,206.43 | 2.57× | 65.89 | 1.57× | — |
| 72 | Angaria Required | 700.36 | 1.48× | 127.26 | 2.88× | 127.92 |
| 256 | nanomsg | 447.98 | — | 38.15 | — | — |
| 256 | Angaria None | 1,045.04 | 2.32× | 81.69 | 2.10× | — |
| 256 | Angaria Required | 647.06 | 1.45× | 135.66 | 3.65× | 136.35 |
| 512 | nanomsg | 448.08 | — | 38.25 | — | — |
| 512 | Angaria None | 887.62 | 1.98× | 97.83 | 2.39× | — |
| 512 | Angaria Required | 578.40 | 1.29× | 145.55 | 3.87× | 146.24 |
| 1,024 | nanomsg | 413.46 | — | 185.68 | — | — |
| 1,024 | Angaria None | 684.34 | 1.66× | 118.55 | 0.65× | — |
| 1,024 | Angaria Required | 486.46 | 1.18× | 180.40 | 0.98× | 181.93 |
