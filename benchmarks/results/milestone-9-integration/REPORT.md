# Milestone 9 integration qualification

Framework **0.9.9** integrates labeled bounded bytes, structured Binary Fields, Session text pools, Field validation, text serialization, and the Source operation optimization. The measured integration commit changes only the framework version. The [completion review](../../../docs/milestones/milestone-9-completion.md) describes the supported formats and links the six runnable lessons.

## Native qualification

macOS ARM64 and Linux ARM64 built the integration candidate in Release with diagnostics enabled and `-Wall -Wextra -Werror`. macOS ARM64 targets macOS 15. The suites exercise native admission, producer and consumer recovery, the 37 runnable primer lessons, and archive-to-text round trips with the exact schema and nested Field rules. Both suites skip the opt-in filesystem-exhaustion test. The prior storage qualification includes that scenario on both hosts. [Real filesystem exhaustion qualification](../milestone-8-final-qualification/REPORT.md#native-tests-and-retained-evidence)

| Host | Passed | Skipped |
| --- | ---: | ---: |
| macOS ARM64 | 1,337 | 1 |
| Linux ARM64 | 1,352 | 1 |

The Release runtime has 55 object files per host. The byte comparison found 54 identical on each host. The remaining object is `src/runtime_session.cpp.o`, which uses the generated framework version. The measured baseline is `aa727441b653c8382f6e6b5d228af78a1a3a3558` and the integration build is `514b454e72822b00fc3768cf10109b7310843424`.

## Matched delivery benchmarks

The expected result is stable cost across the version increment. Both Release comparison builds disable diagnostics and use the same worker source and build flags on each host. Each row represents six alternating pairs. Absolute values are medians of the two cohorts, and percentage changes are medians of the paired ratios. Completed throughput counts verified deliveries per second. Delivery p99 ends when receive returns.

The fixed workload uses 64-byte messages and 64 Queue credits with 8,192 prefill, 4,096 warm-up, and 16,384 measured messages per attempt. The fixed runs include the same nanomsg 1.3.0 control. Linux ARM64 used CPUs 2 and 3. macOS ARM64 used its native scheduler. The background snapshots recorded active Codex and system processes before macOS ARM64 timing.

| Host and collection | Profile | Completed throughput (k messages/s), 0.9.8 → 0.9.9 | Paired change | Delivery p99 (µs), 0.9.8 → 0.9.9 | Paired change |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Angaria None | 1347.08 → 1271.73 | −6.23% | 50.00 → 32.00 | −25.21% |
| macOS ARM64 | Angaria Required | 1029.46 → 1018.08 | −2.72% | 97.00 → 97.50 | +1.19% |
| macOS ARM64 | nanomsg | 930.64 → 922.28 | −0.23% | 19.50 → 21.00 | −3.33% |
| macOS ARM64 repeat | Angaria None | 1386.14 → 1284.87 | −6.29% | 32.50 → 44.50 | +24.88% |
| macOS ARM64 repeat | Angaria Required | 1025.42 → 1024.29 | +0.39% | 100.50 → 94.00 | −6.00% |
| macOS ARM64 repeat | nanomsg | 900.86 → 911.70 | −5.47% | 43.00 → 21.50 | −49.73% |
| Linux ARM64 | Angaria None | 728.65 → 722.80 | −0.57% | 31.70 → 31.92 | −3.41% |
| Linux ARM64 | Angaria Required | 415.81 → 413.69 | −0.46% | 203.84 → 206.12 | +1.26% |
| Linux ARM64 | nanomsg | 550.88 → 556.72 | +1.20% | 12.28 → 13.76 | +1.38% |

[Archived figure · Paired fixed-message benchmark changes](../HISTORICAL-FIGURES.md#milestone-9-integration)

The figure uses the first fixed collection on each host. Linux ARM64 fixed throughput moved −0.57% in None and −0.46% in Required. Required delivery p99 rose 1.26% and acknowledgment p99 rose 1.24%.

macOS ARM64 None throughput was 6.23% lower in the first collection and 6.29% lower in the repeat. Five of six pairs fell in each collection. None delivery p99 moved −25.21% and +24.88% respectively. The repeat's nanomsg throughput also fell 5.47%. A same-executable control with the 0.9.9 worker showed a None throughput median of −1.23%, with individual changes from −3.57% to +8.63%. The control shows pair-to-pair timing variation, while the repeated throughput difference between releases remains unresolved. Comparing the two macOS ARM64 workers found one differing byte in the machine-code section, an instruction in Session creation that writes the last digit of the framework version. A one-byte difference in the constants section carries the same version digit. [macOS ARM64 repeat](summaries/mac-fixed-repeat.json) · [macOS ARM64 same-binary control](summaries/mac-same-binary.json)

The mixed workload cycles through 64, 129, 511, and 1,024 bytes, with 64 Queue credits, 512 warm-up publications and 8,192 measured deliveries per attempt. The verifier checks the payload hashes, length, order, and completion of Required acknowledgments. Linux ARM64 pins the producer and consumer to CPUs 2 and 3 respectively.

| Host and collection | Profile | Completed throughput (k messages/s), 0.9.8 → 0.9.9 | Paired change | Delivery p99 (µs), 0.9.8 → 0.9.9 | Paired change |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Angaria None | 641.43 → 652.26 | +1.55% | 40.00 → 39.50 | −9.84% |
| macOS ARM64 | Angaria Required | 559.47 → 644.67 | +11.62% | 121.50 → 129.00 | +0.69% |
| Linux ARM64 | Angaria None | 330.92 → 322.37 | −0.69% | 225.96 → 345.76 | +15.16% |
| Linux ARM64 | Angaria Required | 248.38 → 245.52 | −1.36% | 537.30 → 555.78 | +8.72% |

Linux ARM64 mixed throughput fell 0.69% in None and 1.36% in Required. Delivery p99 rose 15.16% and 8.72% respectively, with individual pairs moving in both directions. macOS ARM64 mixed Required throughput moved +11.62% by paired median, with pair changes from −33.08% to +37.20%. These mixed results have wider timing variation than the Linux ARM64 fixed guard and provide a check on verified delivery across lengths.

## Performance evidence carried forward

Step 9.7 compared Milestone 8 integration with the final message-format features. Step 9.8 measured the separate Source change across fixed and mixed payloads. The Linux ARM64 fixed confirmation for that change improved Required completed throughput by 4.67% and lowered None delivery p99 by 67.43%, while None completed throughput fell 1.65% in the same six pairs. Linux ARM64 mixed Required throughput improved 5.31%. The fresh integration guard above measures a version-only change on top of both steps. [Step 9.7 qualification](../milestone-9-final-qualification/REPORT.md) · [Step 9.8 Source confirmation](../milestone-9-transport/REPORT.md#source-optimization-confirmation)

[Timing summaries](summaries/) · [Evidence archive and replay](ARCHIVE.md)
