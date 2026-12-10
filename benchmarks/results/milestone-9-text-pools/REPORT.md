# Step 9.4 symbols and UTF-8 string pools

Framework **0.9.4** adds Symbol and UTF-8 string Fields to fixed Binary schemas. Applications intern text explicitly. Payloads carry Session-local ordinals and decode to owning values. Pool entries remain available after a Task restart or producer-log reclamation. TOML version 6 adds per-Field limits. Set the pool capacities when creating the Session. The native Session format is **5.12**. [Text pool contract](../../../docs/text-pools.md) · [Primer lesson 35](../../../docs/primer.md#35-share-text-with-symbols-and-utf-8-strings)

The final measured revision is `057ff2353b7af9c850bf1fb1ffd9a728ea61528b`. The initial revision, `77c1c795d22b0e963fb321d91e10f0152459f0a4`, scoped the first macOS ARM64 codec check. The intervening writer follow-up, `bbd4c61563efdec02f6fe1f0a825186bc450b2ce`, qualified the first performance adjustment on both hosts. The validator follow-up, `1badcdc96035f4831c87fad730546119421b6133`, isolates pooled validation. All cohorts use the Step 9.3 merge `b21e0eb9e8dcf879b7ee917f848f49ce2969c0a7` as a same-host 0.9.3 baseline. [Method](METHOD.md)

## Strict qualification

macOS ARM64 (Apple M3 Ultra, macOS ARM64, Apple Clang 21) passed **1,314** tests. Linux ARM64 (Neoverse N1, Linux ARM64, GCC 11.4) passed **1,329** tests. Both skipped the opt-in isolated disk-exhaustion test. New coverage includes canonical UTF-8 and capacity errors, simultaneous independent interns, process death before pool commitment, exact Session identity, replay, retention, and inspection. Primer lesson 35 ran in both suites.

On the first Linux ARM64 run, an existing EventFd test did not observe a notification within its first writer generation. All of that test's send and generation assertions passed. The test passed eight consecutive targeted reruns and passed in the final full suite. The original failure and all reruns are retained. [Archive catalogs](ARCHIVE.md)

## Pooled Field costs

The focused fixture encodes a 15-byte symbol and a 73-byte string into 12 Binary bytes. Each table entry shows nanoseconds per operation from nine attempts. Encode and decode use committed text. A fresh intern includes acquiring the file lock, writing the entry and publishing its reference. A duplicate intern looks up the committed text without appending. The 0.9.3 baseline has no pooled equivalent. [macOS ARM64 results](mac-pool.json) · [Linux ARM64 results](neo-pool.json)

| Operation | macOS ARM64 median (ns/op) | macOS ARM64 range (ns/op) | Linux ARM64 median (ns/op) | Linux ARM64 range (ns/op) |
| --- | ---: | ---: | ---: | ---: |
| Encode into caller buffer | 91.7 | 87.7–93.3 | 320.6 | 320.0–322.0 |
| Decode to owning text | 104.5 | 99.3–105.1 | 245.5 | 241.0–260.5 |
| Validate encoded references | 38.9 | 36.6–40.0 | 102.4 | 101.0–120.6 |
| Intern new symbol | 19,081.8 | 18,995.5–20,095.8 | 6,737.4 | 6,723.9–6,785.3 |
| Intern duplicate symbol | 28.0 | 26.8–35.3 | 77.2 | 76.8–77.7 |
| Intern new string | 18,626.1 | 18,502.0–20,177.0 | 6,719.0 | 6,694.3–6,760.8 |
| Intern duplicate string | 48.4 | 47.4–56.7 | 187.9 | 187.5–190.4 |

## Matched flat codec controls

The unchanged 64-byte fixtures use the same values and exact bytes on both revisions. Changes are medians of paired ratios. Lower cost is better. [macOS ARM64 results](mac-codec.json) · [Linux ARM64 results](neo-codec.json)

| Host | 64-byte fixture | 0.9.3 encode (ns/op) | 0.9.4 encode (ns/op) | Paired encode change | Paired decode change | Paired validation change |
| --- | --- | ---: | ---: | ---: | ---: | ---: |
| macOS ARM64 | Words | 32.0 | 32.4 | +2.2% | +1.1% | 0.0% |
| macOS ARM64 | Logical | 59.4 | 60.9 | +2.1% | +1.7% | -17.5% |
| Linux ARM64 | Words | 142.0 | 140.5 | -1.3% | +4.8% | -2.1% |
| Linux ARM64 | Logical | 202.3 | 203.5 | +0.8% | 0.0% | -0.9% |

On macOS ARM64, the first paired encode costs rose 18.9% for Words and 9.2% for Logical, roughly 6 ns per call. The pooled branches expanded the generated Field writer's stack from 160 to 304 bytes. Moving fallible pool lookup out of the common writer restored the 160-byte frame. Both final encode changes were below 3%. [Initial macOS ARM64 results](mac-initial-codec.json) · [Writer follow-up](mac-writer-codec.json)

On Linux ARM64, Logical validation initially rose from 78.5 to 108.6 ns. Outlining the pooled validation restored the common validator's 128-byte stack frame, but GCC 11.4 still called it per Field. The isolated loop experiment first took stable bounds from a span, reducing 105.9 to 98.6 ns across six pairs. Skipping calls for Fields whose wire representation accepts every bit pattern reduced 106.6 to 77.2 ns in a second six-pair experiment. The final matched cohort measured **76.6 to 76.0 ns** for Logical validation, a paired change of **−0.9%**. The remaining repeatable cost was Linux ARM64 Words decode, which rose from **161.4 to 169.3 ns** by cohort median and **4.8%** by paired median. The IPC workload uses prebuilt frames. [Writer follow-up](neo-writer-codec.json) · [Validator follow-up](neo-validator-codec.json) · [Final Linux ARM64 codec results](neo-codec.json)

## Matched IPC

Each cell is the median of six runs. Throughput counts verified completed messages. Delivery p99 measures from actual offer to receive return. The nanomsg columns repeat the same version and workload as a host control. [macOS ARM64 results](mac-ipc.json) · [Linux ARM64 results](neo-ipc.json)

| Host | Profile | 0.9.3 throughput (k messages/s) | 0.9.4 throughput (k messages/s) | 0.9.3 delivery p99 (µs) | 0.9.4 delivery p99 (µs) |
| --- | --- | ---: | ---: | ---: | ---: |
| macOS ARM64 | Angaria None | 1,378.26 | 1,365.55 | 36.50 | 38.00 |
| macOS ARM64 | Angaria Required | 1,020.27 | 1,023.46 | 97.00 | 93.50 |
| macOS ARM64 | nanomsg | 887.15 | 1,053.56 | 33.50 | 19.00 |
| Linux ARM64 | Angaria None | 721.20 | 733.28 | 102.68 | 91.54 |
| Linux ARM64 | Angaria Required | 398.93 | 408.16 | 204.04 | 202.00 |
| Linux ARM64 | nanomsg | 551.03 | 531.31 | 14.50 | 18.18 |

On Linux ARM64, paired completed throughput changed +1.2% for Angaria None and +2.2% for Angaria Required. Paired delivery p99 changed −8.8% for None and −0.9% for Required, with pair ranges crossing zero. Earlier cohorts measured None p99 changes of +7.7% and −11.5%. [Writer follow-up](neo-writer-ipc.json) · [Validator follow-up](neo-validator-ipc.json)

On macOS ARM64, paired throughput changed −1.6% for Angaria None and +0.1% for Required. Paired p99 changed +4.1% and −1.5% respectively. All four pair ranges crossed zero. The final macOS ARM64 pre-IPC sample had 86.3% idle CPU and no thermal warning. Linux ARM64's pre-timing interval samples reported 100% aggregate idle at the displayed precision. [Archive and replay](ARCHIVE.md)

## Replay the measurements

[Restore and verify all archives](ARCHIVE.md), then run from the repository root with Python 3.10 or later. The restore procedure sets `earlier` to the directory containing the earlier checkouts.

```sh
study="$PWD/benchmarks/results/milestone-9-text-pools"
raw="$study/raw"
replay=$(mktemp -d "$PWD/build/m9-text-pool-replay.XXXXXX")
(cd "$raw/reproduction" && shasum -a 256 -c baseline.SHA256 && shasum -a 256 -c candidate.SHA256)
tar -xzf "$raw/reproduction/candidate-source.tar.gz" -C "$replay"

replay_cohort() {
  local source_tree=$1 raw=$2 suffix=$3
  local verifier="$source_tree/benchmarks/results/milestone-9-text-pools"
  local ipc="$source_tree/benchmarks/results/milestone-8-final-qualification/ordinary.py"
  local pin
  pin=$(cat "$raw/reproduction/candidate.commit")
  test "$(git -C "$source_tree" rev-parse HEAD)" = "$pin"
  for host in mac Linux ARM64; do
    evidence="$raw/$host"
    python3 -B "$verifier/codec-study.py" verify "$evidence/codec/timing" --commit "$pin" --output "$replay/$host${suffix}-codec.json"
    python3 -B "$verifier/pool-study.py" verify "$evidence/pool/timing" --commit "$pin" --output "$replay/$host${suffix}-pool.json"
    python3 -B "$ipc" --head-root "$source_tree" verify "$evidence/ipc"
    cmp "$study/$host${suffix}-codec.json" "$replay/$host${suffix}-codec.json"
    cmp "$study/$host${suffix}-pool.json" "$replay/$host${suffix}-pool.json"
    cmp "$study/$host${suffix}-ipc.json" "$evidence/ipc/summary.json"
  done
}

replay_cohort "$replay/source" "$raw" ""
writer="$earlier/writer/source"
replay_cohort "$writer" "$writer/benchmarks/results/milestone-9-text-pools/raw" "-writer"
validator="$earlier/validator/source"
replay_cohort "$validator" "$validator/benchmarks/results/milestone-9-text-pools/raw" "-validator"
initial="$earlier/initial/source/benchmarks/results/milestone-9-text-pools"
initial_pin=$(cat "$initial/raw/reproduction/candidate.commit")
python3 -B "$initial/codec-study.py" verify "$initial/raw/mac/codec/timing" --commit "$initial_pin" --output "$replay/mac-initial-codec.json"
cmp "$study/mac-initial-codec.json" "$replay/mac-initial-codec.json"
python3 - "$raw/neo-diagnostic" <<'PYTHON'
import json
from pathlib import Path
from statistics import median
import sys

root = Path(sys.argv[1])
for label, receipt in (("span", root / "receipt"), ("skip", root / "skip/receipt")):
    for lane in ("previous", "candidate"):
        rows = [json.loads((receipt / f"{i}-{lane}.json").read_text()) for i in range(6)]
        values = [row["elapsed_ns"]["validate"] / row["operations"] for row in rows]
        print(f"{label} {lane} {median(values):.3f} ns/op")
PYTHON
```
