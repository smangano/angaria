# Step 9.3 compound Field qualification

Framework **0.9.3** adds fixed arrays, ordered heterogeneous tuples, and repeating groups with a fixed capacity to Binary schemas. A repeating group holds a row count and its reserved slots. Unused slots are zero. The first measured revision is `cbf81462c35fc0f4b6c011a77ebe5035a983ae2c`. The final measured revision is `4c37cc3b9fcbac8be8de85b0b5ddc67be0536e5b`, which adds single-pass staging for flat payloads up to 128 bytes. The same-host **0.9.2** control is the Step 9.2 merge `224c52675b3e99e1b61beb00f94b6b6b0e755049`. [Compound Field contract](../../../docs/compound-fields.md) · [Codec study method](METHOD.md)

Both pins passed strict Release builds with diagnostics and `-Wall -Wextra -Werror`. macOS ARM64 passed **1,301** tests and Linux ARM64 passed **1,316**. Both hosts skipped the opt-in isolated disk-exhaustion test. Coverage includes golden nested bytes, bounded row counts, canonical inactive slots, missing or cyclic Field references, checked width and depth, caller-buffer error handling, and public send, receive, replay, capture, and inspection. Primer lesson 34 ran in both suites.

## In-process codec costs

Each host ran 54 attempts per comparison cohort. The table shows the final pin. Changes are paired across the nine rounds, with positive percentages indicating a longer average operation.

| Host | Existing fixture | Operation | 0.9.2 (ns/call) | 0.9.3 (ns/call) | Median paired cost change |
| --- | --- | --- | ---: | ---: | ---: |
| macOS ARM64 | `words` | `encode_into` | 27.82 | 32.06 | +14.3% |
| macOS ARM64 | `words` | `decode` | 55.90 | 61.94 | +11.2% |
| macOS ARM64 | `words` | `validate` | 2.80 | 2.80 | +0.3% |
| macOS ARM64 | `logical` | `encode_into` | 49.71 | 59.50 | +19.9% |
| macOS ARM64 | `logical` | `decode` | 106.03 | 120.89 | +13.9% |
| macOS ARM64 | `logical` | `validate` | 29.15 | 31.55 | +8.8% |
| Linux ARM64 | `words` | `encode_into` | 132.40 | 142.97 | +8.0% |
| Linux ARM64 | `words` | `decode` | 147.13 | 161.34 | +9.6% |
| Linux ARM64 | `words` | `validate` | 10.98 | 11.11 | +1.7% |
| Linux ARM64 | `logical` | `encode_into` | 178.29 | 202.64 | +13.6% |
| Linux ARM64 | `logical` | `decode` | 254.82 | 284.60 | +11.9% |
| Linux ARM64 | `logical` | `validate` | 74.69 | 76.42 | +2.0% |

Single-pass staging reduced the eight-word `encode_into` overhead from **65.0% to 14.3%** on macOS ARM64 and from **17.9% to 8.0%** on Linux ARM64. The final cost is about **4.2 ns** and **10.6 ns** above 0.9.2, respectively. Mixed-field encoding overhead fell from **38.5% to 19.9%** on macOS ARM64 and went from **11.2% to 13.6%** on Linux ARM64. The change keeps private staging for error handling and overlapping output, and the two-pass path for compound values and payloads above 128 bytes. On Linux ARM64, the final flat decode costs remain **9.6%** and **11.9%** higher for the words and mixed fixtures. [Initial macOS ARM64 codec results](mac-initial-codec.json) · [Initial Linux ARM64 codec results](neo-initial-codec.json) · [Final macOS ARM64 codec results](mac-followup-codec.json) · [Final Linux ARM64 codec results](neo-followup-codec.json)

The final 112-byte compound fixture took **173.22 ns** to encode, **430.10 ns** to decode, and **44.77 ns** to validate on macOS ARM64. On Linux ARM64 it took **448.00 ns**, **855.48 ns**, and **105.50 ns** respectively, compared with **229.70 ns**, **250.47 ns**, and **11.12 ns** for 112 bytes of unsigned words. The compound workload visits typed nested members, checks active group rows and zero padding, and builds owning vectors during decode.

## Fixed Binary direct IPC

The matched guard uses the existing one-Queue workload for 64-byte prebuilt frames. Angaria uses fixed recorded logs and 64 Queue credits. Six rounds per host rotate Angaria None, Angaria Required, and nanomsg 1.3.0, alternating adjacent revision order. Each run preloads 8,192 messages, warms up with 4,096, and verifies 16,384 measured deliveries. Angaria Required also verifies consumer acknowledgment. Delivery p99 measures from actual offer to receive return. Linux ARM64 uses CPUs 2 and 3 for this guard and CPU 2 for the codec study. macOS ARM64 uses the native scheduler.

The guard is expected to show similar completed throughput and latency for unchanged flat payloads. Typed construction and interpretation of the new compound workload are measured in-process above. Each IPC table cell is the median of six independent runs.

| Host | Profile | 0.9.2 completed throughput (k messages/s) | 0.9.3 completed throughput (k messages/s) | 0.9.2 delivery p99 (µs) | 0.9.3 delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Angaria None | 1393.64 | 1364.54 | 36.50 | 45.50 |
| macOS ARM64 | Angaria Required | 1025.52 | 1001.65 | 98.00 | 96.00 |
| macOS ARM64 | nanomsg | 893.47 | 881.96 | 25.50 | 20.00 |
| Linux ARM64 | Angaria None | 730.28 | 726.62 | 81.22 | 96.40 |
| Linux ARM64 | Angaria Required | 404.01 | 396.37 | 209.30 | 211.82 |
| Linux ARM64 | nanomsg | 539.10 | 540.45 | 20.32 | 20.34 |

On Linux ARM64, the final paired completed-throughput changes are **−0.7%** for Angaria None and **−2.0%** for Required. Required throughput fell in all six final pairs, ranging from **−3.0% to −1.5%**. Its delivery p99 rose **1.3%**. The None delivery p99 rose **16.7%** in the final paired median, with every pair higher. The initial cohort showed **−2.8%** Required throughput and **+10.2%** None delivery p99. The timed IPC path already has its Binary payload bytes, so the two-pass and single-pass typed encoders are measured separately. [Initial Linux ARM64 IPC results](neo-initial-ipc.json) · [Final Linux ARM64 IPC results](neo-followup-ipc.json)

The raw timestamps locate most of the None p99 change after send return. The final paired median differences are **+13.60 µs** from offer to delivery, **+13.56 µs** from send return to delivery, and **+0.32 µs** from offer to send return. These are independently computed p99 differences. At the median, the count of later sends that had already returned by delivery rose from **19 to 48**. This count gives a lower bound on later accepted work. The post-send interval includes Queue residence, scheduling, and receive work. For Required, final active CPU per publication rose by a paired median of **50.5 ns** in the producer and **51.8 ns** in the consumer. [Linux ARM64 tail and CPU reconstruction](neo-tail-summary.json)

On macOS ARM64, paired throughput changes were **+2.2%** for Angaria None and **−2.4%** for Required, with pairs in both directions. Final delivery p99 changed **+25.4%** for None and **−2.6%** for Required, with both pair ranges crossing zero. macOS ARM64 reported no thermal warning and about 86% aggregate CPU idle in the last pre-codec sample. Linux ARM64 reported 100% aggregate CPU idle in the pre-timing interval samples. [Final macOS ARM64 IPC results](mac-followup-ipc.json)

The two benchmark archives retain all **360** timed attempts and the development and transport-launch diagnostics. Independent readbacks checked every payload. [Archive catalog and restore guide](ARCHIVE.md)

## Replay the measurements

[Restore and verify both archives](ARCHIVE.md), then run from the repository root with Python 3.10 or later.

```sh
study="$PWD/benchmarks/results/milestone-9-compound-fields"
raw="$study/raw"
mkdir -p "$PWD/build"
replay="$(mktemp -d "$PWD/build/m9-compound-replay.XXXXXX")"
(cd "$raw/reproduction" && shasum -a 256 -c baseline.SHA256 && shasum -a 256 -c candidate.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"
source_tree="$replay/source"
(cd "$raw/followup/reproduction" && shasum -a 256 -c followup.SHA256)
for phase in initial followup; do
  prefix="$raw"
  if [[ "$phase" == initial ]]; then
    pin=$(cat "$prefix/reproduction/candidate.commit")
  else
    prefix="$raw/followup"
    pin=$(cat "$prefix/reproduction/followup.commit")
    git -C "$source_tree" fetch "$prefix/reproduction/followup.bundle" refs/heads/milestone-9-3
    git -C "$source_tree" switch --detach FETCH_HEAD
  fi
  test "$(git -C "$source_tree" rev-parse HEAD)" = "$pin"
  check="$source_tree/benchmarks/results/milestone-9-compound-fields/codec-study.py"
  ipc="$source_tree/benchmarks/results/milestone-8-final-qualification/ordinary.py"
  for host in mac Linux ARM64; do
    evidence="$prefix/$host"
    codec_summary="$replay/$host-$phase-codec.json"
    python3 -B "$check" verify "$evidence/codec/timing" --commit "$pin" --output "$codec_summary"
    python3 -B "$ipc" --head-root "$source_tree" verify "$evidence/ipc"
    cmp "$study/$host-$phase-codec.json" "$codec_summary"
    cmp "$study/$host-$phase-ipc.json" "$evidence/ipc/summary.json"
  done
done
python3 -B "$source_tree/benchmarks/results/milestone-8-final-qualification/neo_tail_analysis.py" \
  "$raw/neo/ipc" "$raw/followup/neo/ipc" --profile public-send-recorded --profile public-send-acknowledged \
  --output "$replay/neo-tail-summary.json"
cmp "$study/neo-tail-summary.json" "$replay/neo-tail-summary.json"
```
