# Step 5.4 macOS regression guards

MacStudio arm64, macOS 27.2, AppleClang 21.0.0.21000401. Release builds used `-Wall -Wextra -Werror`, diagnostics enabled, Boost 1.92.0 and GoogleTest 1.18.0. The baseline is staging commit `6fcc40353b3209188c7656065124a700c960c1db` (0.5.3). The candidate is the Step 5.4 working tree including the final local exhaustion guard and historical priority validation. Candidate CTest passed **965/965**, including the primer, interrupted Fair recovery and the existing public runtime performance guards.

The same-process guard sends and completes equal batches through 1/2/4/8 inputs in both acknowledgment modes and producer layouts, including a separate post-reopen pass. The measured interval includes send and receive and the ACK where required. Reopening and catch-up are measured outside that interval. Five serial repetitions alternated baseline-first and candidate-first. Each run passed the guards for allocation, Session gate use, topology rebuilds, and native file work. These counters were expected to stay at zero. Fair adds a readiness check across the frozen membership and a selected-row quota debit, so additional time is possible even with those counters at zero.

Across the 64 matched Strict and RoundRobin cells, the median change in median elapsed time per publication was **−0.15%**, ranging from **−10.54% to +11.70%**. The largest increases were 502 → 561 ns for resumed eight-input distinct RoundRobin None and 494 → 544 ns for warm four-input distinct Strict None. Both five-run ranges overlap. Those short measurements resolve the guard at a granularity of a few dozen nanoseconds per publication and do not establish a consistent tail-latency or throughput regression. Fair took **+0.80%** median elapsed time versus candidate Strict across the 32 matched cells, with individual median changes of **−9.45% to +12.19%**. This guard times the same-process cycle. See the independent-process Linux study for delivery latency and completed throughput.

The raw logs were copied to `macos-arm64-guards/` in archive `2026-11-29-step-5-4-linux-arm64` and checksum-verified from the NAS. Each `MULTI_SOURCE_PERFORMANCE` record includes the cell key, timing, and completion count. Group by policy, acknowledgment mode, input count, producer layout and whether the Source reopened. Compute the median of the five observations per cell, divide candidate by control and subtract one. Each of the 64 baseline and 96 candidate cells has five observations. See the [archive instructions](ARCHIVE.md) for the checksum manifests.

```text
9ababdd99a726902d69d3bcdac1fcc937bfcf25061063b6711379664d78bb1f0  guard-baseline-1.log
2442f83c30dd1f9ea71e6f9940cceb2811fcbf0ec1660db032b8842e2a8c0ea0  guard-baseline-2.log
df0d9ed3200f93fda62d00c2f54ea4e1102afd1ac8b444f77e2b4926a55c4778  guard-baseline-3.log
842b11ba0b15933d20da54ce6e90264cb66d78518b95abb6cd5d1dc136431e76  guard-baseline-4.log
a09d12bd657ca24607e5ed3b1d1d88df7ff452996ce569485d0251feae850852  guard-baseline-5.log
1fa41f3dbb2de6f5b6a7330d4860bdba28adff9939d2bc133bf92900ce1c9fdf  guard-build-1.log
346cef939f3294e85649d2103aa9519e183d3f2c33d93a108d3f99821e492e36  guard-build-2.log
39b420a3414df181f95eb20388060fa6e855f147c5a77427bc356030ee243b95  guard-build-3.log
9e77c688d92dbc61a40f0f1ac225e98d43227d601c3d21cc4f46c33f1f77d5bd  guard-build-4.log
bba7e622a12546d15cd2e04a0746a9bf4c6904586b18af52fe5cecb7abdb5c86  guard-build-5.log
7884c53e21a45c7b64ce71eeee9f119a5e6b07c1c21b37d6cbbcbea79599c581  ctest.log
```

Guard executable SHA-256: baseline `da550e743ec7b95fff65aadf76d251b6060d587326f8147334eac8f993a1e177`, candidate `afbe0091719bbe1958aaa0a9286ae0aab7e4b54d4d06b38d971b97c4b85dc186`.
