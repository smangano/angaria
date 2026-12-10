# PR #133 regression isolation

The measured base was Milestone 10 `2a6306e` and the PR runtime was `f8e64a5`. The trials used the same dedicated ARM64 systems and static Release configuration as the [matched benchmark report](BENCHMARKS.md). Every percentage in the paired columns is the median of the trial-pair percentage changes. A distribution shown as a median of absolute measurements can differ from the paired change.

## macOS ARM64 one-credit QueueFull

**The shorter QueueFull diagnostic strings caused the throughput loss in the one-credit retry workload.** Substituting just the short strings into the base slowed it by 4.8%. Putting those strings on the PR build in place of the old strings slowed it by 8.7%. Both edits changed only the return expression in `EphemeralQueueWriter::send`. The exact base and PR lost 5.9% in this cohort. [Changed return expression](https://github.com/smangano/angaria/blob/f8e64a552f5f5f563dbfcd6150e6e4ed0f040fee/src/ephemeral_queue.cpp#L683-L687)

| One-credit comparison | Completed throughput change | Producer retries change | Producer CPU per delivery change | Pairs with lower throughput |
| --- | ---: | ---: | ---: | ---: |
| Base → PR | −5.9% | +22.6% | +6.3% | 10/12 |
| Base → base with short diagnostics | −4.8% | +20.1% | +5.1% | 10/12 |
| PR with old diagnostics → PR | −8.7% | +28.7% | +9.5% | 11/12 |
| Base → same binary | −0.6% | −0.1% | +0.6% | 7/12 |
| PR → byte-identical rebuild | −1.4% | +2.5% | +1.5% | 7/12 |

![Paired macOS QueueFull throughput and retry-count changes](macos-regression-isolation.svg)

Each cell had 16,384 measured messages after 2,048 warmups. The saturated producer yields and retries the same publication on QueueFull. Delivery p99 was 1 µs in every one-credit lane. The short strings remove allocation work on each rejection, and the end-to-end loop encounters more rejections and spends more CPU per completed delivery. These trials identify the triggering change. The role of the benchmark's yield and rescheduling behavior in the extra retries remains a hypothesis. At 64 credits, typical runs rarely hit QueueFull, and the same-binary control and short-string effects overlapped. The OS indexing process occupied about one core during the new trials. Both reciprocal changes and both controls ran interleaved on the same 32-core machine. The prior exact-base/PR cohorts measured a 6.7% and an 8.2% loss at one credit.

## Linux ARM64 64-byte recorded None

**The Linux p99 increase follows Queue buildup near saturation and is sensitive to link placement. A specific PR hunk remains unproven.** In the 18-round repeat on the original CPU pair, the paired base-to-PR p99 increase was 9.70 µs, ranging from −15.64 to +44.72 µs. Base-versus-itself differences ranged from −26.16 to +32.80 µs. With the roles reversed, the paired difference fell to 3.70 µs.

| Exact base → PR | Paired p99 change (µs) | Range across pairs (µs) | Pairs with higher p99 |
| --- | ---: | ---: | ---: |
| Saturated, 64 credits, original CPU placement | +9.70 | −15.64 to +44.72 | 12/18 |
| Saturated, 64 credits, reversed CPU roles | +3.70 | −28.32 to +42.08 | 7/12 |
| Saturated, eight credits | +0.22 | −0.16 to +0.48 | 4/6 |
| Paced at 100,000 offers/s, 64 credits | −0.16 | −0.28 to +0.88 | 2/6 |

The primary exact comparison saw absolute median delivery p99 rise from 47.78 to 65.44 µs. The producer's send p99 was 3.04 µs in each revision. The median count of outstanding deliveries at the producer's send return rose from about 15 to 22, estimated from the paired worker timestamps. The median completed throughput rose 0.96% by pairs. More of the tail accumulated between send return and receive. These measurements describe saturation on the recorded transport with 64 credits.

| Isolation test at 64 credits and saturation | Paired p99 change (µs) | What the comparison establishes |
| --- | ---: | --- |
| Base plus shared Registry snapshot | +14.64 | Adding the snapshot to the base moved p99 up. |
| PR without shared Registry snapshot → PR | −10.34 | Adding the same snapshot on the PR moved p99 down. |
| Base plus pressure-sampling refactor | +0.32 | This edit switched GCC to the PR receive-scan instruction sequence with a small paired p99 change. |
| PR with old pressure sampling → PR | +0.84 | Restoring the old sampling code barely moved the paired median. |
| PR with private catalog and old sampling → same PR with new sampling | −0.10 | The old-sampling variant had the base scan instructions and still showed a +25.44 µs p99 difference from the base. |
| Exact base objects with only 64 bytes of unexecuted link padding | +6.78 | A link-only change reproduced the size of the +5.04 µs PR shift in this cohort. |
| Exact base objects with only 4,096 bytes of unexecuted link padding | −11.16 | A different placement moved the same baseline in the opposite direction. |

![Linux delivery p99 across controls, queue depths, and reciprocal changes](linux-regression-isolation.svg)

The shared snapshot and pressure-sampling edits can each change GCC's inlining of the receive scan. The disassembly shows the base and PR emit 510 and 502 instructions for that function, with different handling of a shared pointer copy. The pressure-only base uses the PR instruction sequence despite the small p99 change. Restoring the base instruction sequence in the PR with a private catalog leaves elevated p99. The link controls use the exact baseline worker and runtime objects and insert bytes between them at link time. They execute the same logic and demonstrate sensitivity to placement. These tests support a queueing and layout explanation and leave the precise hardware mechanism open. [Paired values by round](regression-isolation-pairs.csv)

## Evidence and replay

Archive `2026-12-09-pr133-regression-isolation-f8e64a5` preserves the original attempts, build commands, patches, source, binary hashes, disassembly, worker samples, transcripts, hardware placement, and load snapshots. The restored attempts verified **632 trials and 10,354,688 deliveries**. Replaying a cohort rechecks the request, CPU affinity where pinned, per-attempt hash, worker commands, FIFO and payload identity, and completion accounting. [Archive checksum catalog](regression-evidence.json)

From the repository root, with Matplotlib installed, restore and verify the original sources of the plotted measurements.

```sh
archive=$(cd "${ANGARIA_BENCHMARK_ARCHIVE:?Set the archive directory}" && pwd -P)
(cd "$archive" && shasum -a 256 -c SHA256SUMS)
scratch=$(mktemp -d "${TMPDIR:-/tmp}/angaria-pr133-isolation.XXXXXX")
for bundle in macos-arm64 linux-arm64 linux-arm64-link-layout linux-arm64-pressure-sampling; do
  mkdir "$scratch/$bundle"
  tar -xzf "$archive/$bundle.tar.gz" -C "$scratch/$bundle"
done
mac="$scratch/macos-arm64"
linux="$scratch/linux-arm64"
layout="$scratch/linux-arm64-link-layout"
pressure="$scratch/linux-arm64-pressure-sampling"
python3 -B "$mac/isolate.py" replay "$PWD" "$mac/mac" --jobs 4
python3 -B "$linux/isolate.py" replay "$PWD" "$linux/linux" --jobs 4
python3 -B "$layout/isolate-layout.py" replay "$PWD" "$layout/layout" --jobs 4
python3 -B "$pressure/isolate-pressure.py" replay "$PWD" "$pressure/pressure" --jobs 4
mkdir "$scratch/figures"
python3 -B benchmarks/results/milestone-10-independent-review/render_regression_isolation.py \
  "$mac/mac/verified.json" "$linux/linux/verified.json" "$layout/layout/verified.json" \
  "$pressure/pressure/verified.json" "$scratch/figures"
```
