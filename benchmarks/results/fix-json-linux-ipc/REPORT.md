# FIX and JSON IPC by payload size

Each trial sends pre-encoded payloads from one process to another and verifies delivery. Angaria uses FIX TagValue for FIX and bounded `OpaqueBytes` for JSON. Both transports carry identical bytes for each format and size. The 72-byte small message accommodates the complete FIX envelope. The workers prepare the messages before timing and verify raw bytes on receive. The measurements cover transport and raw-byte verification. [FIX TagValue encoding standard](https://fixtrading.org/packages/fix-tagvalue-encoding/)

Angaria None records messages with processing acknowledgment disabled. Angaria Required records messages and confirms processing before the receive loop advances. nanomsg uses IPC without recording or processing acknowledgment. The unpaced producer drives each transport to saturation. Tail latency includes time waiting in the transport’s queue under that load. Angaria uses 64 Queue credits. The nanomsg PUSH/PULL sockets configure 128 KiB send and receive buffers. Saturated queueing therefore varies with transport and payload size.

Completed throughput counts verified deliveries. Delivery p99 starts with the logical send and ends at the successful receive return. Ack p99 extends to processing acknowledgment in the Required mode. Each absolute value is a median across attempts. Each × nanomsg column is a median of the corresponding within-round ratios. A throughput ratio above 1 favors Angaria. A delivery p99 ratio below 1 favors Angaria.

## Results at a glance

- On the Intel Xeon, Angaria None completed **1.35–1.75×** nanomsg throughput across both formats and all four sizes. Angaria Required completed **0.88–0.99×** nanomsg throughput while also acknowledging each message.
- Intel delivery p99 favored nanomsg at 72 bytes. Angaria None had lower p99 at 256, 512, and 1,024 bytes. Angaria Required had lower delivery p99 at 512 and 1,024 bytes. The separate acknowledgment column measures through processing acknowledgment.
- On the AMD EPYC, Angaria None completed **2.35–2.99×** nanomsg throughput and Angaria Required completed **1.53–1.67×**. nanomsg had lower delivery p99 at every size on that host.

Each runner completed six rotated rounds with both formats, all four sizes, and all three transport modes. Each attempt used 512 warm-up messages and 8,192 measured messages. The producer and consumer processes and their threads were each pinned to one logical CPU. Results retain each runner’s CPU model and timing population. [GitHub Actions run](https://github.com/smangano/angaria/actions/runs/47742431488) · [Archive and replay](ARCHIVE.md)

Within each host, transport and size, the FIX and JSON median throughputs were within 2.1% of each other.

## Direction across independent runs

Each count covers the eight format and size combinations. A direction counts only when each runner’s within-round median ratio is on the same side of 1. Runs remain independent.

| Transport | Higher throughput on every runner | Lower throughput on every runner | Lower delivery p99 on every runner | Higher delivery p99 on every runner |
| --- | ---: | ---: | ---: | ---: |
| Angaria None | 8/8 | 0/8 | 0/8 | 2/8 |
| Angaria Required | 0/8 | 0/8 | 0/8 | 4/8 |

## linux-x86-64-2

Intel(R) Xeon(R) 6975P-C (GenuineIntel, x86_64). Linux-7.0.0-1018-aws-x86_64-with-glibc2.39. Producer CPU 2 and consumer CPU 3.

Angaria `0.9.9` at `086940a15da664e886e395da4ed6cf010aa2f874`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-1.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 981.83 | — | 32.26 | — | — |
| 72 | Angaria None | 1,701.33 | 1.75× | 45.62 | 1.52× | — |
| 72 | Angaria Required | 955.99 | 0.98× | 92.78 | 2.86× | 93.10 |
| 256 | nanomsg | 982.77 | — | 66.91 | — | — |
| 256 | Angaria None | 1,512.53 | 1.53× | 56.85 | 0.84× | — |
| 256 | Angaria Required | 875.31 | 0.90× | 97.09 | 1.42× | 97.55 |
| 512 | nanomsg | 891.37 | — | 219.33 | — | — |
| 512 | Angaria None | 1,213.12 | 1.36× | 66.46 | 0.30× | — |
| 512 | Angaria Required | 781.71 | 0.88× | 108.83 | 0.49× | 109.40 |
| 1,024 | nanomsg | 642.89 | — | 169.09 | — | — |
| 1,024 | Angaria None | 878.61 | 1.37× | 86.34 | 0.52× | — |
| 1,024 | Angaria Required | 633.70 | 0.99× | 126.01 | 0.74× | 126.79 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 982.19 | — | 27.40 | — | — |
| 72 | Angaria None | 1,688.09 | 1.69× | 49.65 | 1.81× | — |
| 72 | Angaria Required | 958.32 | 0.98× | 90.60 | 3.29× | 90.91 |
| 256 | nanomsg | 974.51 | — | 67.88 | — | — |
| 256 | Angaria None | 1,483.88 | 1.51× | 56.84 | 0.83× | — |
| 256 | Angaria Required | 892.96 | 0.91× | 93.72 | 1.40× | 94.11 |
| 512 | nanomsg | 890.01 | — | 219.07 | — | — |
| 512 | Angaria None | 1,213.75 | 1.37× | 67.83 | 0.31× | — |
| 512 | Angaria Required | 783.57 | 0.88× | 109.18 | 0.50× | 109.76 |
| 1,024 | nanomsg | 641.84 | — | 173.53 | — | — |
| 1,024 | Angaria None | 869.79 | 1.35× | 90.31 | 0.53× | — |
| 1,024 | Angaria Required | 631.78 | 0.98× | 129.97 | 0.75× | 130.74 |

## linux-x86-64-1

AMD EPYC 9V74 80-Core Processor (AuthenticAMD, x86_64). Linux-7.0.0-1020-azure-x86_64-with-glibc2.39. Producer CPU 1 and consumer CPU 3.

Angaria `0.9.9` at `086940a15da664e886e395da4ed6cf010aa2f874`. 144 verified attempts across 6 rounds.

![Completed throughput and delivery p99 across sizes](fix-json-ipc-2.svg)

### FIX TagValue

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 544.05 | — | 34.29 | — | — |
| 72 | Angaria None | 1,629.30 | 2.99× | 44.97 | 1.31× | — |
| 72 | Angaria Required | 910.77 | 1.67× | 91.88 | 2.68× | 92.16 |
| 256 | nanomsg | 521.64 | — | 31.43 | — | — |
| 256 | Angaria None | 1,487.36 | 2.84× | 50.79 | 1.56× | — |
| 256 | Angaria Required | 854.56 | 1.64× | 98.15 | 3.10× | 98.49 |
| 512 | nanomsg | 519.05 | — | 30.83 | — | — |
| 512 | Angaria None | 1,310.78 | 2.52× | 62.44 | 2.06× | — |
| 512 | Angaria Required | 795.23 | 1.53× | 109.15 | 3.55× | 109.57 |
| 1,024 | nanomsg | 458.41 | — | 32.15 | — | — |
| 1,024 | Angaria None | 1,093.04 | 2.39× | 64.25 | 1.99× | — |
| 1,024 | Angaria Required | 701.50 | 1.53× | 115.03 | 3.60× | 115.70 |

### JSON

| Payload (bytes) | Transport | Completed throughput (k msg/s) | × nanomsg | Delivery p99 (µs) | × nanomsg | Ack p99 (µs) |
| ---: | --- | ---: | ---: | ---: | ---: | ---: |
| 72 | nanomsg | 543.99 | — | 34.19 | — | — |
| 72 | Angaria None | 1,620.38 | 2.99× | 48.06 | 1.40× | — |
| 72 | Angaria Required | 907.81 | 1.67× | 95.60 | 2.80× | 95.89 |
| 256 | nanomsg | 525.48 | — | 31.37 | — | — |
| 256 | Angaria None | 1,470.79 | 2.82× | 49.75 | 1.60× | — |
| 256 | Angaria Required | 862.51 | 1.64× | 97.54 | 3.11× | 97.92 |
| 512 | nanomsg | 517.73 | — | 30.64 | — | — |
| 512 | Angaria None | 1,311.98 | 2.54× | 56.28 | 1.79× | — |
| 512 | Angaria Required | 795.27 | 1.54× | 105.59 | 3.40× | 106.00 |
| 1,024 | nanomsg | 460.57 | — | 34.05 | — | — |
| 1,024 | Angaria None | 1,084.40 | 2.35× | 64.50 | 1.93× | — |
| 1,024 | Angaria Required | 707.76 | 1.54× | 113.80 | 3.33× | 114.36 |
