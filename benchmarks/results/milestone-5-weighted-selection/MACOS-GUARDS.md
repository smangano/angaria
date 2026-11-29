# Step 5.5 macOS regression guards

MacStudio arm64, macOS 27.2, AppleClang 21.0.0.21000401. The Release builds used `-Wall -Wextra -Werror` with diagnostics enabled, Boost 1.92.0 and GoogleTest 1.18.0. The baseline is the Step 5.4 PR head (`0de3f00`, identical tree to staging merge `4d42c0d`). The candidate is the Step 5.5 implementation. Candidate CTest passed **981/981**, including the seeded primer, exact draw and rejection fixtures, and process interruption.

The same-process guards exercise all input counts (1/2/4/8), both acknowledgment modes and producer layouts, with warm and post-reopen runs. They require zero hot allocations, Session-gate acquisitions, topology rebuilds and native file work. Five serial observations per cell alternate baseline-first and candidate-first order. The measured interval includes publish, receive and any required acknowledgment. Reopening and catch-up are timed separately.

Across the 96 matched existing-policy cells, median elapsed time per completed message changed by **+0.68%**, with a range of **−7.96% to +8.14%**. The largest increase was 384 → 415 ns in warm single-input distinct RoundRobin None. Its sample ranges overlap (375–396 ns and 382–448 ns).

Across 32 candidate cells, WeightedRandom took a median **+1.02%** elapsed time versus Fair, from **−4.39% to +12.15%**. The largest change occurred with eight distinct inputs and no acknowledgment after reopening, from 592 to 664 ns per message (ranges 589–605 ns and 663–669 ns). The same warm profile changed from 596 to 657 ns. The policies use the same checked workload and can serve ready messages in different orders. The added weight traversal and generator work make a policy cost plausible. These same-process observations do not establish transport tail latency. See the [Linux independent-process study](REPORT.md).

The guard logs are under `macos-arm64-guards/` in archive `2026-11-29-step-5-5-linux-arm64`. To reconstruct the results, group `MULTI_SOURCE_PERFORMANCE` records by policy, acknowledgment mode, input count, producer layout and whether the Source reopened. Compute per-cell medians over the five observations before comparing elapsed times.

```text
93171705ccbdccfa571d9f3444f5a40db3bd513318409bb66e00219e3dff0cf3  guard-baseline-1.log
e9a218617d3e4a81ce2cf5de090d44127557e6a16b5b25335310e09f796cf965  guard-baseline-2.log
2271f5a3ab443c55fd15ba3cca1aebff5e586bff3734290e9162840e532483a3  guard-baseline-3.log
ed216087393ebf469e3b4b08a1738080a701994d149a75cfb8ae4dcf7144d763  guard-baseline-4.log
7267e50826cbe8bea93ace5a9c8ad9761b5576cbd2bd8bc5aa06cc49d130f3e9  guard-baseline-5.log
1166684a668c5f6a5be25fe27f7c608b18494e7850621aa76b7e1cf98554ab44  guard-candidate-1.log
c3cd78e4e60cbfd7bd0ac57e17e26f2475236d21c75879ec0926d170bcf97350  guard-candidate-2.log
670ac732a32dbb47ff2713dbd49a5b91ddc68ddaa54cedd96513b9b0299f2dc6  guard-candidate-3.log
32a9edae23873830b7a4929daaf07adacd7bb4e954c888b9b42ef7537da7a1e7  guard-candidate-4.log
d868365456f9416da034c2c1914ea86b60dc6537bad4967d853e39819adbe5d4  guard-candidate-5.log
b300791e1b07c12e6b0179df41d8d98e18011eb7e7592f29653a9136a2402531  ctest.log
```

Guard executable SHA-256: baseline `afbe0091719bbe1958aaa0a9286ae0aab7e4b54d4d06b38d971b97c4b85dc186`, candidate `41fb4a9b99c09a7145ea90f9eb85e28fa1c83a775a649ace521ea2cf71268348`.
